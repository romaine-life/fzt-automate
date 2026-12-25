// What every picker here shares: a wait for ix's home that Escape leaves, and a row picked from a list.
#include <buildinfo.h>

#include "fzta.h"

bool fzta_waited(str title, void *self, void (*run)(void *self), void (*drop)(void *self)) {
    const struct fzt_wait w = {.self = self, .run = run, .drop = drop};
    bool left = false;
    fzt_terminal_wait(title, buildinfo_version(), &w, &left);
    return !left;
}

void fzta_delete_left(const char *name, const struct fzta_cause *err) {
    struct buf shown = FZTA_BUF;
    fzta_log_failure(STR(""), str_from(name), STR(""), err, &shown);
    buf_drop(&shown);
}

STATUS enum status fzta_pick_row(struct fzt_items *items, str title, struct buf *target, bool *picked,
                                 struct fzta_cause *err) {
    return fzta_pick_row_of(items, title, STR(""), target, picked, err);
}

STATUS enum status fzta_pick_row_of(struct fzt_items *items, str title, str words, struct buf *target, bool *picked,
                                    struct fzta_cause *err) {
    *picked = false;
    struct fzt_config cfg = {.border = true, .hide_palette = true, .header_lines = 1};
    fzt_set(&cfg.title, title);
    fzt_set(&cfg.query, words);
    struct fzt_terminal_pick pick = {0};
    struct error why;
    enum status st = fzt_terminal_run(items, &cfg, buildinfo_version(), &pick, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else if (str_eq(buf_str(&pick.kind), STR("select")) && pick.has_item && pick.item.has_action) {
        buf_put(target, buf_str(&pick.item.action_target));
        *picked = true;
    }
    fzt_terminal_pick_drop(&pick);
    return st;
}
