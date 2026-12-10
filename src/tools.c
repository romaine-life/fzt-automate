// Where a tool's program and settings are (Go: tools.go). On Windows every tool is an installed
// app: at-update (`at-update list`) names its program, in its current folder under Program Files.
// Elsewhere the NAS names the release.
#include <decl.h>
#include <platform.h>

#include "fzta.h"

#define TOOLS_NAS "\\\\NelsonNAS\\tools"
#define CONFIG_NAS "\\\\NelsonNAS"

void fzta_installed_drop(struct fzta_installed *list) {
    for (size_t i = 0; i < list->len; i++) {
        buf_drop(&list->items[i].tool);
        buf_drop(&list->items[i].repo);
        buf_drop(&list->items[i].entry);
    }
    if (list->cap > 0) ALLOC_DROP(alloc_heap(), list->items, list->cap);
    *list = (struct fzta_installed){0};
}

static struct fzta_installed_tool *installed_push(struct fzta_installed *list) {
    if (list->len == list->cap) {
        size_t cap = list->cap == 0 ? 8 : list->cap * 2;
        list->items = list->cap == 0 ? ALLOC(alloc_heap(), struct fzta_installed_tool, cap)
                                     : ALLOC_RESIZE(alloc_heap(), list->items, list->cap, cap);
        list->cap = cap;
    }
    struct fzta_installed_tool *t = &list->items[list->len++];
    *t = (struct fzta_installed_tool){FZTA_BUF, FZTA_BUF, FZTA_BUF};
    return t;
}

static void table_text(const struct decl_toml_value *app, str key, struct buf *out) {
    const struct decl_toml_value *v = decl_toml_get(app, key);
    if (v != nullptr && v->kind == decl_toml_string) buf_put(out, buf_str(&v->text));
}

STATUS enum status fzta_parse_list(str text, struct fzta_installed *out, struct fzta_cause *err) {
    struct decl_toml_value table = {0};
    struct error why;
    if (decl_toml_parse(text, &table, alloc_heap(), &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("at-update list's answer is unreadable"));
        return status_failed;
    }
    for (size_t i = 0; i < table.keys.len; i++) {
        struct fzta_installed_tool *t = installed_push(out);
        buf_put(&t->tool, buf_str(&table.keys.items[i]));
        table_text(&table.items.items[i], STR("repo"), &t->repo);
        table_text(&table.items.items[i], STR("entry"), &t->entry);
    }
    decl_toml_value_drop(&table);
    return status_ok;
}

void fzta_installed_folder(str name, struct buf *out) {
    struct buf pf = FZTA_BUF;
    (void)platform_env(platform_env_program_files, &pf);
    struct buf a = FZTA_BUF;
    struct buf b = FZTA_BUF;
    platform_path_join(&a, buf_str(&pf), STR("at-home"));
    platform_path_join(&b, buf_str(&a), name);
    platform_path_join(out, buf_str(&b), STR("current"));
    buf_drop(&b);
    buf_drop(&a);
    buf_drop(&pf);
}

// Takes what q brings until the program's output has ended and it has exited.
static void outsider_wait(struct platform_queue *q, uint32_t pid, struct buf *out, struct platform_exit_status *exit) {
    bool ended = false;
    bool exited = false;
    while (!(ended && exited)) {
        struct platform_input in;
        if (!platform_queue_recv(q, &in)) break;
        if (in.kind == platform_input_job_output) {
            const struct platform_bytes *b = platform_input_bytes(&in);
            if (b->len > 0) buf_put(out, (str){(const char *)b->ptr, b->len});
            ended = ended || b->end;
        } else if (in.kind == platform_input_exited && platform_input_exited_pid(&in) == pid) {
            *exit = platform_input_exit_status(&in);
            exited = true;
        }
        platform_input_free(&in);
    }
}

// `at-update list`: at-update, an outsider, through the outsider door (c-checker's listed site;
// kb c-world-outside-doors). Its output is out; *failed when it didn't exit 0, with why.
STATUS static enum status fzta_at_update_list(str exe, struct buf *out, bool *failed, struct error *why) {
    *failed = false;
    struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_started started = {0};
    const str args[] = {STR("list")};
    if (platform_process_start(1,
                               &(struct platform_spawn){
                                   .run = platform_run_outsider,
                                   .outsider = exe,
                                   .args = args,
                                   .arg_count = 1,
                                   .hidden = true,
                               },
                               q, &started, why) != status_ok) {
        platform_queue_unref(q);
        return status_failed;
    }
    if (started.input != nullptr) platform_child_input_close(started.input);
    struct platform_exit_status exit = {platform_exit_code, 0};
    outsider_wait(q, started.pid, out, &exit);
    if (started.input != nullptr) platform_child_input_free(started.input);
    platform_queue_unref(q);
    if (exit.kind == platform_exit_signal) {
        *failed = true;
        error_set(why, "signal: %d", (int)exit.code);
    } else if (exit.code != 0) {
        *failed = true;
        error_set(why, "exit code: %d", (int)exit.code);
    }
    return status_ok;
}

STATUS enum status fzta_read_installed(struct fzta_installed *out, struct fzta_cause *err) {
    struct buf folder = FZTA_BUF;
    struct buf exe = FZTA_BUF;
    fzta_installed_folder(STR("at-update"), &folder);
    platform_path_join(&exe, buf_str(&folder), STR("at-update.exe"));
    buf_drop(&folder);
    struct buf output = FZTA_BUF;
    bool failed = false;
    struct error why;
    enum status st = status_ok;
    if (fzta_at_update_list(buf_str(&exe), &output, &failed, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "can't ask at-update (%.*s) what is installed", (int)exe.len, exe.ptr);
        st = status_failed;
    } else if (failed) {
        str t = buf_str(&output);
        while (t.len > 0 && (t.ptr[t.len - 1] == '\n' || t.ptr[t.len - 1] == '\r' || t.ptr[t.len - 1] == ' ')) t.len--;
        fzta_failf(err, "at-update list failed (%.*s): %.*s", (int)error_text(&why).len, error_text(&why).ptr,
                   (int)t.len, t.ptr);
        st = status_failed;
    } else {
        st = fzta_parse_list(buf_str(&output), out, err);
    }
    buf_drop(&output);
    buf_drop(&exe);
    return st;
}

STATUS static enum status managed_tool_path(str name, str file, struct buf *out, struct fzta_cause *err) {
    struct fzta_installed installed = {0};
    if (fzta_read_installed(&installed, err) != status_ok) {
        fzta_installed_drop(&installed);
        return status_failed;
    }
    enum status st = status_failed;
    bool found = false;
    for (size_t i = 0; i < installed.len && !found; i++) {
        const struct fzta_installed_tool *t = &installed.items[i];
        if (!str_eq(buf_str(&t->tool), name)) continue;
        found = true;
        str f = file;
        if (f.len == 0) {
            if (t->entry.len == 0) {
                fzta_failf(err, "at-update's record doesn't name %.*s's program", (int)name.len, name.ptr);
                break;
            }
            f = buf_str(&t->entry);
        }
        struct buf folder = FZTA_BUF;
        struct buf p = FZTA_BUF;
        fzta_installed_folder(name, &folder);
        platform_path_join(&p, buf_str(&folder), f);
        if (platform_is_file(buf_str(&p))) {
            buf_put(out, buf_str(&p));
            st = status_ok;
        } else {
            fzta_failf(err, "installed tool %.*s is missing %.*s", (int)name.len, name.ptr, (int)p.len, p.ptr);
        }
        buf_drop(&p);
        buf_drop(&folder);
    }
    if (!found) {
        fzta_failf(err, "%.*s isn't an app at-update installs on this PC (not in at-update list)", (int)name.len,
                   name.ptr);
    }
    fzta_installed_drop(&installed);
    return st;
}

#ifndef _WIN32
static void tools_local(struct buf *out) {
    struct buf profile = FZTA_BUF;
    (void)platform_env(platform_env_userprofile, &profile);
    platform_path_join(out, buf_str(&profile), STR("tools"));
    buf_drop(&profile);
}

// A tool's current.json in root: its version and entry, when it names a version.
static bool read_tool_current(str root, str name, struct buf *version, struct buf *entry) {
    struct buf dir = FZTA_BUF;
    struct buf path = FZTA_BUF;
    struct buf data = FZTA_BUF;
    platform_path_join(&dir, root, name);
    platform_path_join(&path, buf_str(&dir), STR("current.json"));
    struct error why;
    bool ok = false;
    if (platform_file_read(buf_str(&path), &data, &why) == status_ok) {
        yyjson_doc *doc = fzta_json_read(buf_str(&data), nullptr);
        yyjson_val *o = doc != nullptr ? yyjson_doc_get_root(doc) : nullptr;
        if (o != nullptr && yyjson_is_obj(o)) {
            yyjson_val *v = yyjson_obj_get(o, "version");
            yyjson_val *e = yyjson_obj_get(o, "entry");
            bool types = (v == nullptr || yyjson_is_str(v) || yyjson_is_null(v)) &&
                         (e == nullptr || yyjson_is_str(e) || yyjson_is_null(e));
            if (types && yyjson_is_str(v) && yyjson_get_len(v) > 0) {
                buf_put(version, (str){yyjson_get_str(v), yyjson_get_len(v)});
                if (yyjson_is_str(e)) buf_put(entry, (str){yyjson_get_str(e), yyjson_get_len(e)});
                ok = true;
            }
        }
        yyjson_doc_free(doc);
    }
    buf_drop(&data);
    buf_drop(&path);
    buf_drop(&dir);
    return ok;
}
#endif

STATUS enum status fzta_tool_path(str name, str file, struct buf *out, struct fzta_cause *err) {
#ifdef _WIN32
    return managed_tool_path(name, file, out, err);
#else
    (void)managed_tool_path;
    struct buf local = FZTA_BUF;
    tools_local(&local);
    struct buf version = FZTA_BUF;
    struct buf entry = FZTA_BUF;
    bool have = read_tool_current(STR(TOOLS_NAS), name, &version, &entry);
    if (!have) {
        buf_clear(&version);
        buf_clear(&entry);
        have = read_tool_current(buf_str(&local), name, &version, &entry);
    }
    enum status st = status_failed;
    if (!have) {
        if (file.len == 0 && fzta_which(name, out)) {
            st = status_ok;
        } else {
            fzta_failf(err, "tool %.*s is not published in " TOOLS_NAS " or on the PATH", (int)name.len, name.ptr);
        }
    } else {
        str f = file.len == 0 ? buf_str(&entry) : file;
        const str roots[] = {buf_str(&local), STR(TOOLS_NAS)};
        for (size_t i = 0; i < 2 && st != status_ok; i++) {
            struct buf a = FZTA_BUF;
            struct buf b = FZTA_BUF;
            struct buf p = FZTA_BUF;
            platform_path_join(&a, roots[i], name);
            platform_path_join(&b, buf_str(&a), buf_str(&version));
            platform_path_join(&p, buf_str(&b), f);
            if (platform_file_exists(buf_str(&p))) {
                buf_put(out, buf_str(&p));
                st = status_ok;
            }
            buf_drop(&p);
            buf_drop(&b);
            buf_drop(&a);
        }
        if (st != status_ok) {
            fzta_failf(err, "%.*s %.*s has no %.*s in %.*s or " TOOLS_NAS, (int)name.len, name.ptr, (int)version.len,
                       version.ptr, (int)f.len, f.ptr, (int)local.len, local.ptr);
        }
    }
    buf_drop(&entry);
    buf_drop(&version);
    buf_drop(&local);
    return st;
#endif
}

STATUS enum status fzta_tool_config_dir(str name, struct buf *out, struct fzta_cause *err) {
    struct buf share = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    buf_format(&leaf, "%.*s-config", (int)name.len, name.ptr);
    platform_path_join(&share, STR(CONFIG_NAS), buf_str(&leaf));
    struct buf profile = FZTA_BUF;
    struct buf tools = FZTA_BUF;
    struct buf named = FZTA_BUF;
    struct buf local = FZTA_BUF;
    (void)platform_env(platform_env_userprofile, &profile);
    platform_path_join(&tools, buf_str(&profile), STR("tools"));
    platform_path_join(&named, buf_str(&tools), name);
    platform_path_join(&local, buf_str(&named), STR("config"));
    enum status st = status_failed;
    if (platform_is_dir(buf_str(&share))) {
        buf_put(out, buf_str(&share));
        st = status_ok;
    } else if (platform_is_dir(buf_str(&local))) {
        buf_put(out, buf_str(&local));
        st = status_ok;
    } else {
        fzta_failf(err, "tool %.*s has no config folder %.*s", (int)name.len, name.ptr, (int)share.len, share.ptr);
    }
    buf_drop(&local);
    buf_drop(&named);
    buf_drop(&tools);
    buf_drop(&profile);
    buf_drop(&leaf);
    buf_drop(&share);
    return st;
}

static void lower(struct buf *b) {
    for (size_t i = 0; i < b->len; i++) {
        if (b->ptr[i] >= 'A' && b->ptr[i] <= 'Z') b->ptr[i] = (char)(b->ptr[i] - 'A' + 'a');
    }
}

// base with each extension tried in turn: the first that is a file, in out.
static bool found_file(str base, const struct fzt_strings *exts, struct buf *out) {
    for (size_t i = 0; i < exts->len; i++) {
        struct buf c = FZTA_BUF;
        buf_put(&c, base);
        buf_put(&c, buf_str(&exts->items[i]));
        bool hit = platform_is_file(buf_str(&c));
        if (hit) buf_put(out, buf_str(&c));
        buf_drop(&c);
        if (hit) return true;
    }
    return false;
}

bool fzta_which(str name, struct buf *out) {
    struct fzt_strings exts = {0};
#ifdef _WIN32
    // PATHEXT isn't on the world's list of variables: Windows' default.
    static const str pathext[] = {STR(".com"), STR(".exe"), STR(".bat"), STR(".cmd")};
    str file = platform_path_file_name(name);
    size_t dot = file.len;
    for (size_t i = file.len; i > 0; i--) {
        if (file.ptr[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    bool has_ext = false;
    if (dot > 0 && dot < file.len) {
        struct buf e = FZTA_BUF;
        buf_put(&e, str_slice(file, dot, file.len - dot));
        lower(&e);
        for (size_t i = 0; i < 4; i++) has_ext = has_ext || str_eq(buf_str(&e), pathext[i]);
        buf_drop(&e);
    }
    if (has_ext) fzt_strings_push(&exts, STR(""));
    for (size_t i = 0; i < 4; i++) fzt_strings_push(&exts, pathext[i]);
#else
    (void)lower;
    fzt_strings_push(&exts, STR(""));
#endif
    bool hit = false;
    if (str_find(name, STR("/")) < name.len || str_find(name, STR("\\")) < name.len) {
        hit = found_file(name, &exts, out);
    } else {
        struct buf path = FZTA_BUF;
        if (platform_env(platform_env_path, &path)) {
#ifdef _WIN32
            const char sep = ';';
#else
            const char sep = ':';
#endif
            str rest = buf_str(&path);
            while (!hit) {
                size_t i = 0;
                while (i < rest.len && rest.ptr[i] != sep) i++;
                str dir = str_slice(rest, 0, i);
                // Windows' split_paths drops the quotes around an entry.
                if (dir.len >= 2 && dir.ptr[0] == '"' && dir.ptr[dir.len - 1] == '"') dir = str_slice(dir, 1, dir.len - 2);
                struct buf base = FZTA_BUF;
                platform_path_join(&base, dir, name);
                hit = found_file(buf_str(&base), &exts, out);
                buf_drop(&base);
                if (i >= rest.len) break;
                rest = str_slice(rest, i + 1, rest.len - i - 1);
            }
        }
        buf_drop(&path);
    }
    fzt_strings_drop(&exts);
    return hit;
}
