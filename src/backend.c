// The menu's trees in a database of a test's own (fzta_trees_house.h): the calls of gen/fzta_records/calls.proto answered as
// fzt-frontend answers them (ix/outside's src/menu_line.c), for the tests of whoever reads or puts them. ix itself has the
// trees no more: until 2026-12-29 this was its database of them.
#include "fzta_trees.h"
#include "fzta_trees_house.h"

#include <stdio.h>
#include <string.h>

#include "fzta_records/records.h"
#include "fzta_records/records.inc"

// ---- Trees

struct be_trees {
    struct allocator *a;
    struct fzta_rec_trees_answer *out;
    size_t cap;
};

static bool be_tree_one(void *ctx, str key, uint64_t version, const struct fzta_rec_tree *record) {
    (void)key, (void)version;
    struct be_trees *t = ctx;
    if (t->out->trees.len == t->cap) {
        size_t cap = t->cap * 2 + 8;
        struct fzta_rec_tree *more = ALLOC(t->a, struct fzta_rec_tree, cap); // the call's arena: freed whole
        for (size_t i = 0; i < t->out->trees.len; i++) {
            more[i] = t->out->trees.items[i];
        }
        t->out->trees.items = more;
        t->cap = cap;
    }
    const struct fzta_rec_tree *copy = lang_copy(t->a, &fzta_rec_tree_desc, record);
    t->out->trees.items[t->out->trees.len++] = *copy;
    return true;
}

enum status fzta_rec_trees_on(struct house_node *node, struct allocator *a, const struct fzta_rec_trees_ask *in,
                              struct fzta_rec_trees_answer *out, struct error *err) {
    (void)in;
    struct be_trees t = {.a = a, .out = out};
    return fzta_rec_tree_list_on(node, a, STR(""), be_tree_one, &t, err);
}

// ---- Save

// The tree of id there now, into *now (from a), and its version on the log: 0 for none.
STATUS static enum status be_tree_now(struct house_node *node, struct allocator *a, str id, struct fzta_rec_tree *now,
                                      uint64_t *at, struct error *err) {
    *now = (struct fzta_rec_tree){};
    *at = 0;
    return fzta_rec_tree_get_on(node, a, id, now, at, err);
}

enum status fzta_rec_save_on(struct house_node *node, struct lang_writing *w, struct allocator *a,
                             const struct fzta_rec_save_ask *in, struct fzta_rec_saved *out, struct error *err) {
    if (in->tree == nullptr || in->tree->id.len == 0) {
        error_set(err, "a tree without an id can't be saved");
        return status_failed;
    }
    struct fzta_rec_tree now;
    uint64_t at = 0;
    if (be_tree_now(node, a, in->tree->id, &now, &at, err) != status_ok) {
        return status_failed;
    }
    if ((at != 0 ? now.version : 0) != in->base_version) {
        out->moved = true;
        return status_ok;
    }
    return fzta_rec_tree_put_in(w, in->tree, &at, err);
}

// ---- Forget

enum status fzta_rec_forget_on(struct house_node *node, struct lang_writing *w, struct allocator *a,
                               const struct fzta_rec_forget_ask *in, struct fzta_rec_forgot *out, struct error *err) {
    struct fzta_rec_tree now;
    uint64_t at = 0;
    if (be_tree_now(node, a, in->id, &now, &at, err) != status_ok) {
        return status_failed;
    }
    if (at == 0 || now.version != in->base_version) {
        out->moved = true;
        return status_ok;
    }
    struct fzta_rec_entry_list *list = &now.entries;
    for (size_t i = 0; i < in->at.len; i++) {
        const size_t place = in->at.items[i];
        const bool last = i + 1 == in->at.len;
        if (place >= list->len || (!last && list->items[place].children == nullptr)) {
            error_set(err, "the tree has no such entry");
            return status_failed;
        }
        if (!last) {
            list = &list->items[place].children->entries;
            continue;
        }
        for (size_t k = place + 1; k < list->len; k++) {
            list->items[k - 1] = list->items[k]; // the call's arena has what they point to
        }
        list->len--;
        now.version++;
        now.updated_at = in->updated_at;
        return fzta_rec_tree_put_in(w, &now, &at, err);
    }
    error_set(err, "which entry goes wasn't said");
    return status_failed;
}

// ---- a test's own

void fzta_trees_at(struct house_host *h) {
    struct error err;
    if (h != nullptr && fzta_rec_records_declare(h, &err) != status_ok) {
        fault("fzt-automate: a test's database has no tables: %s", err.text);
    }
    fzta_trees_line_set(h != nullptr ? lang_line_here(h) : (struct lang_line){});
}
