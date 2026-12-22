// fzt-automate's trees from before its database (fzta.h's fzta_bring; backend plan 5.2): fzt-automate.tree on the
// house's log (gen/fzta_old), as a birth's wad left them and menu-save changed them, brought into the database by its
// call Bring (src/asks.c) once a run: each where it has none of that id, or one saved before it, and left where they
// are. Where the house isn't up here, or can't be read yet, the next read tries again.
#include "brought.h"
#include "fzta.h"

#include <house_pc.h>
#include <stdio.h>

#include "fzta_records/types.h"
#include "fzta_old/records.h"
#include "fzta_old/records.inc"

// How long the bring waits for this PC's member while ix starts.
#define BROUGHT_UP_MS 30000U

static struct {
    struct platform_mutex lock;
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

void fzta_bring(void) {
    platform_mutex_lock(&brought.lock);
    bool done = brought.done;
    struct house_host *test = brought.from;
    platform_mutex_unlock(&brought.lock);
    if (done) {
        return;
    }
    struct error err = {};
    struct house_host *h = test != nullptr ? test : house_pc_host(BROUGHT_UP_MS, &err);
    if (h == nullptr || (test == nullptr && !house_pc_reaches(&err))) {
        return; // not up here yet
    }
    bool declared = false;
    if (house_host_call(h, brought_declared_check, &declared, &err) != status_ok) {
        return;
    }
    struct brought_trees t = {};
    alloc_arena_init(&t.arena, alloc_heap());
    struct alloc_arena listed;
    alloc_arena_init(&listed, alloc_heap());
    uint32_t put = 0;
    enum status s = declared ? fzta_old_tree_list(h, &listed.allocator, STR(""), brought_one, &t, &err) : status_ok;
    alloc_arena_finish(&listed);
    if (s == status_ok && t.failed) {
        err = t.err;
        s = status_failed;
    }
    s = s == status_ok && t.len > 0 ? fzta_ask_bring(t.items, t.len, &put, &err) : s;
    if (s == status_ok) {
        platform_mutex_lock(&brought.lock);
        brought.done = true;
        platform_mutex_unlock(&brought.lock);
        if (t.len > 0) {
            char counts[48];
            (void)snprintf(counts, sizeof counts, "%u of %zu", (unsigned)put, t.len);
            platform_log_fields(logline_level_info,
                                STR("fzt-automate: the trees on the house's log are in its database"),
                                &(struct platform_log_field){STR("put"), str_from(counts), true}, 1);
        }
    } else {
        platform_log_fields(logline_level_warn,
                            STR("fzt-automate: the trees on the house's log aren't brought into its database yet"),
                            &(struct platform_log_field){STR("why"), error_text(&err), true}, 1);
    }
    alloc_arena_finish(&t.arena);
}
