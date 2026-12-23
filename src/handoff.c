// The menu cache brought up to ix's records of the menu (trees.c). The sync writes into a folder of its own beside the cache, and each file then
// replaces the cache's in one rename, so no reader ever sees half a file.
#include <stdatomic.h>

#include <platform/core.h>
#include <platform/file.h>

#include "fzta.h"

// A new folder .sync-<pid>-<i> in config_dir, its path in out.
STATUS static enum status make_stage(str config_dir, struct buf *out, struct error *why) {
    // Two menus opened at once sync side by side, each in its own.
    static atomic_uint made;
    uint32_t pid = platform_process_id();
    for (uint32_t i = 0; i < 10000; i++) {
        struct buf leaf = FZTA_BUF;
        buf_format(&leaf, ".sync-%u-%u", pid, atomic_fetch_add(&made, 1));
        buf_clear(out);
        platform_path_join(out, config_dir, buf_str(&leaf));
        buf_drop(&leaf);
        if (platform_file_exists(buf_str(out))) continue;
        return platform_dir_create_all(buf_str(out), why);
    }
    error_set(why, "no free name for the sync folder");
    return status_failed;
}

STATUS enum status fzta_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err) {
    struct buf stage = FZTA_BUF;
    struct error why;
    if (make_stage(config_dir, &stage, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        buf_drop(&stage);
        return status_failed;
    }
    enum status st = fzta_records_sync_menu(buf_str(&stage), count, version, err);
    static const str names[] = {STR(FZTA_MENU_CACHE_FILE), STR(FZTA_MENU_VERSION_FILE)};
    for (size_t i = 0; i < 2 && st == status_ok; i++) {
        struct buf from = FZTA_BUF;
        struct buf to = FZTA_BUF;
        platform_path_join(&from, buf_str(&stage), names[i]);
        platform_path_join(&to, config_dir, names[i]);
        st = platform_file_rename(buf_str(&from), buf_str(&to), &why);
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
            fzta_fail(err, STR("the synced menu couldn't replace the old one"));
        }
        buf_drop(&to);
        buf_drop(&from);
    }
    struct error ignored;
    (void)platform_dir_remove_all(buf_str(&stage), &ignored);
    buf_drop(&stage);
    return st;
}

void fzta_sync_said(const struct fzta_cause *c, str config_dir, struct buf *out) {
    struct buf path = FZTA_BUF;
    struct error ignored;
    int64_t saved = 0;
    platform_path_join(&path, config_dir, STR(FZTA_MENU_CACHE_FILE));
    bool copy = platform_file_modified(buf_str(&path), &saved, &ignored) == status_ok;
    buf_drop(&path);
    if (copy) {
        buf_put(out, STR("a copy of the menu, from "));
        date_format(out, fzta_local_moment(saved), "Jan 2, 3:04 PM");
        buf_put(out, STR(": "));
    }
    if (c->no_menu) {
        buf_put(out, copy ? STR("ix has none of its own yet") : STR("ix has no menu yet: none was brought into it"));
    } else {
        buf_put(out, fzta_cause_root(c));
    }
}
