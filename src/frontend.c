// The menu's cache brought up to ix's records of it, and the palette's sync and unload handed to fzt's loop (Go:
// fzt-frontend's sync.go; the Rust's frontend/): the menu as trees.c reads it from fzt-automate's records, which a
// birth's wad brings (kb absorbed-systems-during-genesis: ix never asks fzt-frontend), written as the local cache
// (menu-cache.yaml and .menu-version), and the check that the cache is behind them. And the JSON reader and writer
// fzt-automate's files share.
#include <platform.h>
#include <yyjson.h>

#include "fzta.h"

// --- JSON --------------------------------------------------------------------------------------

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

yyjson_alc fzta_json_alc(void) {
    return (yyjson_alc){.malloc = json_malloc, .realloc = json_realloc, .free = json_free, .ctx = alloc_heap()};
}

yyjson_doc *fzta_json_read(str text, yyjson_read_err *why) { return fzta_json_read_flags(text, 0, why); }

yyjson_doc *fzta_json_read_flags(str text, yyjson_read_flag flags, yyjson_read_err *why) {
    yyjson_alc alc = fzta_json_alc();
    yyjson_read_err ignored;
    return yyjson_read_opts((char *)text.ptr, text.len, flags, &alc, why != nullptr ? why : &ignored);
}

void fzta_json_write(yyjson_val *v, struct buf *out) { fzta_json_write_flags(v, 0, out); }

void fzta_json_write_flags(yyjson_val *v, yyjson_write_flag flags, struct buf *out) {
    yyjson_alc alc = fzta_json_alc();
    size_t len = 0;
    char *text = yyjson_val_write_opts(v, flags, &alc, &len, nullptr);
    if (text == nullptr) fault("a JSON value yyjson can't write");
    buf_put(out, (str){text, len});
    alc.free(alc.ctx, text);
}

// --- The cache ---------------------------------------------------------------------------------

STATUS static enum status write_cache_files(str config_dir, str yaml, int64_t version, struct error *why) {
    struct buf path = FZTA_BUF;
    platform_path_join(&path, config_dir, STR(FZTA_MENU_CACHE_FILE));
    enum status st = platform_file_write(buf_str(&path), yaml, why);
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
    return st;
}

STATUS enum status fzta_records_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err) {
    struct buf yaml = FZTA_BUF;
    enum status st = fzta_trees_menu_yaml(&yaml, count, version, err);
    if (st != status_ok) {
        fzta_menu_fail(err, STR("the menu didn't sync"));
    } else {
        struct error why;
        st = write_cache_files(config_dir, buf_str(&yaml), *version, &why);
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
            fzta_menu_fail(err, STR("the menu couldn't be saved on this PC"));
            fzta_menu_fail(err, STR("the menu didn't sync"));
        }
    }
    buf_drop(&yaml);
    return st;
}

STATUS enum status fzta_check_menu_stale(str config_dir, bool *stale, struct fzta_cause *err) {
    *stale = false;
    struct buf yaml = FZTA_BUF;
    size_t count = 0;
    int64_t version = 0;
    enum status st = fzta_trees_menu_yaml(&yaml, &count, &version, err);
    if (st != status_ok) {
        fzta_menu_fail(err, STR("couldn't check for a newer menu"));
    } else {
        // Behind when ix's records make another menu than the cache holds: a tree's save, a ref's tree's, or no cache.
        struct buf path = FZTA_BUF;
        struct buf cached = FZTA_BUF;
        struct error why;
        platform_path_join(&path, config_dir, STR(FZTA_MENU_CACHE_FILE));
        *stale = platform_file_read(buf_str(&path), &cached, &why) != status_ok || !str_eq(buf_str(&cached), buf_str(&yaml));
        buf_drop(&cached);
        buf_drop(&path);
    }
    buf_drop(&yaml);
    return st;
}

// --- fzt's frontend hooks ----------------------------------------------------------------------

// The palette's sync and unload. The menu has no edit or save commands: menu-save changes ix's copy of it, and a
// birth replaces that with fzt-frontend's. Nor a sign-in to check (validate): the menu asks no service.
static bool command_action(void *self, struct fzt_state *s, str action, const struct fzt_item *item,
                           struct buf *answer) {
    (void)self;
    (void)item;
    str dir = buf_str(&s->config_dir);
    if (str_eq(action, STR("delete"))) {
        buf_put(answer, STR("delete")); // the menu starts menu-delete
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
            fzta_sync_said(&c, buf_str(&d), &title);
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
    return false;
}

STATUS static enum status check_stale(void *self, str config_dir, bool *stale, struct error *err) {
    (void)self;
    struct fzta_cause c = {0};
    enum status st = fzta_check_menu_stale(config_dir, stale, &c);
    if (st != status_ok) {
        // fzt says how old the copy is before it: what is missing alone.
        str why = c.no_menu ? STR("ix has no menu of its own yet") : fzta_cause_root(&c);
        error_set(err, "%.*s", (int)why.len, why.ptr);
    }
    fzta_cause_drop(&c);
    return st;
}

const struct fzt_frontend fzta_menu_frontend = {
    .self = nullptr,
    .command_action = command_action,
    .check_menu_stale = check_stale,
};

const struct fzt_frontend fzta_main_menu_frontend = {.command_action = command_action};
