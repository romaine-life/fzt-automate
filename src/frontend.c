// The menu against the menu service (Go: fzt-frontend's sync.go, credential.go; the Rust's
// frontend/): fetch and save a tree at /fzt/tree/:id, the caller's menu synced into the local
// cache (menu-cache.yaml and .menu-version), the check for a newer one, this machine's sign-in,
// and the palette's sync, save, validate and unload handed to fzt's loop.
//
// A work machine's menu is in git instead (workmachine.c; the Rust's workmachine.rs, read on Linux
// and macOS when PROFILE_NUM is set).
#include <stdio.h>
#include <stdlib.h>

#include <netclient.h>
#include <platform.h>
#include <yyjson.h>

#include "fzta.h"

void fzta_fetched_drop(struct fzta_fetched *f) {
    buf_drop(&f->tree);
    buf_drop(&f->updated_at);
}

// --- JSON as Go wrote it ----------------------------------------------------------------------

static str json_kind(yyjson_val *v) {
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL: return STR("null");
    case YYJSON_TYPE_BOOL: return STR("bool");
    case YYJSON_TYPE_NUM: return STR("number");
    case YYJSON_TYPE_STR: return STR("string");
    case YYJSON_TYPE_ARR: return STR("array");
    case YYJSON_TYPE_OBJ: return STR("object");
    default: return STR("value");
    }
}

static void *json_malloc(void *ctx, size_t size) {
    return alloc_c_malloc(ctx, size, ALLOC_SITE);
}

static void *json_realloc(void *ctx, void *ptr, size_t old_size, size_t size) {
    (void)old_size;
    return alloc_c_realloc(ctx, ptr, size, ALLOC_SITE);
}

static void json_free(void *ctx, void *ptr) {
    alloc_c_free(ctx, ptr, ALLOC_SITE);
}

static yyjson_alc json_alc(void) {
    return (yyjson_alc){.malloc = json_malloc, .realloc = json_realloc, .free = json_free, .ctx = alloc_heap()};
}

yyjson_doc *fzta_json_read(str text, yyjson_read_err *why) { return fzta_json_read_flags(text, 0, why); }

yyjson_doc *fzta_json_read_flags(str text, yyjson_read_flag flags, yyjson_read_err *why) {
    yyjson_alc alc = json_alc();
    yyjson_read_err ignored;
    return yyjson_read_opts((char *)text.ptr, text.len, flags, &alc, why != nullptr ? why : &ignored);
}

void fzta_json_write(yyjson_val *v, struct buf *out) { fzta_json_write_flags(v, 0, out); }

void fzta_json_write_flags(yyjson_val *v, yyjson_write_flag flags, struct buf *out) {
    yyjson_alc alc = json_alc();
    size_t len = 0;
    char *text = yyjson_val_write_opts(v, flags, &alc, &len, nullptr);
    if (text == nullptr) fault("a JSON value yyjson can't write");
    buf_put(out, (str){text, len});
    alc.free(alc.ctx, text);
}

static void write_scalar(yyjson_val *v, struct buf *out) {
    fzta_json_write(v, out);
}

struct json_member {
    yyjson_val *key;
    yyjson_val *val;
};

static int key_order(const void *a, const void *b) {
    yyjson_val *x = ((const struct json_member *)a)->key;
    yyjson_val *y = ((const struct json_member *)b)->key;
    return str_compare((str){yyjson_get_str(x), yyjson_get_len(x)}, (str){yyjson_get_str(y), yyjson_get_len(y)});
}

// v with every object's keys in byte order, as Go's encoding/json writes a map.
static void write_sorted(yyjson_val *v, struct buf *out) {
    if (yyjson_is_arr(v)) {
        buf_put_byte(out, '[');
        size_t i = 0;
        size_t max = 0;
        yyjson_val *item = nullptr;
        yyjson_arr_foreach(v, i, max, item) {
            if (i > 0) buf_put_byte(out, ',');
            write_sorted(item, out);
        }
        buf_put_byte(out, ']');
        return;
    }
    if (!yyjson_is_obj(v)) {
        write_scalar(v, out);
        return;
    }
    size_t n = yyjson_obj_size(v);
    struct json_member *members = ALLOC(alloc_heap(), struct json_member, n > 0 ? n : 1);
    size_t i = 0;
    size_t max = 0;
    yyjson_val *key = nullptr;
    yyjson_val *val = nullptr;
    yyjson_obj_foreach(v, i, max, key, val) members[i] = (struct json_member){key, val};
    qsort(members, n, sizeof members[0], key_order);
    buf_put_byte(out, '{');
    for (size_t k = 0; k < n; k++) {
        if (k > 0) buf_put_byte(out, ',');
        write_scalar(members[k].key, out);
        buf_put_byte(out, ':');
        write_sorted(members[k].val, out);
    }
    buf_put_byte(out, '}');
    ALLOC_DROP(alloc_heap(), members, n > 0 ? n : 1);
}

// An object's field as Go's encoding/json finds it: the exact key, else one in any case.
static yyjson_val *go_field(yyjson_val *o, const char *name) {
    yyjson_val *v = yyjson_obj_get(o, name);
    if (v != nullptr) return v;
    str want = str_from(name);
    size_t i = 0;
    size_t max = 0;
    yyjson_val *key = nullptr;
    yyjson_val *val = nullptr;
    yyjson_obj_foreach(o, i, max, key, val) {
        str k = {yyjson_get_str(key), yyjson_get_len(key)};
        if (k.len != want.len) continue;
        bool same = true;
        for (size_t j = 0; j < k.len && same; j++) {
            char a = k.ptr[j];
            char b = want.ptr[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            same = a == b;
        }
        if (same) return val;
    }
    return nullptr;
}

static void json_unreadable(struct fzta_cause *err, yyjson_read_err *e) {
    fzta_detailf(err, "%s at byte %zu", e->msg != nullptr ? e->msg : "unreadable JSON", e->pos);
}

STATUS enum status fzta_read_answer(str body, struct fzta_fetched *out, struct fzta_cause *err) {
    *out = (struct fzta_fetched){FZTA_BUF, 0, FZTA_BUF};
    yyjson_read_err e = {0};
    yyjson_doc *doc = fzta_json_read(body, &e);
    if (doc == nullptr) {
        json_unreadable(err, &e);
        return status_failed;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    enum status st = status_ok;
    if (yyjson_is_null(root)) {
        // Go's zero value.
    } else if (!yyjson_is_obj(root)) {
        str k = json_kind(root);
        fzta_detailf(err, "json: cannot unmarshal %.*s into Go value", (int)k.len, k.ptr);
        st = status_failed;
    } else {
        yyjson_val *tree = go_field(root, "tree");
        yyjson_val *version = go_field(root, "version");
        yyjson_val *updated = go_field(root, "updatedAt");
        if (tree != nullptr && !yyjson_is_null(tree) && !yyjson_is_arr(tree)) {
            str k = json_kind(tree);
            fzta_detailf(err, "json: cannot unmarshal %.*s into Go struct field .tree of type []interface {}", (int)k.len,
                         k.ptr);
            st = status_failed;
        } else if (version != nullptr && !yyjson_is_null(version) && !yyjson_is_int(version)) {
            if (yyjson_is_num(version)) {
                struct buf n = FZTA_BUF;
                write_scalar(version, &n);
                fzta_detailf(err, "json: cannot unmarshal number %.*s into Go struct field .version of type int",
                             (int)n.len, n.ptr);
                buf_drop(&n);
            } else {
                str k = json_kind(version);
                fzta_detailf(err, "json: cannot unmarshal %.*s into Go struct field .version of type int", (int)k.len,
                             k.ptr);
            }
            st = status_failed;
        } else if (yyjson_is_uint(version) && yyjson_get_uint(version) > (uint64_t)INT64_MAX) {
            struct buf n = FZTA_BUF;
            write_scalar(version, &n);
            fzta_detailf(err, "json: cannot unmarshal number %.*s into Go struct field .version of type int", (int)n.len,
                         n.ptr);
            buf_drop(&n);
            st = status_failed;
        } else if (updated != nullptr && !yyjson_is_null(updated) && !yyjson_is_str(updated)) {
            str k = json_kind(updated);
            fzta_detailf(err, "json: cannot unmarshal %.*s into Go struct field .updatedAt of type string", (int)k.len,
                         k.ptr);
            st = status_failed;
        } else {
            if (yyjson_is_arr(tree) && yyjson_arr_size(tree) > 0) write_scalar(tree, &out->tree);
            if (yyjson_is_int(version)) out->version = yyjson_get_sint(version);
            if (yyjson_is_str(updated)) buf_put(&out->updated_at, (str){yyjson_get_str(updated), yyjson_get_len(updated)});
        }
    }
    yyjson_doc_free(doc);
    if (st != status_ok) fzta_fetched_drop(out);
    return st;
}

// A menu as JSON: an empty one is null, as Go writes a nil slice; keys in order.
void fzta_tree_json(str tree, struct buf *out) {
    yyjson_doc *doc = tree.len > 0 ? fzta_json_read(tree, nullptr) : nullptr;
    yyjson_val *root = doc != nullptr ? yyjson_doc_get_root(doc) : nullptr;
    if (root == nullptr || !yyjson_is_arr(root) || yyjson_arr_size(root) == 0) buf_put(out, STR("null"));
    else write_sorted(root, out);
    yyjson_doc_free(doc);
}

void fzta_save_body(str tree, int64_t base_version, struct buf *out) {
    buf_format(out, "{\"baseVersion\":%lld,\"tree\":", (long long)base_version);
    fzta_tree_json(tree, out);
    buf_put_byte(out, '}');
}

// --- The menu service --------------------------------------------------------------------------

// The menu service's client: one try, bounded at 10 seconds, as Go's http.Client{Timeout: 10s}.
static struct netclient_client *menu_client(void) {
    struct netclient_options o = {.dial_ms = 10000, .headers_ms = 10000, .idle_ms = 10000, .no_retry = true};
    return netclient_client_new(&o);
}

// Sends a request to the menu service: its status and body, or the failure said.
STATUS static enum status menu_send(str method, str url, str token, bool has_body, str body, uint16_t *status,
                                    struct buf *answer, struct fzta_cause *err) {
    struct buf bearer = FZTA_BUF;
    buf_format(&bearer, "Bearer %.*s", (int)token.len, token.ptr);
    const struct netclient_header headers[] = {
        {STR("Authorization"), buf_str(&bearer)},
        {STR("Content-Type"), STR("application/json")},
    };
    struct netclient_request req = {
        .method = method,
        .url = url,
        .headers = headers,
        .header_count = has_body ? 2 : 1,
        .has_body = has_body,
        .body = body,
    };
    struct netclient_client *c = menu_client();
    struct netclient_response *resp = nullptr;
    struct netclient_error nerr;
    enum status st = fzta_doors_send(c, &req, &resp, &nerr);
    if (st != status_ok) {
        fzta_detail(err, netclient_error_text(&nerr));
        fzta_menu_fail(err, STR("can't reach the menu service"));
    } else {
        *status = netclient_response_status(resp);
        st = netclient_response_read_all(resp, answer, &nerr);
        if (st != status_ok) {
            fzta_detail(err, netclient_error_text(&nerr));
            fzta_menu_fail(err, STR("the menu service's answer was cut short"));
        }
        netclient_response_free(resp);
    }
    netclient_client_free(c);
    buf_drop(&bearer);
    return st;
}

static void tree_url(str tree_id, struct buf *out) {
    buf_format(out, FZTA_API_BASE "/tree/%.*s", (int)tree_id.len, tree_id.ptr);
}

// GETs a tree (Go: FetchTree).
STATUS static enum status fetch_tree(str token, str tree_id, struct fzta_fetched *out, struct fzta_cause *err) {
    struct buf url = FZTA_BUF;
    struct buf body = FZTA_BUF;
    tree_url(tree_id, &url);
    uint16_t status = 0;
    enum status st = menu_send(STR("GET"), buf_str(&url), token, false, STR(""), &status, &body, err);
    if (st == status_ok && status != 200) {
        // Go read no body before answering; a body read that failed is said as one, as above.
        fzta_menu_answered(err, status);
        st = status_failed;
    }
    if (st == status_ok && fzta_read_answer(buf_str(&body), out, err) != status_ok) {
        fzta_menu_fail(err, STR("the menu service's answer was unreadable"));
        st = status_failed;
    }
    buf_drop(&body);
    buf_drop(&url);
    return st;
}

// PUTs a tree as the next version after base_version (Go: SaveTree): the new version.
STATUS static enum status save_tree(str token, str tree_id, str tree, int64_t base_version, int64_t *version,
                                    struct fzta_cause *err) {
    struct buf url = FZTA_BUF;
    struct buf send = FZTA_BUF;
    struct buf body = FZTA_BUF;
    tree_url(tree_id, &url);
    fzta_save_body(tree, base_version, &send);
    uint16_t status = 0;
    enum status st = menu_send(STR("PUT"), buf_str(&url), token, true, buf_str(&send), &status, &body, err);
    if (st == status_ok && status != 200) {
        fzta_menu_answered(err, status);
        st = status_failed;
    }
    if (st == status_ok) {
        *version = 0;
        yyjson_read_err e = {0};
        yyjson_doc *doc = fzta_json_read(buf_str(&body), &e);
        if (doc == nullptr) {
            json_unreadable(err, &e);
            fzta_menu_fail(err, STR("the menu service's answer was unreadable"));
            st = status_failed;
        } else {
            yyjson_val *root = yyjson_doc_get_root(doc);
            yyjson_val *v = yyjson_is_obj(root) ? yyjson_obj_get(root, "version") : nullptr;
            if (v == nullptr || yyjson_is_null(v)) {
                *version = 0;
            } else if (yyjson_is_int(v) && !(yyjson_is_uint(v) && yyjson_get_uint(v) > (uint64_t)INT64_MAX)) {
                *version = yyjson_get_sint(v);
            } else {
                str k = json_kind(v);
                fzta_detailf(err, "json: cannot unmarshal %.*s into Go struct field .version of type int", (int)k.len,
                             k.ptr);
                fzta_menu_fail(err, STR("the menu service's answer was unreadable"));
                st = status_failed;
            }
            yyjson_doc_free(doc);
        }
    }
    buf_drop(&body);
    buf_drop(&send);
    buf_drop(&url);
    return st;
}

// A token for the menu service (Go: ReadAuthToken).
STATUS static enum status read_auth_token(struct buf *token, struct authclient_error *e) {
    struct authclient_credentials c;
    enum status st = authclient_home_token(nullptr, STR("fzt-frontend"), &c, e);
    if (st == status_ok) buf_put(token, buf_str(&c.token));
    authclient_credentials_drop(&c);
    return st;
}

// Signs in and finds whose menu it is ("<sub>-menu", Go: MenuTreeID), each failure said under said.
STATUS static enum status signed_in(str said, struct buf *token, struct buf *tree_id, struct fzta_cause *err) {
    struct authclient_error e;
    if (read_auth_token(token, &e) != status_ok) {
        fzta_menu_sign_in_failed(err, &e);
        fzta_menu_fail(err, said);
        return status_failed;
    }
    struct authclient_claims claims;
    struct error why;
    str owner = {nullptr, 0};
    enum status st = authclient_parse_claims(buf_str(token), &claims, &why);
    if (st == status_ok) st = authclient_claims_tree_owner(&claims, &owner, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_menu_fail(err, STR("this PC's sign-in doesn't say whose menu it is"));
        fzta_menu_fail(err, said);
    } else {
        buf_format(tree_id, "%.*s-menu", (int)owner.len, owner.ptr);
    }
    authclient_claims_drop(&claims);
    return st;
}

static size_t tree_len(str tree) {
    if (tree.len == 0) return 0;
    yyjson_doc *doc = fzta_json_read(tree, nullptr);
    yyjson_val *root = doc != nullptr ? yyjson_doc_get_root(doc) : nullptr;
    size_t n = yyjson_is_arr(root) ? yyjson_arr_size(root) : 0;
    yyjson_doc_free(doc);
    return n;
}

STATUS static enum status write_cache_files(str config_dir, str tree, int64_t version, struct error *why) {
    struct buf yaml = FZTA_BUF;
    struct buf path = FZTA_BUF;
    fzta_menu_to_yaml(tree, &yaml);
    platform_path_join(&path, config_dir, STR(FZTA_MENU_CACHE_FILE));
    enum status st = platform_file_write(buf_str(&path), buf_str(&yaml), why);
    if (st == status_ok) {
        struct buf v = FZTA_BUF;
        struct error ignored;
        buf_clear(&path);
        platform_path_join(&path, config_dir, STR(FZTA_MENU_VERSION_FILE));
        buf_format(&v, "%lld", (long long)version);
        (void)platform_file_write(buf_str(&path), buf_str(&v), &ignored);
        buf_drop(&v);
    }
    buf_drop(&path);
    buf_drop(&yaml);
    return st;
}

// A work machine's menu, fetched from git into the cache; a cache that can't be written says so
// plainly, as the Rust's write_menu_cache did.
STATUS static enum status sync_work(str config_dir, str tree, size_t *count, int64_t *version,
                                    struct fzta_cause *err) {
    struct buf store = FZTA_BUF;
    fzta_work_store(&store);
    struct fzta_fetched f;
    enum status st = fzta_fetch_work(STR(FZTA_WORK_REMOTE), buf_str(&store), tree, &f, err);
    if (st != status_ok) {
        fzta_menu_fail(err, STR("the menu didn't sync"));
    } else {
        struct error why;
        st = write_cache_files(config_dir, buf_str(&f.tree), f.version, &why);
        if (st != status_ok) {
            str t = error_text(&why);
            fzta_detailf(err, "failed to write cache: %.*s", (int)t.len, t.ptr);
        } else {
            *count = tree_len(buf_str(&f.tree));
            *version = f.version;
        }
        fzta_fetched_drop(&f);
    }
    buf_drop(&store);
    return st;
}

STATUS enum status fzta_frontend_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err) {
    const str said = STR("the menu didn't sync");
    struct buf work = FZTA_BUF;
    if (fzta_work_machine_tree(&work)) {
        enum status st = sync_work(config_dir, buf_str(&work), count, version, err);
        buf_drop(&work);
        return st;
    }
    buf_drop(&work);
    struct buf token = FZTA_BUF;
    struct buf tree_id = FZTA_BUF;
    struct fzta_fetched f = {FZTA_BUF, 0, FZTA_BUF};
    enum status st = signed_in(said, &token, &tree_id, err);
    if (st == status_ok) {
        st = fetch_tree(buf_str(&token), buf_str(&tree_id), &f, err);
        if (st != status_ok) fzta_menu_fail(err, said);
    }
    if (st == status_ok) {
        struct error why;
        st = write_cache_files(config_dir, buf_str(&f.tree), f.version, &why);
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
            fzta_menu_fail(err, STR("the menu couldn't be saved on this PC"));
            fzta_menu_fail(err, said);
        } else {
            *count = tree_len(buf_str(&f.tree));
            *version = f.version;
        }
    }
    fzta_fetched_drop(&f);
    buf_drop(&tree_id);
    buf_drop(&token);
    return st;
}

STATUS enum status fzta_save_menu(str config_dir, str menu, int64_t base_version, int64_t *version,
                                  struct fzta_cause *err) {
    const str said = STR("the menu wasn't saved");
    struct buf work = FZTA_BUF;
    if (fzta_work_machine_tree(&work)) {
        struct buf store = FZTA_BUF;
        fzta_work_store(&store);
        enum status st =
            fzta_save_work(STR(FZTA_WORK_REMOTE), buf_str(&store), buf_str(&work), menu, base_version, version, err);
        if (st != status_ok) {
            fzta_menu_fail(err, said);
        } else {
            struct error ignored;
            (void)write_cache_files(config_dir, menu, *version, &ignored);
        }
        buf_drop(&store);
        buf_drop(&work);
        return st;
    }
    buf_drop(&work);
    struct buf token = FZTA_BUF;
    struct buf tree_id = FZTA_BUF;
    enum status st = signed_in(said, &token, &tree_id, err);
    if (st == status_ok) {
        st = save_tree(buf_str(&token), buf_str(&tree_id), menu, base_version, version, err);
        if (st != status_ok) fzta_menu_fail(err, said);
    }
    if (st == status_ok) {
        // Saved to the service; a cache that can't be written is left as it was.
        struct error ignored;
        (void)write_cache_files(config_dir, menu, *version, &ignored);
    }
    buf_drop(&tree_id);
    buf_drop(&token);
    return st;
}

STATUS enum status fzta_check_menu_stale(str config_dir, bool *stale, struct fzta_cause *err) {
    const str said = STR("couldn't check for a newer menu");
    struct buf work = FZTA_BUF;
    if (fzta_work_machine_tree(&work)) {
        struct buf store = FZTA_BUF;
        fzta_work_store(&store);
        struct fzta_fetched f;
        enum status st = fzta_fetch_work(STR(FZTA_WORK_REMOTE), buf_str(&store), buf_str(&work), &f, err);
        if (st != status_ok) {
            fzta_menu_fail(err, said);
        } else {
            st = fzta_menu_newer_than_cache(config_dir, buf_str(&f.updated_at), stale, err);
            fzta_fetched_drop(&f);
        }
        buf_drop(&store);
        buf_drop(&work);
        return st;
    }
    buf_drop(&work);
    struct buf token = FZTA_BUF;
    struct buf tree_id = FZTA_BUF;
    struct fzta_fetched f = {FZTA_BUF, 0, FZTA_BUF};
    enum status st = signed_in(said, &token, &tree_id, err);
    if (st == status_ok) {
        st = fetch_tree(buf_str(&token), buf_str(&tree_id), &f, err);
        if (st != status_ok) fzta_menu_fail(err, said);
    }
    if (st == status_ok) st = fzta_menu_newer_than_cache(config_dir, buf_str(&f.updated_at), stale, err);
    fzta_fetched_drop(&f);
    buf_drop(&tree_id);
    buf_drop(&token);
    return st;
}

// --- Times -------------------------------------------------------------------------------------

static bool digits(str s, size_t at, size_t n, int64_t *value) {
    if (at + n > s.len) return false;
    int64_t v = 0;
    for (size_t i = at; i < at + n; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        v = v * 10 + (s.ptr[i] - '0');
    }
    *value = v;
    return true;
}

// Days since 1970-01-01 of a civil date (Howard Hinnant's days_from_civil).
static int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static bool leap(int64_t y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

bool fzta_parse_rfc3339(str s, int64_t *unix_secs, int32_t *nanos) {
    int64_t y = 0;
    int64_t mo = 0;
    int64_t d = 0;
    int64_t h = 0;
    int64_t mi = 0;
    int64_t se = 0;
    if (!digits(s, 0, 4, &y) || s.len < 20 || s.ptr[4] != '-' || !digits(s, 5, 2, &mo) || s.ptr[7] != '-' ||
        !digits(s, 8, 2, &d) || s.ptr[10] != 'T' || !digits(s, 11, 2, &h) || s.ptr[13] != ':' ||
        !digits(s, 14, 2, &mi) || s.ptr[16] != ':' || !digits(s, 17, 2, &se)) {
        return false;
    }
    static const int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (mo < 1 || mo > 12 || d < 1 || d > month_days[mo - 1] + (mo == 2 && leap(y)) || h > 23 || mi > 59 || se > 59) {
        return false;
    }
    size_t at = 19;
    int64_t frac = 0;
    if (at < s.len && (s.ptr[at] == '.' || s.ptr[at] == ',')) {
        at++;
        size_t n = 0;
        while (at < s.len && s.ptr[at] >= '0' && s.ptr[at] <= '9') {
            if (n < 9) frac = frac * 10 + (s.ptr[at] - '0');
            n++;
            at++;
        }
        if (n == 0) return false;
        for (size_t i = n; i < 9; i++) frac *= 10;
    }
    int64_t offset = 0;
    if (at < s.len && s.ptr[at] == 'Z') {
        at++;
    } else if (at < s.len && (s.ptr[at] == '+' || s.ptr[at] == '-')) {
        int64_t oh = 0;
        int64_t om = 0;
        if (!digits(s, at + 1, 2, &oh) || at + 3 >= s.len || s.ptr[at + 3] != ':' || !digits(s, at + 4, 2, &om) ||
            oh > 23 || om > 59) {
            return false;
        }
        offset = (oh * 3600 + om * 60) * (s.ptr[at] == '-' ? -1 : 1);
        at += 6;
    } else {
        return false;
    }
    if (at != s.len) return false;
    *unix_secs = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - offset;
    *nanos = (int32_t)frac;
    return true;
}

// s as Go's %q writes a string of printable text.
static void go_quote(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char ch = (unsigned char)s.ptr[i];
        if (ch == '"' || ch == '\\') {
            buf_put_byte(out, '\\');
            buf_put_byte(out, (char)ch);
        } else if (ch == '\n') {
            buf_put(out, STR("\\n"));
        } else if (ch == '\t') {
            buf_put(out, STR("\\t"));
        } else if (ch < 0x20 || ch == 0x7f) {
            buf_format(out, "\\x%02x", ch);
        } else {
            buf_put_byte(out, (char)ch);
        }
    }
    buf_put_byte(out, '"');
}

STATUS enum status fzta_menu_newer_than_cache(str config_dir, str updated_at, bool *newer, struct fzta_cause *err) {
    *newer = false;
    if (updated_at.len == 0) return status_ok; // never saved
    int64_t server = 0;
    int32_t server_ns = 0;
    if (!fzta_parse_rfc3339(updated_at, &server, &server_ns)) {
        struct buf q = FZTA_BUF;
        go_quote(updated_at, &q);
        fzta_detailf(err, "updatedAt %.*s: parsing time %.*s as \"2006-01-02T15:04:05.999999999Z07:00\": cannot parse",
                     (int)q.len, q.ptr, (int)q.len, q.ptr);
        buf_drop(&q);
        fzta_menu_fail(err, STR("the menu service's answer was unreadable"));
        fzta_menu_fail(err, STR("couldn't check for a newer menu"));
        return status_failed;
    }
    struct buf path = FZTA_BUF;
    platform_path_join(&path, config_dir, STR(FZTA_MENU_CACHE_FILE));
    int64_t modified = 0;
    struct error why;
    if (platform_file_modified(buf_str(&path), &modified, &why) != status_ok) {
        *newer = true; // no cache = stale
    } else {
        // The cache's time is whole seconds (platform_file_modified).
        *newer = server > modified || (server == modified && server_ns > 0);
    }
    buf_drop(&path);
    return status_ok;
}

void fzta_go_duration(int64_t d, struct buf *out) {
    if (d == 0) {
        buf_put(out, STR("0s"));
        return;
    }
    uint64_t u = d < 0 ? (uint64_t)0 - (uint64_t)d : (uint64_t)d;
    if (d < 0) buf_put_byte(out, '-');
    if (u < 1000000000) {
        // Under a second: Go's ns, µs or ms with the fraction's trailing zeros dropped.
        const char *unit = "ns";
        uint64_t whole = u;
        uint64_t frac = 0;
        int places = 0;
        if (u >= 1000000) {
            unit = "ms";
            whole = u / 1000000;
            frac = u % 1000000;
            places = 6;
        } else if (u >= 1000) {
            unit = "\xc2\xb5s";
            whole = u / 1000;
            frac = u % 1000;
            places = 3;
        }
        buf_format(out, "%llu", (unsigned long long)whole);
        if (frac > 0) {
            char digits_text[8];
            (void)snprintf(digits_text, sizeof digits_text, "%0*llu", places, (unsigned long long)frac);
            size_t n = (size_t)places;
            while (n > 0 && digits_text[n - 1] == '0') n--;
            buf_format(out, ".%.*s", (int)n, digits_text);
        }
        buf_put(out, str_from(unit));
        return;
    }
    uint64_t secs = u / 1000000000;
    uint64_t frac = u % 1000000000;
    uint64_t h = secs / 3600;
    uint64_t m = secs / 60 % 60;
    uint64_t s = secs % 60;
    if (h > 0) buf_format(out, "%lluh", (unsigned long long)h);
    if (h > 0 || m > 0) buf_format(out, "%llum", (unsigned long long)m);
    buf_format(out, "%llu", (unsigned long long)s);
    if (frac > 0) {
        char digits_text[16];
        (void)snprintf(digits_text, sizeof digits_text, "%09llu", (unsigned long long)frac);
        size_t n = 9;
        while (n > 0 && digits_text[n - 1] == '0') n--;
        buf_format(out, ".%.*s", (int)n, digits_text);
    }
    buf_put_byte(out, 's');
}

// Go's Duration.Round(m).
static int64_t go_round(int64_t d, int64_t m) {
    if (m <= 0) return d;
    int64_t r = d % m;
    if (d < 0) {
        r = -r;
        if (r + r < m) return d + r;
        int64_t d1 = d - m + r;
        return d1 < d ? d1 : INT64_MIN;
    }
    if (r + r < m) return d - r;
    int64_t d1 = d + m - r;
    return d1 > d ? d1 : INT64_MAX;
}

// The palette's `validate`: who this machine is and how long its token lasts, in the title (Go:
// HandleValidate).
static void handle_validate(struct fzt_state *s) {
    struct buf token = FZTA_BUF;
    struct authclient_error e;
    if (read_auth_token(&token, &e) != status_ok) {
        struct fzta_cause c = {0};
        fzta_menu_sign_in_failed(&c, &e);
        struct buf said = FZTA_BUF;
        fzta_menu_report(STR("sign-in check"), &c, &said);
        fzt_set_title(s, buf_str(&said), 2);
        buf_drop(&said);
        fzta_cause_drop(&c);
        buf_drop(&token);
        return;
    }
    struct authclient_claims claims;
    struct error why;
    // A token that doesn't read is its zero claims, as the Rust's unwrap_or_default.
    if (authclient_parse_claims(buf_str(&token), &claims, &why) != status_ok) {
        authclient_claims_drop(&claims);
        claims = (struct authclient_claims){0};
    }
    int64_t now = fzt_now_ms() * 1000000;
    int64_t exp = claims.exp;
    int64_t exp_ns = exp > INT64_MAX / 1000000000 ? INT64_MAX
                     : exp < INT64_MIN / 1000000000 ? INT64_MIN
                                                    : exp * 1000000000;
    int64_t left = (now > 0 && exp_ns < INT64_MIN + now) ? INT64_MIN : exp_ns - now;
    struct buf title = FZTA_BUF;
    buf_put(&title, buf_str(&claims.device));
    buf_put(&title, STR(" \xc2\xb7 machine \xc2\xb7 token good for "));
    fzta_go_duration(go_round(left, 60LL * 1000000000), &title);
    fzt_set_title(s, buf_str(&title), 1);
    buf_drop(&title);
    authclient_claims_drop(&claims);
    buf_drop(&token);
}

// --- fzt's frontend hooks ----------------------------------------------------------------------

static bool command_action(void *self, struct fzt_state *s, str action, const struct fzt_item *item,
                           struct buf *answer) {
    (void)self;
    (void)item;
    str dir = buf_str(&s->config_dir);
    if (str_eq(action, STR("validate"))) {
        handle_validate(s);
        return true;
    }
    if (str_eq(action, STR("unload"))) {
        if (dir.len > 0) {
            struct buf path = FZTA_BUF;
            struct error ignored;
            platform_path_join(&path, dir, STR(FZTA_MENU_CACHE_FILE));
            (void)platform_file_remove(buf_str(&path), &ignored);
            buf_drop(&path);
        }
        buf_put(answer, STR("unloaded"));
        return true;
    }
    if (str_eq(action, STR("sync"))) {
        if (dir.len == 0) {
            fzt_set_title(s, STR("no config directory set"), 2);
            return true;
        }
        struct buf d = FZTA_BUF;
        buf_put(&d, dir);
        struct fzta_cause c = {0};
        size_t count = 0;
        int64_t version = 0;
        struct buf title = FZTA_BUF;
        if (fzta_sync_menu(buf_str(&d), &count, &version, &c) != status_ok) {
            fzta_menu_report(STR("menu sync"), &c, &title);
            fzt_set_title(s, buf_str(&title), 2);
        } else {
            s->menu_version = version;
            buf_format(&title, "menu synced: %zu entries", count);
            fzt_set_title(s, buf_str(&title), 1);
            buf_put(answer, STR("synced"));
        }
        buf_drop(&title);
        fzta_cause_drop(&c);
        buf_drop(&d);
        return true;
    }
    if (str_eq(action, STR("save"))) {
        if (dir.len == 0) {
            fzt_set_title(s, STR("no config directory set"), 2);
            return true;
        }
        if (!s->dirty) {
            fzt_set_title(s, STR("no unsaved changes"), 0);
            return true;
        }
        struct buf menu = FZTA_BUF;
        struct buf d = FZTA_BUF;
        buf_put(&d, dir);
        fzt_serialize_tree(fzt_top(s), &menu);
        struct fzta_cause c = {0};
        int64_t version = 0;
        if (fzta_save_menu(buf_str(&d), buf_str(&menu), s->menu_version, &version, &c) != status_ok) {
            struct buf title = FZTA_BUF;
            fzta_menu_report(STR("menu save"), &c, &title);
            fzt_set_title(s, buf_str(&title), 2);
            buf_drop(&title);
        } else {
            s->dirty = false;
            s->menu_version = version;
            fzt_set_title(s, STR("menu saved"), 1);
        }
        fzta_cause_drop(&c);
        buf_drop(&d);
        buf_drop(&menu);
        return true;
    }
    return false;
}

STATUS static enum status check_stale(void *self, str config_dir, bool *stale, struct error *err) {
    (void)self;
    struct fzta_cause c = {0};
    enum status st = fzta_check_menu_stale(config_dir, stale, &c);
    if (st != status_ok) {
        struct buf text = FZTA_BUF;
        fzta_cause_text(&c, &text);
        error_set(err, "%.*s", (int)text.len, text.ptr);
        buf_drop(&text);
    }
    fzta_cause_drop(&c);
    return st;
}

const struct fzt_frontend fzta_menu_frontend = {
    .self = nullptr,
    .command_action = command_action,
    .check_menu_stale = check_stale,
};

// --- The menu as YAML --------------------------------------------------------------------------

// s double-quoted as yaml.v3 reads it back the same.
static void yaml_quote(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char ch = (unsigned char)s.ptr[i];
        if (ch == '"') buf_put(out, STR("\\\""));
        else if (ch == '\\') buf_put(out, STR("\\\\"));
        else if (ch == '\n') buf_put(out, STR("\\n"));
        else if (ch == '\t') buf_put(out, STR("\\t"));
        else if (ch == '\r') buf_put(out, STR("\\r"));
        else if (ch < 0x20 || ch == 0x7f) buf_format(out, "\\x%02x", ch);
        else if (ch == 0xEF && i + 2 < s.len && (unsigned char)s.ptr[i + 1] == 0xBB &&
                 (unsigned char)s.ptr[i + 2] == 0xBF) {
            buf_put(out, STR("\\ufeff"));
            i += 2;
        } else buf_put_byte(out, (char)ch);
    }
    buf_put_byte(out, '"');
}

static str obj_text(yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    return yyjson_is_str(v) ? (str){yyjson_get_str(v), yyjson_get_len(v)} : STR("");
}

static void pad(struct buf *out, size_t indent) {
    for (size_t i = 0; i < indent; i++) buf_put_byte(out, ' ');
}

static void write_entries(struct buf *out, yyjson_val *items, size_t indent) {
    size_t i = 0;
    size_t max = 0;
    yyjson_val *item = nullptr;
    yyjson_arr_foreach(items, i, max, item) {
        if (!yyjson_is_obj(item)) continue;
        pad(out, indent);
        buf_put(out, STR("- name: "));
        yaml_quote(obj_text(item, "name"), out);
        buf_put_byte(out, '\n');
        static const char *const texts[] = {"description", "url", "action"};
        for (size_t k = 0; k < 3; k++) {
            str v = obj_text(item, texts[k]);
            if (v.len == 0) continue;
            pad(out, indent);
            buf_format(out, "  %s: ", texts[k]);
            yaml_quote(v, out);
            buf_put_byte(out, '\n');
        }
        static const char *const flags[] = {"hidden", "quick"};
        for (size_t k = 0; k < 2; k++) {
            if (!yyjson_is_true(yyjson_obj_get(item, flags[k]))) continue;
            pad(out, indent);
            buf_format(out, "  %s: true\n", flags[k]);
        }
        str input = obj_text(item, "input");
        if (input.len > 0) {
            pad(out, indent);
            buf_put(out, STR("  input: "));
            yaml_quote(input, out);
            buf_put_byte(out, '\n');
        }
        yyjson_val *tags = yyjson_obj_get(item, "tags");
        bool any_tag = false;
        size_t ti = 0;
        size_t tmax = 0;
        yyjson_val *tag = nullptr;
        if (yyjson_is_arr(tags)) {
            yyjson_arr_foreach(tags, ti, tmax, tag) {
                if (!yyjson_is_str(tag)) continue;
                if (!any_tag) {
                    pad(out, indent);
                    buf_put(out, STR("  tags:\n"));
                    any_tag = true;
                }
                pad(out, indent);
                buf_put(out, STR("    - "));
                yaml_quote((str){yyjson_get_str(tag), yyjson_get_len(tag)}, out);
                buf_put_byte(out, '\n');
            }
        }
        yyjson_val *children = yyjson_obj_get(item, "children");
        if (yyjson_is_arr(children) && yyjson_arr_size(children) > 0) {
            struct buf inner = FZTA_BUF;
            write_entries(&inner, children, indent + 4);
            pad(out, indent);
            if (inner.len == 0) {
                // Children that are none of them entries: an empty list.
                buf_put(out, STR("  children: []\n"));
            } else {
                buf_put(out, STR("  children:\n"));
                buf_put(out, buf_str(&inner));
            }
            buf_drop(&inner);
        }
    }
}

void fzta_menu_to_yaml(str tree, struct buf *out) {
    size_t start = out->len;
    yyjson_doc *doc = tree.len > 0 ? fzta_json_read(tree, nullptr) : nullptr;
    yyjson_val *root = doc != nullptr ? yyjson_doc_get_root(doc) : nullptr;
    if (yyjson_is_arr(root)) write_entries(out, root, 0);
    yyjson_doc_free(doc);
    if (out->len == start) buf_put(out, STR("[]\n"));
}
