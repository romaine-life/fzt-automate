// Where a tool's program and settings are (Go: tools.go).
//
// A tool:<name> that names no role of this build fails clearly: the Rust asked at-update
// (`at-update list`) for an installed tool's program, and capturing a world program's output isn't
// a way the C world takes. It waits on at-update's port, which makes its installed records
// something the world can read (ORD-166).
#include <platform.h>

#include "fzta.h"

#define CONFIG_NAS "\\\\NelsonNAS"

STATUS enum status fzta_tool_path(str name, str file, struct buf *out, struct fzta_cause *err) {
    (void)file;
    (void)out;
    fzta_failf(err, "tool:%.*s: finding an installed tool isn't ported to C; it waits on at-update's port (ORD-166)",
               (int)name.len, name.ptr);
    return status_failed;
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

// A regular file at base with one of exts after it, in out.
static bool found(str base, const str *exts, size_t count, struct buf *out) {
    for (size_t i = 0; i < count; i++) {
        struct buf c = FZTA_BUF;
        buf_put(&c, base);
        buf_put(&c, exts[i]);
        if (platform_is_file(buf_str(&c))) {
            buf_put(out, buf_str(&c));
            buf_drop(&c);
            return true;
        }
        buf_drop(&c);
    }
    return false;
}

static bool has_folder(str name) {
    for (size_t i = 0; i < name.len; i++) {
        if (name.ptr[i] == '/' || name.ptr[i] == '\\') return true;
    }
    return false;
}

bool fzta_which(str name, struct buf *out) {
#ifdef _WIN32
    // PATHEXT isn't one of the variables the world reads (ORD-412): Windows' default stands.
    str exts[5] = {STR(""), STR(".com"), STR(".exe"), STR(".bat"), STR(".cmd")};
    size_t first = 1;
    // The name's extension, as Path::extension reads it, already one of them: the name as it is
    // comes first.
    size_t dot = name.len;
    for (size_t i = name.len; i > 0 && name.ptr[i - 1] != '/' && name.ptr[i - 1] != '\\'; i--) {
        if (name.ptr[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    if (dot < name.len && dot > 0 && name.ptr[dot - 1] != '/' && name.ptr[dot - 1] != '\\') {
        str ext = str_slice(name, dot, name.len - dot);
        for (size_t i = 1; i < 5; i++) {
            bool same = ext.len == exts[i].len;
            for (size_t k = 0; same && k < ext.len; k++) {
                char ch = ext.ptr[k];
                if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                same = ch == exts[i].ptr[k];
            }
            if (same) first = 0;
        }
    }
    const str *e = &exts[first];
    size_t count = 5 - first;
    char sep = ';';
#else
    str exts[1] = {STR("")};
    const str *e = exts;
    size_t count = 1;
    char sep = ':';
#endif
    if (has_folder(name)) return found(name, e, count, out);
    struct buf path = FZTA_BUF;
    if (!platform_env(platform_env_path, &path)) {
        buf_drop(&path);
        return false;
    }
    str rest = buf_str(&path);
    bool hit = false;
    while (!hit) {
        size_t at = 0;
        while (at < rest.len && rest.ptr[at] != sep) at++;
        str dir = str_slice(rest, 0, at);
#ifdef _WIN32
        // split_paths takes a folder's quotes off.
        if (dir.len >= 2 && dir.ptr[0] == '"' && dir.ptr[dir.len - 1] == '"') dir = str_slice(dir, 1, dir.len - 2);
#endif
        struct buf c = FZTA_BUF;
        platform_path_join(&c, dir, name);
        hit = found(buf_str(&c), e, count, out);
        buf_drop(&c);
        if (at == rest.len) break;
        rest = str_slice(rest, at + 1, rest.len - at - 1);
    }
    buf_drop(&path);
    return hit;
}
