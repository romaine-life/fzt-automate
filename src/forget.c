// menu-delete: one entry of the menu deleted for good, from every PC, the backups and Azure (gen/fzta_records/calls.proto's
// Forget). It lists every entry of every tree, says what goes and what stays with the one picked, and asks.
#include <platform.h>

#include "fzta.h"

// What goes and what stays, and yes and no; no first.
static void delete_items(const struct fzta_tree_entry *e, struct fzt_items *items) {
    struct buf what = FZTA_BUF;
    fzta_one_line(buf_str(&e->name), 100, &what);
    if (e->inside > 0) buf_format(&what, ", with the %zu in it", e->inside);
    fzta_ask_head(items, buf_str(&what));
    buf_drop(&what);
    fzta_ask_row(items, STR("No, keep it"), STR(""));
    fzta_ask_row(items, STR("Yes, delete it for good"), STR(FZTA_FORGET_YES));
    static const char *const says[] = {
        "Goes: from ix's menu now, and its backups within hours. Azure keeps a sealed copy 14 more days.",
        "Goes: the menu's older versions too, so nothing brings the menu back as it was before this.",
        "Goes: from this PC's copy of the menu now, and from the other PC's when the menu next opens there.",
        "Stays: fzt-frontend's own copy, outside ix, until it is edited there; a new birth of ix would bring it again.",
        "Stays: where it was run before, such as the history, this PC's failure log and the last output.",
    };
    for (size_t i = 0; i < sizeof says / sizeof says[0]; i++) fzta_ask_row(items, str_from(says[i]), STR(""));
}

// This PC's copy of the menu made again without it.
STATUS static enum status delete_from_cache(struct fzta_cause *err) {
    struct buf dir = FZTA_BUF;
    fzta_config_dir(&dir);
    size_t count = 0;
    int64_t version = 0;
    enum status st = fzta_sync_menu(buf_str(&dir), &count, &version, err);
    if (st != status_ok) fzta_fail(err, STR("it is deleted, but this PC's menu still shows it until it syncs"));
    buf_drop(&dir);
    return st;
}

// The entries asked for: the ask's own, as it may be left.
struct entries_ask {
    struct fzta_tree_entries all;
    enum status st;
    struct error why;
};

static void entries_ask_run(void *self) {
    struct entries_ask *e = self;
    e->st = fzta_trees_entries(&e->all, &e->why);
}

static void entries_ask_drop(void *self) {
    struct entries_ask *e = self;
    fzta_tree_entries_drop(&e->all);
    ALLOC_DROP(alloc_heap(), e, 1);
}

// The delete asked for: the ask's own, as it may be left.
struct delete_ask {
    struct fzta_tree_entries all;
    size_t picked;
    enum status st;
    struct fzta_cause err;
};

static void delete_ask_run(void *self) {
    struct delete_ask *d = self;
    struct error why;
    d->st = fzta_trees_forget(&d->all.items[d->picked], &why);
    if (d->st != status_ok) {
        fzta_detail(&d->err, error_text(&why));
        fzta_fail(&d->err, STR("it wasn't deleted"));
    } else {
        d->st = delete_from_cache(&d->err);
    }
}

static void delete_ask_free(struct delete_ask *d) {
    fzta_tree_entries_drop(&d->all);
    fzta_cause_drop(&d->err);
    ALLOC_DROP(alloc_heap(), d, 1);
}

static void delete_ask_drop(void *self) {
    struct delete_ask *d = self;
    if (d->st != status_ok) fzta_delete_left(FZTA_MENU_DELETE, &d->err);
    delete_ask_free(d);
}

// Deletes the entry picked of all (taken).
STATUS static enum status delete_picked(struct fzta_tree_entries *all, size_t picked, struct buf *said,
                                        struct fzta_cause *err) {
    struct delete_ask *d = ALLOC(alloc_heap(), struct delete_ask, 1);
    *d = (struct delete_ask){.all = *all, .picked = picked, .st = status_failed};
    *all = (struct fzta_tree_entries){0};
    if (!fzta_waited(STR(FZTA_DELETE_WAIT), d, delete_ask_run, delete_ask_drop)) {
        buf_put(said, STR(FZTA_DELETE_LEFT));
        return status_ok;
    }
    *err = d->err;
    d->err = (struct fzta_cause){0};
    enum status st = d->st;
    delete_ask_free(d);
    if (st == status_ok) buf_put(said, STR("deleted for good"));
    return st;
}

STATUS enum status fzta_menu_delete(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)args;
    if (!fzta_nelson_here(err)) return status_failed;
    struct fzta_tree_entries all = {0};
    struct entries_ask *asked = ALLOC(alloc_heap(), struct entries_ask, 1);
    *asked = (struct entries_ask){.st = status_failed};
    if (!fzta_waited(STR("reading the menu's entries"), asked, entries_ask_run, entries_ask_drop)) {
        buf_put(said, STR(FZTA_WAIT_LEFT ", and nothing was deleted"));
        return status_ok;
    }
    all = asked->all;
    asked->all = (struct fzta_tree_entries){0};
    struct error why = asked->why;
    enum status st = asked->st;
    entries_ask_drop(asked);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("the menu couldn't be read"));
    }
    struct buf target = FZTA_BUF;
    bool picked = false;
    if (st == status_ok) {
        struct fzt_items items = {0};
        fzta_ask_head(&items, STR("Entry"));
        fzt_strings_push(&items.items[0].fields, STR("What it opens or runs"));
        for (size_t i = 0; i < all.len; i++) {
            struct buf at = FZTA_BUF;
            struct buf about = FZTA_BUF;
            buf_format(&at, "%zu", i);
            fzta_one_line(buf_str(&all.items[i].about), 100, &about);
            fzta_ask_row(&items, buf_str(&all.items[i].name), buf_str(&at));
            fzt_strings_push(&items.items[items.len - 1].fields, buf_str(&about));
            buf_drop(&about);
            buf_drop(&at);
        }
        st = fzta_pick_row(&items, STR("Delete a menu entry for good"), &target, &picked, err);
    }
    int64_t i = -1;
    if (st == status_ok && picked && fzta_atoi(buf_str(&target), &i) && i >= 0 && (size_t)i < all.len) {
        struct fzt_items ask = {0};
        delete_items(&all.items[i], &ask);
        buf_clear(&target);
        st = fzta_pick_row(&ask, STR("Delete this for good?"), &target, &picked, err);
        if (st == status_ok && picked && str_eq(buf_str(&target), STR(FZTA_FORGET_YES))) {
            st = delete_picked(&all, (size_t)i, said, err);
        }
    }
    buf_drop(&target);
    fzta_tree_entries_drop(&all);
    return st;
}
