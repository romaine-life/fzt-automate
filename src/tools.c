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
