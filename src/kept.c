// The entries whose last run printed past the panel, a list for each config folder (the Rust's
// overruns.json in it), kept in fzt-automate's save (ix/save, declared in gen/fzta_save/). The save
// is opened for each read and write and closed at once, so menus open at the same time take it in
// turn; a menu that can't have it finds none marked, and its marks aren't kept.
#include "fzta.h"

#include <save.h>

#include "fzta_save/save.h"
#include "fzta_save/save.inc"

#define SAVE_APP "fzt-automate"

void fzta_overruns_read(str config_dir, struct fzt_strings *out) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzta_kept_save_declaration, &f, &held, &err) != status_ok) return;
    struct fzta_kept_save saved = {0};
    enum save_got got = save_got_none;
    if (save_read(&f, alloc_heap(), &fzta_kept_save_desc, &saved, &got, &err) == status_ok) {
        for (size_t i = 0; i < saved.overruns.len; i++) {
            const struct fzta_kept_overruns *o = &saved.overruns.items[i];
            if (!str_eq(o->config_dir, config_dir)) continue;
            for (size_t k = 0; k < o->paths.len; k++) {
                if (!fzt_strings_has(out, o->paths.items[k])) fzt_strings_push(out, o->paths.items[k]);
            }
        }
    }
    lang_clear(alloc_heap(), &fzta_kept_save_desc, &saved);
    save_close(&f);
}

void fzta_overruns_keep(str config_dir, const struct fzt_strings *paths) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzta_kept_save_declaration, &f, &held, &err) != status_ok) return;
    struct fzta_kept_save saved = {0};
    enum save_got got = save_got_none;
    // A save there but not whole is never written over.
    if (save_read(&f, alloc_heap(), &fzta_kept_save_desc, &saved, &got, &err) == status_ok) {
        size_t n = saved.overruns.len;
        struct fzta_kept_overruns *lists = ALLOC(alloc_heap(), struct fzta_kept_overruns, n + 1);
        size_t len = 0;
        for (size_t i = 0; i < n; i++) {
            if (!str_eq(saved.overruns.items[i].config_dir, config_dir)) lists[len++] = saved.overruns.items[i];
        }
        str *mine = paths->len > 0 ? ALLOC(alloc_heap(), str, paths->len) : nullptr;
        for (size_t i = 0; i < paths->len; i++) mine[i] = buf_str(&paths->items[i]);
        if (paths->len > 0) {
            lists[len++] = (struct fzta_kept_overruns){.config_dir = config_dir, .paths = {mine, paths->len}};
        }
        struct fzta_kept_save next = {.overruns = {lists, len}, .no_menu_said = saved.no_menu_said};
        (void)save_write(&f, &fzta_kept_save_desc, &next, &err);
        if (mine != nullptr) ALLOC_DROP(alloc_heap(), mine, paths->len);
        ALLOC_DROP(alloc_heap(), lists, n + 1);
    }
    lang_clear(alloc_heap(), &fzta_kept_save_desc, &saved);
    save_close(&f);
}

bool fzta_no_menu_said(void) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzta_kept_save_declaration, &f, &held, &err) != status_ok) return false;
    struct fzta_kept_save saved = {0};
    enum save_got got = save_got_none;
    bool said = save_read(&f, alloc_heap(), &fzta_kept_save_desc, &saved, &got, &err) == status_ok && saved.no_menu_said;
    lang_clear(alloc_heap(), &fzta_kept_save_desc, &saved);
    save_close(&f);
    return said;
}

void fzta_no_menu_say(bool said) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzta_kept_save_declaration, &f, &held, &err) != status_ok) return;
    struct fzta_kept_save saved = {0};
    enum save_got got = save_got_none;
    if (save_read(&f, alloc_heap(), &fzta_kept_save_desc, &saved, &got, &err) == status_ok) {
        struct fzta_kept_save next = {.overruns = saved.overruns, .no_menu_said = said};
        (void)save_write(&f, &fzta_kept_save_desc, &next, &err);
    }
    lang_clear(alloc_heap(), &fzta_kept_save_desc, &saved);
    save_close(&f);
}
