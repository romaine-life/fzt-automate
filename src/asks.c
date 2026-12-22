// fzt-automate's named calls, asked (gen/fzta_records/calls.proto; backend plan 5.2): the menu's trees from
// fzt-automate's database over its line, from any PC (fzta_trees.h's fzta_trees_line_set). trees.c asks through these
// alone, and fzt-frontend's trees (trees.c's fzta_trees_born) are put in through them.
#include "fzta.h"

#include "fzta_records/calls.h"
#include "fzta_records/calls.inc"
#include "fzta_records/types.inc"

// How many times a save is made again when another change got there first.
#define ASKS_TRIES 4

STATUS static enum status asks_no_line(void *ctx, str ask, struct retry_stop *stop, struct buf *answer,
                                       struct error *err) {
    (void)ctx, (void)ask, (void)stop, (void)answer;
    error_set(err, "this ix has no line to fzt-automate's database");
    return status_failed;
}

static struct {
    struct platform_mutex lock;
    struct lang_line line;
} asks = {.lock = PLATFORM_MUTEX_INIT, .line = {.carrier = {.carry = asks_no_line}}};

void fzta_trees_line_set(struct lang_line line) {
    platform_mutex_lock(&asks.lock);
    bool none = line.here == nullptr && line.carrier.carry == nullptr;
    asks.line = none ? (struct lang_line){.carrier = {.carry = asks_no_line}} : line;
    platform_mutex_unlock(&asks.lock);
}

static struct lang_line asks_line(void) {
    platform_mutex_lock(&asks.lock);
    struct lang_line line = asks.line;
    platform_mutex_unlock(&asks.lock);
    return line;
}

enum status fzta_ask_trees(struct allocator *a, struct fzta_rec_trees_answer *out, struct error *err) {
    const struct lang_line line = asks_line();
    *out = (struct fzta_rec_trees_answer){};
    return fzta_rec_trees(&line, a, &(struct fzta_rec_trees_ask){}, out, err);
}

enum status fzta_ask_save(const struct fzta_rec_tree *tree, int64_t base_version, bool *moved, struct error *err) {
    const struct lang_line line = asks_line();
    const struct fzta_rec_save_ask ask = {.tree = (struct fzta_rec_tree *)tree, .base_version = base_version};
    enum status s = status_failed;
    bool stale = true;
    for (int tries = 0; stale && tries < ASKS_TRIES; tries++) {
        stale = false;
        struct fzta_rec_saved saved = {};
        s = fzta_rec_save(&line, alloc_heap(), &ask, &saved, &stale, err);
        *moved = s == status_ok && saved.moved;
        lang_clear(alloc_heap(), &fzta_rec_saved_desc, &saved);
    }
    return s;
}

enum status fzta_ask_bring_outside(struct fzta_rec_tree *trees, size_t len, struct fzta_rec_brought_outside *out,
                                   struct error *err) {
    const struct lang_line line = asks_line();
    const struct fzta_rec_bring_outside_ask ask = {.trees = {trees, len}};
    enum status s = status_failed;
    bool stale = true;
    for (int tries = 0; stale && tries < ASKS_TRIES; tries++) {
        stale = false;
        lang_clear(alloc_heap(), &fzta_rec_brought_outside_desc, out);
        *out = (struct fzta_rec_brought_outside){};
        s = fzta_rec_bring_outside(&line, alloc_heap(), &ask, out, &stale, err);
    }
    return s;
}

enum status fzta_ask_forget(str id, const uint32_t *at, size_t depth, int64_t base_version, str updated_at, bool *moved,
                            struct error *err) {
    const struct lang_line line = asks_line();
    const struct fzta_rec_forget_ask ask = {
        .id = id, .at = {(uint32_t *)at, depth}, .base_version = base_version, .updated_at = updated_at};
    enum status s = status_failed;
    bool stale = true;
    for (int tries = 0; stale && tries < ASKS_TRIES; tries++) {
        stale = false;
        struct fzta_rec_forgot forgot = {};
        s = fzta_rec_forget(&line, alloc_heap(), &ask, &forgot, &stale, err);
        *moved = s == status_ok && forgot.moved;
        lang_clear(alloc_heap(), &fzta_rec_forgot_desc, &forgot);
    }
    return s;
}
