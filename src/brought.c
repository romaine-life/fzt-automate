// fzt-automate's trees from before its database (fzta_trees.h's fzta_trees_bring; backend plan 5.2): fzt-automate.tree
// on the house's log (gen/fzta_old), as a birth's wad left them and menu-save changed them, brought into the database by
// its call Bring (src/asks.c), each where it has none of that id or one saved before it, and left where they are. ix/ix
// has it done at every start, once this PC's copy of the log is whole, and ix.log says how many lay there and how many
// were put. It goes once every PC that holds the databases has run it.
#include "brought.h"
#include "fzta.h"
#include "fzta_trees.h"

#include <house_pc.h>
#include <stdio.h>

#include "fzta_records/types.h"
#include "fzta_old/records.h"
#include "fzta_old/records.inc"

// How long the bring waits for this PC's member while ix starts.
#define BROUGHT_UP_MS 30000U

static struct {
    struct platform_mutex lock; // held while they are brought
    struct house_host *from; // a test's; nullptr for this PC's
    bool done;               // this run's bring is done
} brought = {.lock = PLATFORM_MUTEX_INIT};

void fzta_brought_from(struct house_host *h) {
    platform_mutex_lock(&brought.lock);
    brought.from = h;
    brought.done = false;
    platform_mutex_unlock(&brought.lock);
}

struct brought_trees {
    struct alloc_arena arena;
    struct fzta_rec_tree *items; // the arena's
    size_t len, cap;
    struct error err;
    bool failed;
};

static bool brought_one(void *ctx, str key, uint64_t version, const struct fzta_old_tree *record) {
    (void)key, (void)version;
    struct brought_trees *t = ctx;
    if (t->len == t->cap) {
        size_t cap = t->cap * 2 + 8;
        struct fzta_rec_tree *more = ALLOC(&t->arena.allocator, struct fzta_rec_tree, cap);
        for (size_t i = 0; i < t->len; i++) {
            more[i] = t->items[i];
        }
        t->items = more;
        t->cap = cap;
    }
    // The same fields, numbered alike: read as the database's.
    struct buf bytes;
    buf_init(&bytes, alloc_heap());
    lang_encode(&fzta_old_tree_desc, record, &bytes);
    t->items[t->len] = (struct fzta_rec_tree){};
    t->failed = lang_decode(&t->arena.allocator, &fzta_rec_tree_desc, buf_str(&bytes), &t->items[t->len], &t->err) !=
                status_ok;
    t->len += !t->failed;
    buf_drop(&bytes);
    return !t->failed;
}

static void brought_declared_check(void *ctx, struct house_node *node) {
    *(bool *)ctx = fzta_old_records_declared_on(node);
}

// What lies on h's log, put; *put is how many were.
STATUS static enum status brought_make(struct house_host *h, struct brought_trees *t, uint32_t *put, struct error *err) {
    bool declared = false;
    if (house_host_call(h, brought_declared_check, &declared, err) != status_ok) {
        return status_failed;
    }
    if (!declared) {
        return status_ok; // a house that never had any
    }
    struct alloc_arena listed;
    alloc_arena_init(&listed, alloc_heap());
    enum status s = fzta_old_tree_list(h, &listed.allocator, STR(""), brought_one, t, err);
    alloc_arena_finish(&listed);
    if (s == status_ok && t->failed) {
        *err = t->err;
        return status_failed;
    }
    return s == status_ok && t->len > 0 ? fzta_ask_bring(t->items, t->len, put, err) : s;
}

enum status fzta_trees_bring(struct error *err) {
    platform_mutex_lock(&brought.lock);
    if (brought.done) {
        platform_mutex_unlock(&brought.lock);
        return status_ok;
    }
    struct house_host *test = brought.from;
    struct house_host *h = test != nullptr ? test : house_pc_host(BROUGHT_UP_MS, err);
    enum status s = status_failed;
    // Not from a copy that hasn't had what the PCs share: it would be taken for none.
    if (h != nullptr && (test != nullptr || house_pc_readable(err))) {
        struct brought_trees t = {};
        alloc_arena_init(&t.arena, alloc_heap());
        uint32_t put = 0;
        s = brought_make(h, &t, &put, err);
        if (s == status_ok) {
            brought.done = true;
            char counts[64];
            (void)snprintf(counts, sizeof counts, "%u of %zu trees", (unsigned)put, t.len);
            platform_log_fields(logline_level_info, STR("fzt-automate: what lay on the house's log is in its database"),
                                &(struct platform_log_field){STR("put"), str_from(counts), true}, 1);
        }
        alloc_arena_finish(&t.arena);
    }
    platform_mutex_unlock(&brought.lock);
    return s;
}
