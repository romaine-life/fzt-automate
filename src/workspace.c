// The VS Code workspace built-ins (the Rust's builtin_workspace.rs): workspaces, ws-profiles,
// ws-entries and workspace, which edit the folders of the .code-workspace file VS Code keeps open;
// and the JSON writer that writes it back as serde_json's pretty printer did, which claude-search's
// tool inputs use too.
//
// WORKSPACE_FILE isn't readable through ix/platform, so the workspace file is its default; the
// profiles are PROFILE_NUM's, read through ix/platform's list of variables.
#include <stdlib.h>

#include "fzta.h"

#define WORKSPACE_FILE "D:/workspace/perpetual.code-workspace"

// --- JSON as serde_json wrote it -----------------------------------------------------------------

static void pretty_indent(str indent, size_t depth, struct buf *out) {
    for (size_t i = 0; i < depth; i++) buf_put(out, indent);
}

static void pretty_string(str s, bool html, struct buf *out) {
    static const char hex[] = "0123456789abcdef";
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        switch (c) {
        case '"': buf_put(out, STR("\\\"")); continue;
        case '\\': buf_put(out, STR("\\\\")); continue;
        case '\b': buf_put(out, STR("\\b")); continue;
        case '\f': buf_put(out, STR("\\f")); continue;
        case '\n': buf_put(out, STR("\\n")); continue;
        case '\r': buf_put(out, STR("\\r")); continue;
        case '\t': buf_put(out, STR("\\t")); continue;
        default: break;
        }
        if (c < 0x20) {
            buf_put(out, STR("\\u00"));
            buf_put_byte(out, hex[c >> 4]);
            buf_put_byte(out, hex[c & 0xF]);
        } else if (html && (c == '<' || c == '>' || c == '&')) {
            buf_put(out, c == '<' ? STR("\\u003c") : c == '>' ? STR("\\u003e") : STR("\\u0026"));
        } else if (html && c == 0xE2 && i + 2 < s.len && (unsigned char)s.ptr[i + 1] == 0x80 &&
                   ((unsigned char)s.ptr[i + 2] == 0xA8 || (unsigned char)s.ptr[i + 2] == 0xA9)) {
            buf_put(out, (unsigned char)s.ptr[i + 2] == 0xA8 ? STR("\\u2028") : STR("\\u2029"));
            i += 2;
        } else {
            buf_put_byte(out, (char)c);
        }
    }
    buf_put_byte(out, '"');
}

static void pretty_value(yyjson_val *v, str indent, size_t depth, int sort_levels, bool html, struct buf *out);

struct member {
    str key;
    yyjson_val *val;
    size_t at;
};

static int pretty_member_order(const void *a, const void *b) {
    const struct member *x = a;
    const struct member *y = b;
    int c = str_compare(x->key, y->key);
    if (c != 0) return c < 0 ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

// An object's members as serde_json's map held them: a key repeated keeps its first place and its
// last value; sorted by key when sorted.
static size_t pretty_members(yyjson_val *obj, bool sorted, struct member **out) {
    size_t n = yyjson_obj_size(obj);
    struct member *m = ALLOC(alloc_heap(), struct member, n > 0 ? n : 1);
    size_t len = 0;
    size_t i = 0;
    size_t max = 0;
    yyjson_val *k = nullptr;
    yyjson_val *v = nullptr;
    yyjson_obj_foreach(obj, i, max, k, v) {
        str key = {yyjson_get_str(k), yyjson_get_len(k)};
        bool seen = false;
        for (size_t e = 0; e < len && !seen; e++) {
            if (str_eq(m[e].key, key)) {
                m[e].val = v;
                seen = true;
            }
        }
        if (!seen) {
            m[len] = (struct member){key, v, len};
            len++;
        }
    }
    if (sorted && len > 1) qsort(m, len, sizeof m[0], pretty_member_order);
    *out = m;
    return len;
}

static void pretty_object(yyjson_val *obj, str indent, size_t depth, int sort_levels, bool html, struct buf *out) {
    struct member *m = nullptr;
    size_t n = yyjson_obj_size(obj);
    size_t len = pretty_members(obj, sort_levels != 0, &m);
    if (len == 0) {
        buf_put(out, STR("{}"));
    } else {
        buf_put_byte(out, '{');
        for (size_t i = 0; i < len; i++) {
            buf_put(out, i == 0 ? STR("\n") : STR(",\n"));
            pretty_indent(indent, depth + 1, out);
            pretty_string(m[i].key, html, out);
            buf_put(out, STR(": "));
            pretty_value(m[i].val, indent, depth + 1, sort_levels > 0 ? sort_levels - 1 : sort_levels, html, out);
        }
        buf_put_byte(out, '\n');
        pretty_indent(indent, depth, out);
        buf_put_byte(out, '}');
    }
    ALLOC_DROP(alloc_heap(), m, n > 0 ? n : 1);
}

// sort_levels: how many levels of objects have their keys sorted; negative is every level.
static void pretty_value(yyjson_val *v, str indent, size_t depth, int sort_levels, bool html, struct buf *out) {
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_RAW: buf_put(out, (str){yyjson_get_raw(v), yyjson_get_len(v)}); break;
    case YYJSON_TYPE_BOOL: buf_put(out, yyjson_get_bool(v) ? STR("true") : STR("false")); break;
    case YYJSON_TYPE_NUM:
        if (yyjson_is_uint(v)) {
            buf_format(out, "%llu", (unsigned long long)yyjson_get_uint(v));
        } else if (yyjson_is_sint(v)) {
            buf_format(out, "%lld", (long long)yyjson_get_sint(v));
        } else {
            buf_format(out, "%.17g", yyjson_get_real(v));
        }
        break;
    case YYJSON_TYPE_STR: pretty_string((str){yyjson_get_str(v), yyjson_get_len(v)}, html, out); break;
    case YYJSON_TYPE_ARR: {
        if (yyjson_arr_size(v) == 0) {
            buf_put(out, STR("[]"));
            break;
        }
        buf_put_byte(out, '[');
        size_t i = 0;
        size_t max = 0;
        yyjson_val *e = nullptr;
        yyjson_arr_foreach(v, i, max, e) {
            buf_put(out, i == 0 ? STR("\n") : STR(",\n"));
            pretty_indent(indent, depth + 1, out);
            pretty_value(e, indent, depth + 1, sort_levels, html, out);
        }
        buf_put_byte(out, '\n');
        pretty_indent(indent, depth, out);
        buf_put_byte(out, ']');
        break;
    }
    case YYJSON_TYPE_OBJ: pretty_object(v, indent, depth, sort_levels, html, out); break;
    default: buf_put(out, STR("null")); break;
    }
}

void fzta_json_pretty(yyjson_val *v, str indent, bool sorted, bool html, struct buf *out) {
    pretty_value(v, indent, 0, sorted ? -1 : 0, html, out);
}

// --- The workspace file --------------------------------------------------------------------------

void fzta_drop_trailing_commas(str data, struct buf *out) {
    for (size_t i = 0; i < data.len; i++) {
        if (data.ptr[i] == ',') {
            size_t j = i + 1;
            while (j < data.len && (data.ptr[j] == ' ' || data.ptr[j] == '\t' || data.ptr[j] == '\n' ||
                                    data.ptr[j] == '\r' || data.ptr[j] == '\f')) {
                j++;
            }
            if (j < data.len && (data.ptr[j] == '}' || data.ptr[j] == ']')) continue;
        }
        buf_put_byte(out, data.ptr[i]);
    }
}

void fzta_workspace_drop(struct fzta_workspace_file *ws) {
    for (size_t i = 0; i < ws->len; i++) buf_drop(&ws->items[i].path);
    FZT_LIST_DROP(ws);
    if (ws->doc != nullptr) yyjson_doc_free(ws->doc);
    ws->doc = nullptr;
}

// The last value of key in obj, as serde_json's map kept it.
static yyjson_val *ws_last_member(yyjson_val *obj, str key) {
    yyjson_val *found = nullptr;
    size_t i = 0;
    size_t max = 0;
    yyjson_val *k = nullptr;
    yyjson_val *v = nullptr;
    yyjson_obj_foreach(obj, i, max, k, v) {
        if (str_eq((str){yyjson_get_str(k), yyjson_get_len(k)}, key)) found = v;
    }
    return found;
}

STATUS enum status fzta_workspace_parse(str text, str path, struct fzta_workspace_file *out, struct fzta_cause *err) {
    *out = (struct fzta_workspace_file){0};
    struct buf data = FZTA_BUF;
    fzta_drop_trailing_commas(text, &data);
    yyjson_read_err why;
    yyjson_doc *doc = fzta_json_read_flags(buf_str(&data), YYJSON_READ_NUMBER_AS_RAW, &why);
    buf_drop(&data);
    if (doc == nullptr) {
        fzta_detail(err, str_from(why.msg));
        fzta_failf(err, "%.*s isn't a workspace file this can read", (int)path.len, path.ptr);
        return status_failed;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        fzta_failf(err, "%.*s is not a JSON object", (int)path.len, path.ptr);
        return status_failed;
    }
    out->doc = doc;
    yyjson_val *folders = ws_last_member(root, STR("folders"));
    if (folders == nullptr) return status_ok;
    bool listed = yyjson_is_arr(folders);
    size_t i = 0;
    size_t max = 0;
    yyjson_val *f = nullptr;
    if (listed) {
        yyjson_arr_foreach(folders, i, max, f) {
            if (!yyjson_is_obj(f)) listed = false;
        }
    }
    if (!listed) {
        fzta_workspace_drop(out);
        fzta_detail(err, STR("a folder isn't an object"));
        fzta_failf(err, "%.*s's folders aren't a list of folders", (int)path.len, path.ptr);
        return status_failed;
    }
    yyjson_arr_foreach(folders, i, max, f) *FZT_PUSH(out) = (struct fzta_ws_folder){f, FZTA_BUF};
    return status_ok;
}

str fzta_workspace_path(const struct fzta_workspace_file *ws, size_t i) {
    const struct fzta_ws_folder *f = &ws->items[i];
    if (f->obj == nullptr) return buf_str(&f->path);
    yyjson_val *p = ws_last_member(f->obj, STR("path"));
    return yyjson_is_str(p) ? (str){yyjson_get_str(p), yyjson_get_len(p)} : STR("");
}

static void ws_normalize_path(str p, struct buf *out) {
    for (size_t i = 0; i < p.len; i++) buf_put_byte(out, p.ptr[i] == '\\' ? '/' : p.ptr[i]);
}

static bool ws_same_path(str a, str b) {
    struct buf x = FZTA_BUF;
    struct buf y = FZTA_BUF;
    ws_normalize_path(a, &x);
    ws_normalize_path(b, &y);
    bool same = str_eq(buf_str(&x), buf_str(&y));
    buf_drop(&y);
    buf_drop(&x);
    return same;
}

bool fzta_workspace_add(struct fzta_workspace_file *ws, str p) {
    for (size_t i = 0; i < ws->len; i++) {
        if (ws_same_path(fzta_workspace_path(ws, i), p)) return false;
    }
    struct fzta_ws_folder *f = FZT_PUSH(ws);
    *f = (struct fzta_ws_folder){nullptr, FZTA_BUF};
    ws_normalize_path(p, &f->path);
    return true;
}

static void ws_truncate(struct fzta_workspace_file *ws, size_t n) {
    while (ws->len > n) buf_drop(&ws->items[--ws->len].path);
}

void fzta_workspace_anchor(struct fzta_workspace_file *ws) { ws_truncate(ws, 1); }

void fzta_workspace_remove(struct fzta_workspace_file *ws, str p) {
    size_t kept = ws->len < 1 ? ws->len : 1;
    for (size_t i = kept; i < ws->len; i++) {
        if (ws_same_path(fzta_workspace_path(ws, i), p)) {
            buf_drop(&ws->items[i].path);
            continue;
        }
        ws->items[kept++] = ws->items[i];
    }
    ws->len = kept;
}

static void ws_write_folders(const struct fzta_workspace_file *ws, struct buf *out) {
    const str indent = STR("  ");
    if (ws->len == 0) {
        buf_put(out, STR("[]"));
        return;
    }
    buf_put_byte(out, '[');
    for (size_t i = 0; i < ws->len; i++) {
        buf_put(out, i == 0 ? STR("\n") : STR(",\n"));
        pretty_indent(indent, 2, out);
        const struct fzta_ws_folder *f = &ws->items[i];
        if (f->obj != nullptr) {
            // The folder's own keys sorted; what they hold as it was.
            pretty_object(f->obj, indent, 2, 1, false, out);
        } else {
            buf_put(out, STR("{\n"));
            pretty_indent(indent, 3, out);
            buf_put(out, STR("\"path\": "));
            pretty_string(buf_str(&f->path), false, out);
            buf_put_byte(out, '\n');
            pretty_indent(indent, 2, out);
            buf_put_byte(out, '}');
        }
    }
    buf_put_byte(out, '\n');
    pretty_indent(indent, 1, out);
    buf_put_byte(out, ']');
}

void fzta_workspace_text(const struct fzta_workspace_file *ws, struct buf *out) {
    const str indent = STR("  ");
    yyjson_val *root = ws->doc != nullptr ? yyjson_doc_get_root(ws->doc) : nullptr;
    struct member *m = nullptr;
    size_t n = root != nullptr ? yyjson_obj_size(root) : 0;
    size_t len = root != nullptr ? pretty_members(root, false, &m) : 0;
    bool had = false;
    buf_put_byte(out, '{');
    for (size_t i = 0; i < len; i++) {
        buf_put(out, i == 0 ? STR("\n") : STR(",\n"));
        pretty_indent(indent, 1, out);
        pretty_string(m[i].key, false, out);
        buf_put(out, STR(": "));
        if (str_eq(m[i].key, STR("folders"))) {
            ws_write_folders(ws, out);
            had = true;
        } else {
            pretty_value(m[i].val, indent, 1, 0, false, out);
        }
    }
    if (!had) {
        buf_put(out, len == 0 ? STR("\n") : STR(",\n"));
        pretty_indent(indent, 1, out);
        buf_put(out, STR("\"folders\": "));
        ws_write_folders(ws, out);
    }
    buf_put(out, STR("\n}\n"));
    if (m != nullptr) ALLOC_DROP(alloc_heap(), m, n > 0 ? n : 1);
}

STATUS static enum status ws_read(str path, struct fzta_workspace_file *out, struct fzta_cause *err) {
    struct buf data = FZTA_BUF;
    struct error why;
    if (platform_file_read(path, &data, &why) != status_ok) {
        buf_drop(&data);
        *out = (struct fzta_workspace_file){0};
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "workspace file not found: %.*s", (int)path.len, path.ptr);
        return status_failed;
    }
    enum status st = fzta_workspace_parse(buf_str(&data), path, out, err);
    buf_drop(&data);
    return st;
}

// --- Profiles ------------------------------------------------------------------------------------

void fzta_code_program(struct buf *out) {
    struct buf local = FZTA_BUF;
    (void)platform_env(platform_env_localappdata, &local);
    const char *const parts[] = {"Programs", "Microsoft VS Code", "Code.exe"};
    struct buf p = FZTA_BUF;
    buf_put(&p, buf_str(&local));
    for (size_t i = 0; i < 3; i++) {
        struct buf next = FZTA_BUF;
        platform_path_join(&next, buf_str(&p), str_from(parts[i]));
        buf_drop(&p);
        p = next;
    }
    buf_put(out, buf_str(&p));
    buf_drop(&p);
    buf_drop(&local);
}

// The folder of this PC's workspace profiles (profiles_dir), named by PROFILE_NUM.
STATUS static enum status profiles_dir(struct buf *out, struct fzta_cause *err) {
    struct buf n = FZTA_BUF;
    (void)platform_env(platform_env_profile_num, &n);
    enum status st = status_ok;
    if (n.len == 0) {
        fzta_fail(err, STR("PROFILE_NUM is not set, so this PC's profile isn't known"));
        st = status_failed;
    } else {
        struct buf dir = FZTA_BUF;
        struct buf profile = FZTA_BUF;
        buf_format(&dir, "shell-config-profile-%.*s", (int)n.len, n.ptr);
        platform_path_join(&profile, STR("D:\\profiles"), buf_str(&dir));
        platform_path_join(out, buf_str(&profile), STR("ws-profiles"));
        buf_drop(&profile);
        buf_drop(&dir);
    }
    buf_drop(&n);
    return st;
}

static void profile_walk(str dir, struct fzta_keyeds *found, bool *ok) {
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error why;
    // A missing folder lists as empty; read_dir's error is the Rust's answer to it.
    if (!platform_is_dir(dir) || platform_dir_list(dir, &names, &why) != status_ok) {
        *ok = false;
        platform_buf_list_drop(&names);
        return;
    }
    struct fzt_strings sorted = {0};
    for (size_t i = 0; i < names.len; i++) fzt_strings_push(&sorted, buf_str(&names.items[i]));
    platform_buf_list_drop(&names);
    for (size_t i = 1; i < sorted.len; i++) {
        for (size_t k = i; k > 0 && str_compare(buf_str(&sorted.items[k]), buf_str(&sorted.items[k - 1])) < 0; k--) {
            struct buf t = sorted.items[k];
            sorted.items[k] = sorted.items[k - 1];
            sorted.items[k - 1] = t;
        }
    }
    for (size_t i = 0; i < sorted.len && *ok; i++) {
        str name = buf_str(&sorted.items[i]);
        struct buf p = FZTA_BUF;
        platform_path_join(&p, dir, name);
        if (platform_is_dir(buf_str(&p))) {
            profile_walk(buf_str(&p), found, ok);
        } else if (str_ends_with(name, STR(".code-workspace"))) {
            str stem = str_slice(name, 0, name.len - 15);
            struct fzta_keyed *e = (struct fzta_keyed *)fzta_keyed_find(found, stem);
            if (e == nullptr) {
                // Kept in order by name, as the Rust's BTreeMap.
                size_t at = found->len;
                while (at > 0 && str_compare(buf_str(&found->items[at - 1].key), stem) > 0) at--;
                (void)FZT_PUSH(found);
                for (size_t k = found->len - 1; k > at; k--) found->items[k] = found->items[k - 1];
                e = &found->items[at];
                *e = (struct fzta_keyed){FZTA_BUF, FZTA_BUF, 0};
                buf_put(&e->key, stem);
            }
            buf_clear(&e->dir);
            buf_put(&e->dir, buf_str(&p));
        }
        buf_drop(&p);
    }
    fzt_strings_drop(&sorted);
}

STATUS enum status fzta_workspace_profiles_in(str dir, struct fzta_keyeds *out, struct fzta_cause *err) {
    bool ok = true;
    profile_walk(dir, out, &ok);
    if (ok) return status_ok;
    fzta_keyeds_drop(out);
    fzta_failf(err, "no workspace profiles in %.*s", (int)dir.len, dir.ptr);
    return status_failed;
}

// Each profile's name and its .code-workspace file, by name (workspace_profiles).
STATUS static enum status workspace_profiles(struct fzta_keyeds *out, struct fzta_cause *err) {
    struct buf dir = FZTA_BUF;
    enum status st = profiles_dir(&dir, err);
    if (st == status_ok) st = fzta_workspace_profiles_in(buf_str(&dir), out, err);
    buf_drop(&dir);
    return st;
}

static void ws_command_row(struct fzta_rows *out, str name, str about, str a, str b, str c) {
    struct fzt_strings words = {0};
    fzt_strings_push(&words, a);
    fzt_strings_push(&words, b);
    if (c.ptr != nullptr) fzt_strings_push(&words, c);
    struct buf action = FZTA_BUF;
    fzta_join_args(&words, &action);
    fzta_rows_push(out, name, about, buf_str(&action));
    buf_drop(&action);
    fzt_strings_drop(&words);
}

STATUS enum status fzta_workspace_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                       struct fzta_rows *out, struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    struct buf code = FZTA_BUF;
    fzta_code_program(&code);
    ws_command_row(out, STR("perpetual"), STR("the workspace"), buf_str(&code), STR(WORKSPACE_FILE), (str){0});
    struct fzta_keyeds profiles = {0};
    struct fzta_cause ignored = {0};
    if (workspace_profiles(&profiles, &ignored) == status_ok) {
        for (size_t i = 0; i < profiles.len; i++) {
            ws_command_row(out, buf_str(&profiles.items[i].key), STR("profile"), buf_str(&code),
                        buf_str(&profiles.items[i].dir), (str){0});
        }
    }
    fzta_cause_drop(&ignored);
    fzta_keyeds_drop(&profiles);
    buf_drop(&code);
    (void)err;
    return status_ok;
}

STATUS enum status fzta_ws_profile_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                        struct fzta_rows *out, struct fzta_cause *err) {
    (void)ctx;
    str verb = args->len == 1 ? buf_str(&args->items[0]) : STR("");
    if (!str_eq(verb, STR("load")) && !str_eq(verb, STR("inject")) && !str_eq(verb, STR("clone"))) {
        return fzta_usage_error(err, "ws-profiles");
    }
    struct fzta_keyeds profiles = {0};
    enum status st = workspace_profiles(&profiles, err);
    for (size_t i = 0; st == status_ok && i < profiles.len; i++) {
        str n = buf_str(&profiles.items[i].key);
        ws_command_row(out, n, STR(""), STR("workspace"), verb, n);
    }
    fzta_keyeds_drop(&profiles);
    return st;
}

STATUS enum status fzta_ws_entry_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                      struct fzta_rows *out, struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    struct fzta_workspace_file ws;
    if (ws_read(STR(WORKSPACE_FILE), &ws, err) != status_ok) return status_failed;
    for (size_t i = 1; i < ws.len; i++) {
        str p = fzta_workspace_path(&ws, i);
        ws_command_row(out, fzta_go_base(p), p, STR("workspace"), STR("remove"), p);
    }
    if (ws.len <= 1) fzta_rows_push(out, STR("no repos in the workspace"), STR(""), STR(""));
    fzta_workspace_drop(&ws);
    return status_ok;
}

// The repos of profile name: its folders after the first (profile_repos).
STATUS static enum status profile_repos(str name, struct fzt_strings *out, struct fzta_cause *err) {
    struct fzta_keyeds profiles = {0};
    if (workspace_profiles(&profiles, err) != status_ok) return status_failed;
    const struct fzta_keyed *p = fzta_keyed_find(&profiles, name);
    enum status st = status_ok;
    if (p == nullptr) {
        fzta_failf(err, "no workspace profile named %.*s", (int)name.len, name.ptr);
        st = status_failed;
    } else {
        struct fzta_workspace_file ws;
        st = ws_read(buf_str(&p->dir), &ws, err);
        if (st == status_ok && ws.len < 2) {
            fzta_failf(err, "profile %.*s has no repos", (int)name.len, name.ptr);
            st = status_failed;
        }
        for (size_t i = 1; st == status_ok && i < ws.len; i++) fzt_strings_push(out, fzta_workspace_path(&ws, i));
        fzta_workspace_drop(&ws);
    }
    fzta_keyeds_drop(&profiles);
    return st;
}

STATUS enum status fzta_workspace(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                  const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len == 0) return fzta_usage_error(err, "workspace");
    str file = STR(WORKSPACE_FILE);
    struct fzta_workspace_file ws;
    if (ws_read(file, &ws, err) != status_ok) return status_failed;
    str verb = buf_str(&args->items[0]);
    enum status st = status_ok;
    struct buf done = FZTA_BUF;
    if (str_eq(verb, STR("reset")) && args->len == 1) {
        fzta_workspace_anchor(&ws);
        buf_put(&done, STR("Workspace cleared."));
    } else if (str_eq(verb, STR("remove")) && args->len == 2) {
        str p = buf_str(&args->items[1]);
        fzta_workspace_remove(&ws, p);
        str base = fzta_go_base(p);
        buf_format(&done, "Removed %.*s from the workspace.", (int)base.len, base.ptr);
    } else if ((str_eq(verb, STR("load")) || str_eq(verb, STR("inject")) || str_eq(verb, STR("clone"))) &&
               args->len == 2) {
        str name = buf_str(&args->items[1]);
        struct fzt_strings repos = {0};
        st = profile_repos(name, &repos, err);
        if (st == status_ok) {
            bool inject = str_eq(verb, STR("inject"));
            if (!inject) fzta_workspace_anchor(&ws);
            for (size_t i = 0; i < repos.len; i++) (void)fzta_workspace_add(&ws, buf_str(&repos.items[i]));
            if (inject) {
                buf_format(&done, "Added %.*s's repos to the workspace.", (int)name.len, name.ptr);
            } else {
                buf_format(&done, "Workspace has %.*s's %zu repos.", (int)name.len, name.ptr, repos.len);
            }
        }
        fzt_strings_drop(&repos);
    } else {
        st = fzta_usage_error(err, "workspace");
    }
    if (st == status_ok) {
        struct buf text = FZTA_BUF;
        struct error why;
        fzta_workspace_text(&ws, &text);
        st = platform_file_write(file, buf_str(&text), &why);
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
        } else {
            buf_put(said, buf_str(&done));
        }
        buf_drop(&text);
    }
    buf_drop(&done);
    fzta_workspace_drop(&ws);
    return st;
}
