// The repo picker the agent launchers open (the Rust's repo_picker.rs): the Forgejo repos merged
// with this PC's checkouts and its recent Claude and Codex sessions, starred first, then recent,
// then the rest by last update.
//
// The Rust read Forgejo's pages and the starred list on threads beside the session reads; here
// they are read one after another, each bounded by Forgejo's own timeout (ORD-412).
#include <stdlib.h>

#include <buildinfo.h>

#include "fzta.h"

#define FORGEJO_TIMEOUT_MS 8000
#define RECENT_WINDOW ((int64_t)30 * 24 * 3600)
#define RECENT_LIMIT 8
#define CODEX_RECENT_FILES 300
#define FORGEJO_PAGE_SIZE 50
#define FORGEJO_HOST "forgejo.romaine.life"
#define PICK_REPOS "repos"
#define PICK_BROWSE "browse"

// Go's filepath.Dir.
static void go_dir(str p, struct buf *out) {
    str dir = STR("");
    str file = STR("");
    fzt_path_split(p, fzt_is_windows(), &dir, &file);
    fzt_path_clean(out, dir.len > 0 ? dir : STR("."), fzt_is_windows());
}


// --- Lists ---------------------------------------------------------------------------------------

void fzta_forgejo_repos_drop(struct fzta_forgejo_repos *r) {
    for (size_t i = 0; i < r->len; i++) {
        buf_drop(&r->items[i].full_name);
        buf_drop(&r->items[i].name);
        buf_drop(&r->items[i].about);
    }
    FZT_LIST_DROP(r);
}

void fzta_keyeds_drop(struct fzta_keyeds *k) {
    for (size_t i = 0; i < k->len; i++) {
        buf_drop(&k->items[i].key);
        buf_drop(&k->items[i].dir);
    }
    FZT_LIST_DROP(k);
}

const struct fzta_keyed *fzta_keyed_find(const struct fzta_keyeds *k, str key) {
    for (size_t i = 0; i < k->len; i++) {
        if (str_eq(buf_str(&k->items[i].key), key)) return &k->items[i];
    }
    return nullptr;
}

static struct fzta_keyed *keyed_find_mut(struct fzta_keyeds *k, str key) {
    return (struct fzta_keyed *)fzta_keyed_find(k, key);
}

static void keyed_push(struct fzta_keyeds *k, str key, str dir, int64_t when) {
    struct fzta_keyed *e = FZT_PUSH(k);
    *e = (struct fzta_keyed){FZTA_BUF, FZTA_BUF, when};
    buf_put(&e->key, key);
    buf_put(&e->dir, dir);
}

// Sets key's time to when unless it has a later one.
static void keyed_newer(struct fzta_keyeds *k, str key, int64_t when) {
    struct fzta_keyed *e = keyed_find_mut(k, key);
    if (e == nullptr) {
        keyed_push(k, key, STR(""), when);
    } else if (when > e->when) {
        e->when = when;
    }
}

void fzta_repo_choices_drop(struct fzta_repo_choices *c) {
    for (size_t i = 0; i < c->len; i++) {
        buf_drop(&c->items[i].name);
        buf_drop(&c->items[i].full_name);
        buf_drop(&c->items[i].about);
        buf_drop(&c->items[i].dir);
    }
    FZT_LIST_DROP(c);
}

// --- Forgejo -------------------------------------------------------------------------------------

#define NO_SIGN_IN "git has no sign-in for " FORGEJO_HOST

// The token git's credential helper keeps for Forgejo, which never asks anyone for one.
STATUS static enum status git_credential_token(struct buf *out, struct fzta_cause *err) {
    const str args[] = {STR("-c"), STR("credential.interactive=false"), STR("credential"), STR("fill")};
    const struct platform_env_var env[] = {
        {STR("GIT_TERMINAL_PROMPT"), STR("0")},
        {STR("GCM_INTERACTIVE"), STR("never")},
    };
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    struct buf here = FZTA_BUF;
    (void)platform_current_dir(&here, &why);
    enum status st = fzta_git(buf_str(&here), args, 4, env, 2, STR("protocol=https\nhost=" FORGEJO_HOST "\n\n"),
                              &ran, &why);
    buf_drop(&here);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR(NO_SIGN_IN));
    } else if (!fzta_exited_well(&ran.exit)) {
        struct buf exit = FZTA_BUF;
        fzta_exit_text(&ran.exit, &exit);
        fzta_detail(err, buf_str(&exit));
        fzta_fail(err, STR(NO_SIGN_IN));
        buf_drop(&exit);
        st = status_failed;
    } else {
        // git's stderr went nowhere in the Rust; its output here holds both, and the password line
        // is read the same.
        str rest = buf_str(&ran.output);
        bool found = false;
        while (rest.len > 0 && !found) {
            size_t nl = str_find(rest, STR("\n"));
            str line = str_slice(rest, 0, nl);
            rest = nl < rest.len ? str_slice(rest, nl + 1, rest.len - nl - 1) : STR("");
            while (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
            if (str_starts_with(line, STR("password=")) && line.len > 9) {
                buf_put(out, str_slice(line, 9, line.len - 9));
                found = true;
            }
        }
        if (!found) {
            fzta_failf(err, NO_SIGN_IN);
            st = status_failed;
        }
    }
    buf_drop(&ran.output);
    return st;
}

void fzta_forgejo_repo_of(yyjson_val *v, struct fzta_forgejo_repos *out) {
    struct fzta_forgejo_repo *r = FZT_PUSH(out);
    *r = (struct fzta_forgejo_repo){FZTA_BUF, FZTA_BUF, FZTA_BUF, false, false, 0};
    buf_put(&r->full_name, fzta_json_text(v, "full_name"));
    buf_put(&r->name, fzta_json_text(v, "name"));
    buf_put(&r->about, fzta_json_text(v, "description"));
    r->mirror = yyjson_is_true(yyjson_obj_get(v, "mirror"));
    r->archived = yyjson_is_true(yyjson_obj_get(v, "archived"));
    int64_t secs = 0;
    int32_t nanos = 0;
    if (fzta_parse_rfc3339(fzta_json_text(v, "updated_at"), &secs, &nanos)) r->updated = secs * 1000000000 + nanos;
}

#define UNREADABLE "Forgejo's answer can't be read"

// Page n of endpoint: its repos appended, and the total Forgejo says it holds (-1 when unsaid).
STATUS static enum status forgejo_page(struct netclient_client *c, str auth, str endpoint, bool wrapped, size_t n,
                                       struct fzta_forgejo_repos *out, int64_t *total, struct fzta_cause *err) {
    struct buf url = FZTA_BUF;
    buf_format(&url, FZTA_FORGEJO_BASE "api/v1%.*s%climit=%d&page=%zu", (int)endpoint.len, endpoint.ptr,
               str_find(endpoint, STR("?")) < endpoint.len ? '&' : '?', FORGEJO_PAGE_SIZE, n);
    const struct netclient_header headers[] = {{STR("Authorization"), auth}};
    struct netclient_request req = {
        .method = STR("GET"), .url = buf_str(&url), .headers = headers, .header_count = 1};
    struct netclient_response *resp = nullptr;
    struct netclient_error nerr;
    *total = -1;
    enum status st = netclient_send(c, &req, &resp, &nerr);
    buf_drop(&url);
    if (st != status_ok) {
        fzta_detail(err, netclient_error_text(&nerr));
        fzta_fail(err, STR("Forgejo can't be reached"));
        return st;
    }
    uint16_t status = netclient_response_status(resp);
    struct buf body = FZTA_BUF;
    if (status != 200) {
        netclient_response_free(resp);
        fzta_answered(err, STR("Forgejo"), status, STR(""));
        return status_failed;
    }
    str count = STR("");
    int64_t t = 0;
    if (netclient_response_header(resp, STR("X-Total-Count"), &count) && fzta_atoi(count, &t)) *total = t;
    st = netclient_response_read_all(resp, &body, &nerr);
    netclient_response_free(resp);
    if (st != status_ok) {
        fzta_detail(err, netclient_error_text(&nerr));
        fzta_fail(err, STR(UNREADABLE));
        buf_drop(&body);
        return st;
    }
    yyjson_read_err rerr;
    yyjson_doc *doc = fzta_json_read(buf_str(&body), &rerr);
    buf_drop(&body);
    if (doc == nullptr) {
        fzta_detail(err, str_from(rerr.msg));
        fzta_fail(err, STR(UNREADABLE));
        return status_failed;
    }
    yyjson_val *list = yyjson_doc_get_root(doc);
    if (wrapped) list = yyjson_obj_get(list, "data");
    if (yyjson_is_arr(list)) {
        size_t i = 0;
        size_t max = 0;
        yyjson_val *v = nullptr;
        yyjson_arr_foreach(list, i, max, v) fzta_forgejo_repo_of(v, out);
    } else if (list != nullptr && !yyjson_is_null(list)) {
        fzta_failf(err, UNREADABLE);
        st = status_failed;
    }
    yyjson_doc_free(doc);
    return st;
}

// Every page of endpoint.
STATUS static enum status forgejo_list(struct netclient_client *c, str auth, str endpoint, bool wrapped,
                                       struct fzta_forgejo_repos *out, struct fzta_cause *err) {
    int64_t total = -1;
    size_t before = out->len;
    if (forgejo_page(c, auth, endpoint, wrapped, 1, out, &total, err) != status_ok) return status_failed;
    if (total < 0) {
        size_t got = out->len - before;
        for (size_t n = 2; got == FORGEJO_PAGE_SIZE; n++) {
            size_t at = out->len;
            int64_t unused = 0;
            if (forgejo_page(c, auth, endpoint, wrapped, n, out, &unused, err) != status_ok) return status_failed;
            got = out->len - at;
        }
        return status_ok;
    }
    size_t pages = ((size_t)total + FORGEJO_PAGE_SIZE - 1) / FORGEJO_PAGE_SIZE;
    for (size_t n = 2; n <= pages; n++) {
        int64_t unused = 0;
        if (forgejo_page(c, auth, endpoint, wrapped, n, out, &unused, err) != status_ok) return status_failed;
    }
    return status_ok;
}

// The repos to offer (mirrors and archived ones left out) and the starred names, lower case.
STATUS static enum status forgejo_repos(struct fzta_forgejo_repos *out, struct fzt_strings *starred,
                                        struct fzta_cause *err) {
    struct buf token = FZTA_BUF;
    if (git_credential_token(&token, err) != status_ok) {
        buf_drop(&token);
        return status_failed;
    }
    struct buf auth = FZTA_BUF;
    buf_format(&auth, "token %.*s", (int)token.len, token.ptr);
    buf_drop(&token);
    struct netclient_options o = {.dial_ms = FORGEJO_TIMEOUT_MS,
                                  .headers_ms = FORGEJO_TIMEOUT_MS,
                                  .idle_ms = FORGEJO_TIMEOUT_MS,
                                  .no_retry = true};
    struct netclient_client *c = netclient_client_new(&o);
    struct fzta_forgejo_repos all = {0};
    struct fzta_forgejo_repos stars = {0};
    // The whole list's failure is the one said when both fail, as the Rust checked it first.
    enum status st = forgejo_list(c, buf_str(&auth), STR("/repos/search?sort=updated&order=desc&brief=true"), true,
                                  &all, err);
    if (st == status_ok) st = forgejo_list(c, buf_str(&auth), STR("/user/starred?brief=true"), false, &stars, err);
    netclient_client_free(c);
    buf_drop(&auth);
    if (st == status_ok) {
        for (size_t i = 0; i < stars.len; i++) {
            struct buf l = FZTA_BUF;
            uniseg_lowercase(&l, buf_str(&stars.items[i].name));
            fzt_strings_push(starred, buf_str(&l));
            buf_drop(&l);
        }
        for (size_t i = 0; i < all.len; i++) {
            struct fzta_forgejo_repo *r = &all.items[i];
            if (r->mirror || r->archived) {
                buf_drop(&r->full_name);
                buf_drop(&r->name);
                buf_drop(&r->about);
                continue;
            }
            *FZT_PUSH(out) = *r;
        }
        FZT_LIST_DROP(&all);
    } else {
        fzta_forgejo_repos_drop(&all);
    }
    fzta_forgejo_repos_drop(&stars);
    return st;
}

// --- This PC's checkouts -------------------------------------------------------------------------

str fzta_remote_name(str u) {
    while (u.len > 0 && u.ptr[u.len - 1] == '/') u.len--;
    if (str_ends_with(u, STR(".git"))) u.len -= 4;
    for (size_t i = u.len; i > 0; i--) {
        if (u.ptr[i - 1] == '/' || u.ptr[i - 1] == ':') return str_slice(u, i, u.len - i);
    }
    return u;
}

static bool git_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

static str git_trim_start(str s) {
    while (s.len > 0 && git_space(s.ptr[0])) s = str_slice(s, 1, s.len - 1);
    return s;
}

bool fzta_origin_url(str config, str *url) {
    const str header = STR("[remote \"origin\"]");
    size_t start = 0;
    bool found = false;
    for (size_t at = 0; !found && at + header.len <= config.len;) {
        str rest = str_slice(config, at, config.len - at);
        size_t i = str_find(rest, header);
        if (i == rest.len) break;
        i += at;
        if (i == 0 || config.ptr[i - 1] == '\n') {
            start = i + header.len;
            found = true;
        }
        at = i + 1;
    }
    if (!found) return false;
    str rest = str_slice(config, start, config.len - start);
    bool first = true;
    while (rest.len > 0) {
        size_t nl = str_find(rest, STR("\n"));
        size_t n = nl < rest.len ? nl + 1 : rest.len;
        str line = str_slice(rest, 0, n);
        rest = str_slice(rest, n, rest.len - n);
        bool bracket = str_find(line, STR("[")) < line.len;
        if (first) {
            first = false;
            if (bracket) return false;
            continue;
        }
        str t = git_trim_start(line);
        if (str_starts_with(t, STR("url"))) {
            str after = git_trim_start(str_slice(t, 3, t.len - 3));
            if (after.len > 0 && after.ptr[0] == '=') {
                str v = git_trim_start(str_slice(after, 1, after.len - 1));
                size_t e = 0;
                while (e < v.len && !git_space(v.ptr[e])) e++;
                if (e > 0) {
                    *url = str_slice(v, 0, e);
                    return true;
                }
            }
        }
        if (bracket) return false;
    }
    return false;
}

// The repo name a folder holds a checkout of, or false when it isn't one (checkout_name).
static bool checkout_name(str dir, struct buf *out) {
    struct buf git = FZTA_BUF;
    platform_path_join(&git, dir, STR(".git"));
    bool any = platform_file_exists(buf_str(&git));
    if (any && platform_is_dir(buf_str(&git))) {
        struct buf cfg_path = FZTA_BUF;
        struct buf cfg = FZTA_BUF;
        struct error why;
        platform_path_join(&cfg_path, buf_str(&git), STR("config"));
        str url = STR("");
        if (platform_file_read(buf_str(&cfg_path), &cfg, &why) == status_ok && fzta_origin_url(buf_str(&cfg), &url)) {
            str name = fzta_remote_name(url);
            buf_put(out, name);
        }
        buf_drop(&cfg);
        buf_drop(&cfg_path);
    }
    buf_drop(&git);
    if (!any) return false;
    if (out->len > 0) return true;
    str name = platform_path_file_name(dir);
    buf_put(out, name);
    return name.len > 0;
}

// The checkout of each repo name (lower case): root's folders in order, then extra; the first one
// found for a name is kept (local_checkouts).
static void local_checkouts(str root, const struct fzt_strings *extra, struct fzta_keyeds *out) {
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct fzt_strings dirs = {0};
    struct error why;
    if (platform_dir_list(root, &names, &why) == status_ok) {
        for (size_t i = 0; i < names.len; i++) {
            struct buf p = FZTA_BUF;
            platform_path_join(&p, root, buf_str(&names.items[i]));
            if (platform_is_dir(buf_str(&p))) fzt_strings_push(&dirs, buf_str(&p));
            buf_drop(&p);
        }
    }
    platform_buf_list_drop(&names);
    if (dirs.len > 1) qsort(dirs.items, dirs.len, sizeof dirs.items[0], fzta_compare_bufs);
    for (size_t i = 0; i < extra->len; i++) fzt_strings_push(&dirs, buf_str(&extra->items[i]));
    for (size_t i = 0; i < dirs.len; i++) {
        struct buf name = FZTA_BUF;
        if (checkout_name(buf_str(&dirs.items[i]), &name)) {
            struct buf key = FZTA_BUF;
            uniseg_lowercase(&key, buf_str(&name));
            if (fzta_keyed_find(out, buf_str(&key)) == nullptr) keyed_push(out, buf_str(&key), buf_str(&dirs.items[i]), 0);
            buf_drop(&key);
        }
        buf_drop(&name);
    }
    fzt_strings_drop(&dirs);
}

// The checkouts home-sync manages on this PC: shell-config and each profile's repo
// (managed_checkouts).
static void managed_checkouts(str state_file, str computer, struct fzt_strings *out) {
    struct buf data = FZTA_BUF;
    struct error why;
    if (platform_file_read(state_file, &data, &why) != status_ok) {
        buf_drop(&data);
        return;
    }
    yyjson_doc *doc = fzta_json_read(buf_str(&data), nullptr);
    buf_drop(&data);
    if (doc == nullptr) return;
    yyjson_val *state = yyjson_doc_get_root(doc);
    str shell = fzta_json_text(state, "shellConfig");
    if (shell.len > 0) fzt_strings_push(out, shell);
    yyjson_val *machines = yyjson_obj_get(state, "machines");
    size_t i = 0;
    size_t max = 0;
    yyjson_val *k = nullptr;
    yyjson_val *m = nullptr;
    if (yyjson_is_obj(machines)) {
        yyjson_obj_foreach(machines, i, max, k, m) {
            if (!fzta_ascii_fold_eq(fzta_json_text(m, "computer"), computer)) continue;
            yyjson_val *profiles = yyjson_obj_get(m, "profiles");
            if (!yyjson_is_obj(profiles)) continue;
            size_t pi = 0;
            size_t pmax = 0;
            yyjson_val *pk = nullptr;
            yyjson_val *pv = nullptr;
            yyjson_obj_foreach(profiles, pi, pmax, pk, pv) {
                if (!yyjson_is_str(pv)) continue;
                struct buf dir = FZTA_BUF;
                go_dir((str){yyjson_get_str(pv), yyjson_get_len(pv)}, &dir);
                for (;;) {
                    struct buf up = FZTA_BUF;
                    go_dir(buf_str(&dir), &up);
                    bool top = str_eq(buf_str(&up), buf_str(&dir));
                    if (top) {
                        buf_drop(&up);
                        break;
                    }
                    struct buf git = FZTA_BUF;
                    platform_path_join(&git, buf_str(&dir), STR(".git"));
                    bool found = platform_file_exists(buf_str(&git));
                    buf_drop(&git);
                    if (found) {
                        fzt_strings_push(out, buf_str(&dir));
                        buf_drop(&up);
                        break;
                    }
                    buf_drop(&dir);
                    dir = up;
                }
                buf_drop(&dir);
            }
        }
    }
    yyjson_doc_free(doc);
}

// --- Recent sessions -----------------------------------------------------------------------------

void fzta_claude_project_key(str dir, struct buf *out) {
    for (size_t i = 0; i < dir.len; i++) {
        char c = dir.ptr[i];
        bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (alnum) {
            buf_put_byte(out, c);
            continue;
        }
        // One '-' for each character, a multi-byte one included.
        if (((unsigned char)c & 0xC0u) != 0x80u) buf_put_byte(out, '-');
    }
}

// The newest Claude session in each checkout since since (claude_recent), into recent.
static void claude_recent(str projects, const struct fzta_keyeds *checkouts, int64_t since, struct fzta_keyeds *recent) {
    struct fzta_keyeds keys = {0}; // project key → repo name
    for (size_t i = 0; i < checkouts->len; i++) {
        struct buf key = FZTA_BUF;
        fzta_claude_project_key(buf_str(&checkouts->items[i].dir), &key);
        struct fzta_keyed *e = keyed_find_mut(&keys, buf_str(&key));
        if (e == nullptr) {
            keyed_push(&keys, buf_str(&key), buf_str(&checkouts->items[i].key), 0);
        } else {
            buf_clear(&e->dir);
            buf_put(&e->dir, buf_str(&checkouts->items[i].key));
        }
        buf_drop(&key);
    }
    char sep = platform_path_separator();
    struct buf wt_path = FZTA_BUF;
    buf_format(&wt_path, "%c.claude%cworktrees%c", sep, sep, sep);
    struct buf worktree = FZTA_BUF;
    fzta_claude_project_key(buf_str(&wt_path), &worktree);
    buf_drop(&wt_path);
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error why;
    if (platform_dir_list(projects, &names, &why) == status_ok) {
        for (size_t i = 0; i < names.len; i++) {
            str key = buf_str(&names.items[i]);
            size_t at = str_find(key, buf_str(&worktree));
            if (at > 0 && at < key.len) key.len = at;
            const struct fzta_keyed *name = fzta_keyed_find(&keys, key);
            if (name == nullptr) continue;
            struct buf dir = FZTA_BUF;
            platform_path_join(&dir, projects, buf_str(&names.items[i]));
            struct platform_buf_list files;
            platform_buf_list_init(&files, alloc_heap());
            if (platform_is_dir(buf_str(&dir)) && platform_dir_list(buf_str(&dir), &files, &why) == status_ok) {
                for (size_t f = 0; f < files.len; f++) {
                    if (!str_ends_with(buf_str(&files.items[f]), STR(".jsonl"))) continue;
                    struct buf p = FZTA_BUF;
                    platform_path_join(&p, buf_str(&dir), buf_str(&files.items[f]));
                    int64_t m = 0;
                    if (platform_file_modified(buf_str(&p), &m, &why) == status_ok && m > since) {
                        keyed_newer(recent, buf_str(&name->dir), m);
                    }
                    buf_drop(&p);
                }
            }
            platform_buf_list_drop(&files);
            buf_drop(&dir);
        }
    }
    platform_buf_list_drop(&names);
    buf_drop(&worktree);
    fzta_keyeds_drop(&keys);
}

// A folder's entries, as full paths in order.
static void codex_level(str dir, struct fzt_strings *out) {
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error why;
    if (platform_dir_list(dir, &names, &why) == status_ok) {
        for (size_t i = 0; i < names.len; i++) {
            struct buf p = FZTA_BUF;
            platform_path_join(&p, dir, buf_str(&names.items[i]));
            fzt_strings_push(out, buf_str(&p));
            buf_drop(&p);
        }
    }
    platform_buf_list_drop(&names);
    if (out->len > 1) qsort(out->items, out->len, sizeof out->items[0], fzta_compare_bufs);
}

struct dated {
    struct buf path;
    int64_t when;
    size_t at;
};

static int newest_dated(const void *a, const void *b) {
    const struct dated *x = a;
    const struct dated *y = b;
    if (x->when != y->when) return x->when > y->when ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

// A Codex transcript's working folder and source, from its first line (codex_session_start).
static void codex_session_start(str file, struct buf *cwd, struct buf *source) {
    struct platform_file fh;
    struct error why;
    if (platform_file_open(file, platform_open_read, &fh, &why) != status_ok) return;
    struct buf line = FZTA_BUF;
    char chunk[65536];
    for (;;) {
        size_t got = 0;
        if (platform_file_read_some(fh, chunk, sizeof chunk, &got, &why) != status_ok || got == 0) break;
        str part = {chunk, got};
        size_t nl = str_find(part, STR("\n"));
        buf_put(&line, str_slice(part, 0, nl < got ? nl + 1 : got));
        if (nl < got) break;
    }
    platform_file_close(&fh);
    yyjson_doc *doc = fzta_json_read(buf_str(&line), nullptr);
    buf_drop(&line);
    if (doc == nullptr) return;
    yyjson_val *meta = yyjson_doc_get_root(doc);
    if (str_eq(fzta_json_text(meta, "type"), STR("session_meta"))) {
        yyjson_val *p = yyjson_obj_get(meta, "payload");
        buf_put(cwd, fzta_json_text(p, "cwd"));
        buf_put(source, fzta_json_text(p, "source"));
    }
    yyjson_doc_free(doc);
}

// The newest Codex session in each checkout since since, from the newest transcripts
// (codex_recent), into recent.
static void codex_recent(str sessions, const struct fzta_keyeds *checkouts, int64_t since, struct fzta_keyeds *recent) {
    struct dated *found = nullptr;
    size_t len = 0;
    size_t cap = 0;
    struct fzt_strings ys = {0};
    codex_level(sessions, &ys);
    for (size_t y = 0; y < ys.len; y++) {
        struct fzt_strings ms = {0};
        codex_level(buf_str(&ys.items[y]), &ms);
        for (size_t m = 0; m < ms.len; m++) {
            struct fzt_strings ds = {0};
            codex_level(buf_str(&ms.items[m]), &ds);
            for (size_t d = 0; d < ds.len; d++) {
                struct fzt_strings fs = {0};
                codex_level(buf_str(&ds.items[d]), &fs);
                for (size_t f = 0; f < fs.len; f++) {
                    str p = buf_str(&fs.items[f]);
                    int64_t t = 0;
                    struct error why;
                    if (!str_ends_with(platform_path_file_name(p), STR(".jsonl")) ||
                        platform_path_file_name(p).len <= 6 ||
                        platform_file_modified(p, &t, &why) != status_ok || t <= since) {
                        continue;
                    }
                    if (len == cap) {
                        size_t grown = cap == 0 ? 64 : cap * 2;
                        struct dated *more = ALLOC(alloc_heap(), struct dated, grown);
                        for (size_t k = 0; k < len; k++) more[k] = found[k];
                        if (found != nullptr) ALLOC_DROP(alloc_heap(), found, cap);
                        found = more;
                        cap = grown;
                    }
                    found[len] = (struct dated){FZTA_BUF, t, len};
                    buf_put(&found[len].path, p);
                    len++;
                }
                fzt_strings_drop(&fs);
            }
            fzt_strings_drop(&ds);
        }
        fzt_strings_drop(&ms);
    }
    fzt_strings_drop(&ys);
    if (len > 1) qsort(found, len, sizeof found[0], newest_dated);
    for (size_t i = 0; i < len; i++) {
        if (i < CODEX_RECENT_FILES) {
            struct buf cwd = FZTA_BUF;
            struct buf source = FZTA_BUF;
            codex_session_start(buf_str(&found[i].path), &cwd, &source);
            if (cwd.len > 0 && !str_eq(buf_str(&source), STR("exec"))) {
                for (size_t c = 0; c < checkouts->len; c++) {
                    if (fzta_in_checkout(buf_str(&cwd), buf_str(&checkouts->items[c].dir))) {
                        keyed_newer(recent, buf_str(&checkouts->items[c].key), found[i].when);
                    }
                }
            }
            buf_drop(&source);
            buf_drop(&cwd);
        }
        buf_drop(&found[i].path);
    }
    if (found != nullptr) ALLOC_DROP(alloc_heap(), found, cap);
}

bool fzta_in_checkout(str folder, str dir) {
    bool windows = fzt_is_windows();
    struct buf f = FZTA_BUF;
    struct buf d = FZTA_BUF;
    fzt_path_clean(&f, folder, windows);
    fzt_path_clean(&d, dir, windows);
    bool in = fzta_ascii_fold_eq(buf_str(&f), buf_str(&d));
    if (!in) {
        struct fzt_strings parts = {0};
        fzt_strings_push(&parts, buf_str(&d));
        fzt_strings_push(&parts, STR(".claude"));
        fzt_strings_push(&parts, STR("worktrees"));
        struct buf prefix = FZTA_BUF;
        fzt_path_join(&prefix, &parts, windows);
        buf_put_byte(&prefix, windows ? '\\' : '/');
        str fs = buf_str(&f);
        in = fs.len > prefix.len && fzta_ascii_fold_eq(str_slice(fs, 0, prefix.len), buf_str(&prefix));
        buf_drop(&prefix);
        fzt_strings_drop(&parts);
    }
    buf_drop(&d);
    buf_drop(&f);
    return in;
}

// Keeps the limit newest (newest_only).
static void newest_only(struct fzta_keyeds *recent, size_t limit) {
    for (size_t i = 1; i < recent->len; i++) {
        for (size_t k = i; k > 0 && recent->items[k].when > recent->items[k - 1].when; k--) {
            struct fzta_keyed t = recent->items[k];
            recent->items[k] = recent->items[k - 1];
            recent->items[k - 1] = t;
        }
    }
    while (recent->len > limit) {
        recent->len--;
        buf_drop(&recent->items[recent->len].key);
        buf_drop(&recent->items[recent->len].dir);
    }
}

// --- The choices ---------------------------------------------------------------------------------

struct ranked_choice {
    struct fzta_repo_choice c;
    struct buf lname;
    size_t at;
};

static int rank_of(const struct fzta_repo_choice *c) { return c->starred ? 0 : c->has_recent ? 1 : 2; }

static int choice_order(const void *a, const void *b) {
    const struct ranked_choice *x = a;
    const struct ranked_choice *y = b;
    int ra = rank_of(&x->c);
    int rb = rank_of(&y->c);
    int by = 0;
    if (ra != rb) {
        by = ra < rb ? -1 : 1;
    } else if (ra == 0) {
        by = str_compare(buf_str(&x->lname), buf_str(&y->lname));
    } else if (ra == 1) {
        by = x->c.recent == y->c.recent ? 0 : x->c.recent > y->c.recent ? -1 : 1;
    } else {
        by = x->c.updated == y->c.updated ? str_compare(buf_str(&x->lname), buf_str(&y->lname))
             : x->c.updated > y->c.updated ? -1
                                           : 1;
    }
    if (by != 0) return by < 0 ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

static bool has_string(const struct fzt_strings *s, str v) {
    for (size_t i = 0; i < s->len; i++) {
        if (str_eq(buf_str(&s->items[i]), v)) return true;
    }
    return false;
}

void fzta_repo_choices(const struct fzta_forgejo_repos *repos, const struct fzt_strings *starred, bool listed,
                       const struct fzta_keyeds *checkouts, const struct fzta_keyeds *recent,
                       struct fzta_repo_choices *out) {
    size_t n = listed ? repos->len : checkouts->len;
    if (n == 0) return;
    struct ranked_choice *all = ALLOC(alloc_heap(), struct ranked_choice, n);
    if (listed) {
        for (size_t i = 0; i < n; i++) {
            const struct fzta_forgejo_repo *r = &repos->items[i];
            struct ranked_choice *rc = &all[i];
            *rc = (struct ranked_choice){{FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, false, false, 0, r->updated},
                                         FZTA_BUF, i};
            uniseg_lowercase(&rc->lname, buf_str(&r->name));
            buf_put(&rc->c.name, buf_str(&r->name));
            buf_put(&rc->c.full_name, buf_str(&r->full_name));
            buf_put(&rc->c.about, buf_str(&r->about));
            const struct fzta_keyed *co = fzta_keyed_find(checkouts, buf_str(&rc->lname));
            if (co != nullptr) buf_put(&rc->c.dir, buf_str(&co->dir));
            rc->c.starred = has_string(starred, buf_str(&rc->lname));
            const struct fzta_keyed *re = fzta_keyed_find(recent, buf_str(&rc->lname));
            if (re != nullptr) {
                rc->c.has_recent = true;
                rc->c.recent = re->when;
            }
        }
    } else {
        // The checkouts by name.
        size_t *order = ALLOC(alloc_heap(), size_t, n);
        for (size_t i = 0; i < n; i++) order[i] = i;
        for (size_t i = 1; i < n; i++) {
            for (size_t k = i; k > 0 && str_compare(buf_str(&checkouts->items[order[k]].key),
                                                    buf_str(&checkouts->items[order[k - 1]].key)) < 0;
                 k--) {
                size_t t = order[k];
                order[k] = order[k - 1];
                order[k - 1] = t;
            }
        }
        for (size_t i = 0; i < n; i++) {
            const struct fzta_keyed *co = &checkouts->items[order[i]];
            struct ranked_choice *rc = &all[i];
            *rc = (struct ranked_choice){{FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, false, false, 0, 0}, FZTA_BUF, i};
            buf_put(&rc->c.name, fzta_go_base(buf_str(&co->dir)));
            uniseg_lowercase(&rc->lname, buf_str(&rc->c.name));
            buf_put(&rc->c.dir, buf_str(&co->dir));
            const struct fzta_keyed *re = fzta_keyed_find(recent, buf_str(&co->key));
            if (re != nullptr) {
                rc->c.has_recent = true;
                rc->c.recent = re->when;
            }
        }
        ALLOC_DROP(alloc_heap(), order, n);
    }
    qsort(all, n, sizeof all[0], choice_order);
    for (size_t i = 0; i < n; i++) {
        *FZT_PUSH(out) = all[i].c;
        buf_drop(&all[i].lname);
    }
    ALLOC_DROP(alloc_heap(), all, n);
}

void fzta_repo_describe(const struct fzta_repo_choice *c, int64_t now, struct buf *out) {
    bool first = true;
#define PART() (first ? (void)(first = false) : buf_put(out, STR(" \xC2\xB7 ")))
    if (c->starred) {
        PART();
        buf_put(out, STR("\xE2\x98\x85 starred"));
    }
    if (c->has_recent) {
        PART();
        buf_put(out, STR("last session "));
        fzta_ago(c->recent, now, out);
    }
    if (c->dir.len == 0) {
        PART();
        buf_put(out, STR("not on this PC: clones into " FZTA_REPOS_ROOT));
    }
    if (c->full_name.len > 0) {
        PART();
        str f = buf_str(&c->full_name);
        size_t slash = f.len;
        for (size_t i = f.len; i > 0; i--) {
            if (f.ptr[i - 1] == '/') {
                slash = i - 1;
                break;
            }
        }
        buf_put(out, slash == f.len ? STR(".") : slash == 0 ? STR("/") : str_slice(f, 0, slash));
    }
    if (c->about.len > 0) {
        PART();
        fzta_one_line(buf_str(&c->about), 80, out);
    }
#undef PART
}

static void pick_row(struct fzt_items *items, str name, str about, str action) {
    struct fzt_item *it = fzt_items_push(items);
    it->parent_idx = -1;
    it->property_of = -1;
    fzt_strings_push(&it->fields, name);
    fzt_strings_push(&it->fields, about);
    fzt_item_set_action(it, STR("command"), action);
}

void fzta_repo_pick_items(const struct fzta_repo_choices *choices, int64_t now, struct fzt_items *out) {
    struct fzt_item *h = fzt_items_push(out);
    h->depth = -1;
    fzt_strings_push(&h->fields, STR("Repo"));
    fzt_strings_push(&h->fields,
                     STR("\xE2\x98\x85 starred on Forgejo \xC2\xB7 last session here \xC2\xB7 owner \xC2\xB7 about"));
    pick_row(out, STR(FZTA_REPOS_ROOT), STR("start in the repos folder itself, no repo"), STR(PICK_REPOS));
    pick_row(out, STR("browse folders\xE2\x80\xA6"), STR("pick any folder"), STR(PICK_BROWSE));
    for (size_t i = 0; i < choices->len; i++) {
        struct buf about = FZTA_BUF;
        struct buf at = FZTA_BUF;
        fzta_repo_describe(&choices->items[i], now, &about);
        buf_format(&at, "%zu", i);
        pick_row(out, buf_str(&choices->items[i].name), buf_str(&about), buf_str(&at));
        buf_drop(&at);
        buf_drop(&about);
    }
}

// --- Picking -------------------------------------------------------------------------------------

STATUS enum status fzta_pick_row(struct fzt_items *items, str title, struct buf *target, bool *picked,
                                 struct fzta_cause *err) {
    *picked = false;
    struct fzt_config cfg = {.border = true, .hide_palette = true, .header_lines = 1};
    fzt_set(&cfg.title, title);
    struct fzt_terminal_pick pick = {0};
    struct error why;
    enum status st = fzt_terminal_run(items, &cfg, buildinfo_version(), &pick, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else if (str_eq(buf_str(&pick.kind), STR("select")) && pick.has_item && pick.item.has_action) {
        buf_put(target, buf_str(&pick.item.action_target));
        *picked = true;
    }
    fzt_terminal_pick_drop(&pick);
    return st;
}

void fzta_home_state(struct buf *out) {
    buf_clear(out);
    struct buf local = FZTA_BUF;
    if (platform_env(platform_env_localappdata, &local) && local.len > 0) {
        platform_path_join(out, buf_str(&local), STR(FZTA_HOME_STATE));
    }
    buf_drop(&local);
}

// The folder to start agent in, from the repo picker (choose_repo_folder).
STATUS static enum status choose_repo_folder(const struct fzta_writer *out, str agent, struct buf *dir,
                                             struct fzta_cause *err) {
    struct buf home = FZTA_BUF;
    struct buf computer = FZTA_BUF;
    (void)platform_env(fzt_is_windows() ? platform_env_userprofile : platform_env_home, &home);
    platform_hostname(&computer);
    struct fzt_strings managed = {0};
    struct fzta_keyeds checkouts = {0};
    struct buf state = FZTA_BUF;
    fzta_home_state(&state);
    managed_checkouts(buf_str(&state), buf_str(&computer), &managed);
    buf_drop(&state);
    local_checkouts(STR(FZTA_REPOS_ROOT), &managed, &checkouts);
    fzt_strings_drop(&managed);
    int64_t now = platform_unix_ms() / 1000;
    int64_t since = now - RECENT_WINDOW;
    struct fzta_forgejo_repos repos = {0};
    struct fzt_strings starred = {0};
    struct fzta_cause list_err = {0};
    bool listed = forgejo_repos(&repos, &starred, &list_err) == status_ok;
    struct fzta_keyeds recent = {0};
    struct buf p = FZTA_BUF;
    struct buf q = FZTA_BUF;
    platform_path_join(&p, buf_str(&home), STR(".claude"));
    platform_path_join(&q, buf_str(&p), STR("projects"));
    claude_recent(buf_str(&q), &checkouts, since, &recent);
    buf_clear(&p);
    buf_clear(&q);
    platform_path_join(&p, buf_str(&home), STR(".codex"));
    platform_path_join(&q, buf_str(&p), STR("sessions"));
    codex_recent(buf_str(&q), &checkouts, since, &recent);
    buf_drop(&q);
    buf_drop(&p);
    newest_only(&recent, RECENT_LIMIT);
    struct fzta_repo_choices choices = {0};
    fzta_repo_choices(&repos, &starred, listed, &checkouts, &recent, &choices);
    struct buf title = FZTA_BUF;
    if (listed) {
        buf_format(&title, "Start %.*s in (%zu repos)", (int)agent.len, agent.ptr, choices.len);
    } else {
        struct buf name = FZTA_BUF;
        struct buf said = FZTA_BUF;
        buf_format(&name, "repo picker for %.*s", (int)agent.len, agent.ptr);
        fzta_said_or(&list_err, STR("Forgejo's list didn't load"));
        fzta_log_failure(STR(""), buf_str(&name), STR(""), &list_err, &said);
        buf_format(&title, "Start %.*s in: %.*s, so only this PC's repos are listed", (int)agent.len, agent.ptr,
                   (int)said.len, said.ptr);
        buf_drop(&said);
        buf_drop(&name);
    }
    fzta_cause_drop(&list_err);
    struct fzt_items items = {0};
    fzta_repo_pick_items(&choices, platform_unix_ms() / 1000, &items);
    struct buf target = FZTA_BUF;
    bool picked = false;
    enum status st = fzta_pick_row(&items, buf_str(&title), &target, &picked, err);
    if (st == status_ok && picked) {
        str t = buf_str(&target);
        int64_t i = -1;
        if (str_eq(t, STR(PICK_REPOS))) {
            buf_put(dir, STR(FZTA_REPOS_ROOT));
        } else if (str_eq(t, STR(PICK_BROWSE))) {
            // The Rust opened the folder picker titled "Start {agent} in" at browse_start.
            st = fzta_pick_folder(dir, err);
        } else if (!fzta_atoi(t, &i) || i < 0 || (size_t)i >= choices.len) {
            fzta_failf(err, "the picker returned a row it wasn't given");
            st = status_failed;
        } else if (choices.items[i].dir.len > 0) {
            buf_put(dir, buf_str(&choices.items[i].dir));
        } else {
            st = fzta_repo_checkout(out, STR(FZTA_REPOS_ROOT), buf_str(&choices.items[i].full_name), dir, err);
        }
    }
    buf_drop(&target);
    buf_drop(&title);
    fzta_repo_choices_drop(&choices);
    fzta_keyeds_drop(&recent);
    fzt_strings_drop(&starred);
    fzta_forgejo_repos_drop(&repos);
    fzta_keyeds_drop(&checkouts);
    buf_drop(&computer);
    buf_drop(&home);
    return st;
}

STATUS enum status fzta_launch_folder(const struct fzta_writer *out, str agent, str browse_start,
                                      const struct fzt_strings *args, struct buf *dir, struct fzta_cause *err) {
    (void)browse_start;
    // With a folder named, the Rust opened the folder picker there.
    if (args->len == 1) return fzta_pick_folder(dir, err);
    return choose_repo_folder(out, agent, dir, err);
}
