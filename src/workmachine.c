// A work machine's menu (the Rust's frontend/workmachine.rs; Go: workmachine.go). A work machine
// (the EA Linux laptop, the work Mac) never reaches home services (AT-7), so it can't sign in to
// the tree API. Its menu is trees/profile-<PROFILE_NUM>-menu.json in romaine-life/at, read from
// the repo's private GitHub copy with the machine's own GitHub login, from the same checkout the
// shell's `at` reads. Saving pushes the next version to the GitHub copy's main. The home PCs run
// Windows; the work machines don't. git runs through fzta_git, one of c-checker's listed sites.
#include <yyjson.h>

#include <platform.h>

#include "fzta.h"

bool fzta_work_machine_tree(struct buf *out) {
    if (fzt_is_windows()) return false;
    struct buf n = FZTA_BUF;
    (void)platform_env(platform_env_profile_num, &n);
    str num = fzt_trim_space(buf_str(&n));
    bool work = num.len > 0;
    if (work) buf_format(out, "trees/profile-%.*s-menu.json", (int)num.len, num.ptr);
    buf_drop(&n);
    return work;
}

void fzta_work_store(struct buf *out) {
    struct buf cache = FZTA_BUF;
    if (!platform_env(platform_env_xdg_cache, &cache) || cache.len == 0) {
        struct buf home = FZTA_BUF;
        buf_clear(&cache);
        (void)platform_env(platform_env_home, &home);
        platform_path_join(&cache, buf_str(&home), STR(".cache"));
        buf_drop(&home);
    }
    struct buf menu = FZTA_BUF;
    platform_path_join(&menu, buf_str(&cache), STR("at-menu"));
    platform_path_join(out, buf_str(&menu), STR("store"));
    buf_drop(&menu);
    buf_drop(&cache);
}

// Replaces each `from` in text with `to`.
static void replace_all(struct buf *text, str from, str to) {
    struct buf out = FZTA_BUF;
    str rest = buf_str(text);
    for (size_t at = str_find(rest, from); at < rest.len; at = str_find(rest, from)) {
        buf_put(&out, str_slice(rest, 0, at));
        buf_put(&out, to);
        rest = str_slice(rest, at + from.len, rest.len - at - from.len);
    }
    buf_put(&out, rest);
    buf_clear(text);
    buf_put(text, buf_str(&out));
    buf_drop(&out);
}

void fzta_work_file(int64_t version, str updated_at, str tree, struct buf *out) {
    struct buf compact = FZTA_BUF;
    // updated_at is a time this program wrote, so it needs no escaping.
    buf_format(&compact, "{\"version\":%lld,\"updatedAt\":\"%.*s\",\"tree\":", (long long)version,
               (int)updated_at.len, updated_at.ptr);
    fzta_tree_json(tree, &compact);
    buf_put_byte(&compact, '}');
    yyjson_doc *doc = fzta_json_read(buf_str(&compact), nullptr);
    if (doc == nullptr) fault("a tree file that isn't JSON");
    struct buf text = FZTA_BUF;
    fzta_json_write_flags(yyjson_doc_get_root(doc), YYJSON_WRITE_PRETTY_TWO_SPACES, &text);
    yyjson_doc_free(doc);
    // encoding/json's Encoder escapes U+2028 and U+2029 even with HTML escaping off.
    replace_all(&text, STR(" "), STR("\\u2028"));
    replace_all(&text, STR(" "), STR("\\u2029"));
    buf_put(out, buf_str(&text));
    buf_put_byte(out, '\n');
    buf_drop(&text);
    buf_drop(&compact);
}

// git's standard output, or what it said; git -C dir.
STATUS static enum status work_git(str dir, const str *args, size_t count, struct buf *out,
                                   struct fzta_cause *err) {
    struct buf label = FZTA_BUF;
    buf_format(&label, "git %.*s", (int)args[0].len, args[0].ptr);
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    enum status st = fzta_git(dir, args, count, nullptr, 0, STR(""), &ran, &why);
    if (st != status_ok) {
        fzta_detailf(err, "%.*s: %.*s: ", (int)label.len, label.ptr, (int)error_text(&why).len, error_text(&why).ptr);
    } else if (!fzta_exited_well(&ran.exit)) {
        struct buf exit = FZTA_BUF;
        fzta_exit_text(&ran.exit, &exit);
        str said = fzt_trim_space(buf_str(&ran.output));
        fzta_detailf(err, "%.*s: %.*s: %.*s", (int)label.len, label.ptr, (int)exit.len, exit.ptr, (int)said.len,
                     said.ptr);
        buf_drop(&exit);
        st = status_failed;
    } else if (out != nullptr) {
        buf_put(out, buf_str(&ran.output));
    }
    buf_drop(&ran.output);
    buf_drop(&label);
    return st;
}

STATUS enum status fzta_fetch_work(str remote, str store, str tree, struct fzta_fetched *out,
                                   struct fzta_cause *err) {
    *out = (struct fzta_fetched){FZTA_BUF, 0, FZTA_BUF};
    struct buf dot_git = FZTA_BUF;
    platform_path_join(&dot_git, store, STR(".git"));
    bool cloned = platform_file_exists(buf_str(&dot_git));
    buf_drop(&dot_git);
    if (!cloned) {
        str parent = platform_path_parent(store);
        if (parent.len == 0) parent = STR(".");
        struct error why;
        if (platform_dir_create_all(parent, &why) != status_ok) {
            fzta_detail(err, error_text(&why));
            return status_failed;
        }
        const str clone[] = {STR("clone"), STR("-q"), STR("--depth"), STR("1"), STR("--no-checkout"), remote, store};
        if (work_git(parent, clone, 7, nullptr, err) != status_ok) return status_failed;
    }
    const str fetch[] = {STR("fetch"), STR("-q"), STR("--depth"), STR("1"), STR("origin"), STR("main")};
    if (work_git(store, fetch, 6, nullptr, err) != status_ok) return status_failed;
    struct buf spec = FZTA_BUF;
    buf_format(&spec, "FETCH_HEAD:%.*s", (int)tree.len, tree.ptr);
    const str show[] = {STR("show"), buf_str(&spec)};
    struct buf raw = FZTA_BUF;
    enum status st = work_git(store, show, 2, &raw, err);
    buf_drop(&spec);
    if (st != status_ok) {
        buf_drop(&raw);
        return st;
    }
    yyjson_read_err e = {0};
    yyjson_doc *doc = fzta_json_read(buf_str(&raw), &e);
    buf_drop(&raw);
    if (doc == nullptr) {
        fzta_detailf(err, "%.*s isn't a tree: %s at byte %zu", (int)tree.len, tree.ptr,
                     e.msg != nullptr ? e.msg : "unreadable JSON", e.pos);
        return status_failed;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (yyjson_is_obj(root)) {
        yyjson_val *version = yyjson_obj_get(root, "version");
        yyjson_val *updated = yyjson_obj_get(root, "updatedAt");
        yyjson_val *items = yyjson_obj_get(root, "tree");
        if (yyjson_is_sint(version) || (yyjson_is_uint(version) && yyjson_get_uint(version) <= (uint64_t)INT64_MAX)) {
            out->version = yyjson_get_sint(version);
        }
        if (yyjson_is_str(updated)) buf_put(&out->updated_at, (str){yyjson_get_str(updated), yyjson_get_len(updated)});
        if (yyjson_is_arr(items) && yyjson_arr_size(items) > 0) fzta_json_write(items, &out->tree);
    }
    yyjson_doc_free(doc);
    return status_ok;
}

// A save whose base isn't the version GitHub has.
#define STALE_MENU "conflict — sync first"

// "2006-01-02T15:04:05.000Z" for now, in UTC.
static void now_millis(struct buf *out) {
    int64_t ms = platform_unix_ms();
    int64_t secs = ms >= 0 ? ms / 1000 : -((-ms + 999) / 1000);
    struct buf t = FZTA_BUF;
    fzta_rfc3339(secs, 0, &t);
    if (t.len > 0) t.len--; // the Z
    buf_format(out, "%.*s.%03dZ", (int)t.len, t.ptr, (int)(ms - secs * 1000));
    buf_drop(&t);
}

STATUS enum status fzta_save_work(str remote, str store, str tree, str menu, int64_t base_version, int64_t *version,
                                  struct fzta_cause *err) {
    struct fzta_fetched current;
    if (fzta_fetch_work(remote, store, tree, &current, err) != status_ok) return status_failed;
    int64_t had = current.version;
    fzta_fetched_drop(&current);
    if (had != base_version) {
        fzta_detail(err, STR(STALE_MENU));
        return status_failed;
    }
    int64_t next = had + 1;
    struct buf at = FZTA_BUF;
    struct buf text = FZTA_BUF;
    now_millis(&at);
    fzta_work_file(next, buf_str(&at), menu, &text);
    str name = platform_path_file_name(tree);
    if (str_ends_with(name, STR(".json"))) name.len -= 5;
    str who = name;
    if (str_ends_with(who, STR("-menu"))) who.len -= 5;
    struct buf user = FZTA_BUF;
    struct buf email = FZTA_BUF;
    struct buf message = FZTA_BUF;
    struct buf path = FZTA_BUF;
    buf_format(&user, "user.name=%.*s work machine", (int)who.len, who.ptr);
    buf_format(&email, "user.email=%.*s@machine.romaine.life", (int)who.len, who.ptr);
    buf_format(&message, "Update %.*s to v%lld", (int)name.len, name.ptr, (long long)next);
    platform_path_join(&path, store, tree);
    const str checkout[] = {STR("checkout"), STR("-q"), STR("-f"), STR("-B"), STR("menu-save"), STR("FETCH_HEAD")};
    enum status st = work_git(store, checkout, 6, nullptr, err);
    if (st == status_ok) {
        struct error why;
        st = platform_file_write(buf_str(&path), buf_str(&text), &why);
        if (st != status_ok) fzta_detail(err, error_text(&why));
    }
    if (st == status_ok) {
        const str commit[] = {STR("-c"), buf_str(&user), STR("-c"), buf_str(&email), STR("commit"), STR("-q"),
                              STR("-m"), buf_str(&message), STR("--"), tree};
        st = work_git(store, commit, 10, nullptr, err);
    }
    if (st == status_ok) {
        const str push[] = {STR("push"), STR("-q"), STR("origin"), STR("menu-save:main")};
        struct fzta_cause ignored = {0};
        if (work_git(store, push, 4, nullptr, &ignored) != status_ok) {
            // Main moved since the fetch: another save got there first.
            fzta_detail(err, STR(STALE_MENU));
            st = status_failed;
        }
        fzta_cause_drop(&ignored);
    }
    if (st == status_ok) *version = next;
    buf_drop(&path);
    buf_drop(&message);
    buf_drop(&email);
    buf_drop(&user);
    buf_drop(&text);
    buf_drop(&at);
    return st;
}
