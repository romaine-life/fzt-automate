// The menu cache brought up to ix's records of the menu (trees.c; the Rust's handoff.rs sync_menu and
// sync_on_open). The sync writes into a folder of its own beside the cache, and each file then
// replaces the cache's in one rename, so no reader ever sees half a file.
#include <stdatomic.h>

#include <platform.h>

#include "fzta.h"

// A new folder .sync-<pid>-<i> in config_dir, its path in out.
STATUS static enum status make_stage(str config_dir, struct buf *out, struct error *why) {
    uint32_t pid = platform_process_id();
    for (uint32_t i = 0; i < 10000; i++) {
        struct buf leaf = FZTA_BUF;
        buf_format(&leaf, ".sync-%u-%u", pid, i);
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

static atomic_bool syncing;

static void sync_thread(void *arg) {
    struct buf *dir = arg;
    struct fzta_cause c = {0};
    size_t count = 0;
    int64_t version = 0;
    if (fzta_sync_menu(buf_str(dir), &count, &version, &c) != status_ok) {
        struct buf whole = FZTA_BUF;
        struct buf full = FZTA_BUF;
        fzta_cause_text(&c, &whole);
        fzta_masked(buf_str(&whole), (size_t)64 * 1024, &full);
        fzta_log_warn(buf_str(dir), STR("menu sync on open failed"), STR("error"), buf_str(&full));
        buf_drop(&full);
        buf_drop(&whole);
    }
    fzta_cause_drop(&c);
    buf_drop(dir);
    ALLOC_DROP(alloc_heap(), dir, 1);
    atomic_store(&syncing, false);
}

void fzta_sync_on_open(str config_dir) {
    bool idle = false;
    if (!atomic_compare_exchange_strong(&syncing, &idle, true)) return;
    struct buf *dir = ALLOC(alloc_heap(), struct buf, 1);
    *dir = FZTA_BUF;
    buf_put(dir, config_dir);
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(sync_thread, dir, 0, "fzta-sync", &t, &why) != status_ok) {
        buf_drop(dir);
        ALLOC_DROP(alloc_heap(), dir, 1);
        atomic_store(&syncing, false);
        return;
    }
    platform_thread_detach(t);
}
