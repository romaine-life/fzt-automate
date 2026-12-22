// fzt-automate's database (fzta_database.h): the menu's trees, and the named calls that read and save them
// (gen/fzta_records/calls.proto), answered on the database's thread. Nothing here draws or reaches into the PC, and
// nothing here reaches fzt-frontend.
#include "fzta_database.h"
#include "fzta_trees.h"

#include <platform.h>
#include <stdio.h>
#include <string.h>

#include "fzta_records/records.h"
#include "fzta_records/records.inc"

enum status fzta_database_init(struct lang_backend *kept, struct error *err) {
    return lang_backend_init(kept, &fzta_rec_records_tables, err);
}

enum status fzta_database_open(struct house_host *host, struct lang_backend *kept, struct lang_db **out,
                               struct error *err) {
    const struct lang_db_options options = {.tables = &fzta_rec_records_tables, .backend = kept};
    if (lang_db_open(host, &options, out, err) != status_ok) {
        return status_failed;
    }
    if (fzta_rec_records_declare(host, err) == status_ok) {
        return status_ok;
    }
    struct error closing;
    (void)lang_db_close(*out, &closing); // what stopped it is said in err
    *out = nullptr;
    return status_failed;
}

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

// ---- BringOutside

static bool be_same_entries(struct allocator *a, const struct fzta_rec_tree *x, const struct fzta_rec_tree *y) {
    struct buf bx, by;
    buf_init(&bx, a);
    buf_init(&by, a);
    lang_encode(&fzta_rec_tree_desc, &(struct fzta_rec_tree){.entries = x->entries}, &bx);
    lang_encode(&fzta_rec_tree_desc, &(struct fzta_rec_tree){.entries = y->entries}, &by);
    return str_eq(buf_str(&bx), buf_str(&by));
}

enum status fzta_rec_bring_outside_on(struct house_node *node, struct lang_writing *w, struct allocator *a,
                                      const struct fzta_rec_bring_outside_ask *in, struct fzta_rec_brought_outside *out,
                                      struct error *err) {
    out->kept.items = ALLOC_ZEROED(a, uint32_t, in->trees.len + 1);
    for (size_t i = 0; i < in->trees.len; i++) {
        const struct fzta_rec_tree *t = &in->trees.items[i];
        if (t->id.len == 0) {
            error_set(err, "a tree without an id can't be brought");
            return status_failed;
        }
        struct fzta_rec_tree now;
        struct fzta_rec_outside mark = {};
        uint64_t at = 0, marked = 0;
        if (be_tree_now(node, a, t->id, &now, &at, err) != status_ok ||
            fzta_rec_outside_get_on(node, a, t->id, &mark, &marked, err) != status_ok) {
            return status_failed;
        }
        const bool same = at != 0 && be_same_entries(a, t, &now);
        const bool theirs = marked != 0 && mark.version == now.version && str_eq(mark.updated_at, now.updated_at);
        if (at != 0 && !same && !theirs) {
            out->kept.items[out->kept.len++] = (uint32_t)i;
            continue;
        }
        // Stamped as fzt-frontend stamps a save (RFC 3339, UTC), so the later sorts after.
        const bool put = at == 0 || (!same && str_compare(t->updated_at, now.updated_at) > 0);
        if (put && fzta_rec_tree_put_in(w, t, &at, err) != status_ok) {
            return status_failed;
        }
        out->put += put;
        out->same += !put;
        const struct fzta_rec_tree *is = put ? t : &now;
        const struct fzta_rec_outside from = {.id = t->id, .version = is->version, .updated_at = is->updated_at};
        if ((put || !theirs) && fzta_rec_outside_put_in(w, &from, &marked, err) != status_ok) {
            return status_failed;
        }
    }
    return status_ok;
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

static struct {
    struct platform_mutex lock;
    struct lang_db *db;
} be_test = {.lock = PLATFORM_MUTEX_INIT};

void fzta_trees_at(struct house_host *h) {
    platform_mutex_lock(&be_test.lock);
    struct error err;
    if (be_test.db != nullptr && lang_db_close(be_test.db, &err) != status_ok) {
        fault("fzt-automate: a test's database didn't close: %s", err.text);
    }
    be_test.db = nullptr;
    if (h != nullptr) {
        static unsigned made;
        char name[64];
        (void)snprintf(name, sizeof name, "fzta-test-%u-%u", (unsigned)platform_process_id(), made++);
        const struct lang_db_options options = {.tables = &fzta_rec_records_tables, .memory = name};
        if (lang_db_open(h, &options, &be_test.db, &err) != status_ok ||
            fzta_rec_records_declare(h, &err) != status_ok) {
            fault("fzt-automate: a test's database didn't open: %s", err.text);
        }
    }
    platform_mutex_unlock(&be_test.lock);
    fzta_trees_line_set(h != nullptr ? lang_line_here(h) : (struct lang_line){});
}
