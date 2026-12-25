// The built-ins whose work another part of ix does, by a call: the strip's folder (ix/strip, TMUX-206) and the window's
// background (ix/window, ATT-33). Each is a row of the menu and no program: a part's output is never read (ORD-166).
#include <strip.h>
#include <window/app.h>

#include "fzta.h"

STATUS enum status fzta_ambience_background(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                            const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len > 0) return fzta_usage_error(err, "ambience-background");
    bool ambience = false;
    struct error why;
    if (window_background_toggle(&ambience, alloc_heap(), &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("the window's background couldn't be changed"));
        return status_failed;
    }
    buf_put(said, ambience ? STR("each tab has its ambience effect behind it") : STR("the ambience effects are off"));
    return status_ok;
}

// The tab the menu is over; where there is no menu, the tab this runs in.
STATUS static enum status tab_here(const struct fzta_ctx *ctx, struct buf *tab, struct fzta_cause *err) {
    if (ctx->tab.len > 0) {
        buf_put(tab, ctx->tab);
        return status_ok;
    }
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    if (!caller.has_tab) {
        fzta_not_in_pane(err);
        return status_failed;
    }
    buf_format(tab, "@%u", (unsigned)caller.tab);
    return status_ok;
}

// A strip's row as a row of the menu: a folder of this folder's, or strip-do with the row's words.
static void strip_row(const struct strip_palette_row *r, struct fzta_rows *out) {
    struct buf action = FZTA_BUF;
    if (r->words.len > 0) {
        struct fzt_strings line = {0};
        fzt_strings_push(&line, r->folder ? STR("strip-folder") : STR("strip-do"));
        for (size_t i = 0; i < r->words.len; i++) fzt_strings_push(&line, buf_str(&r->words.items[i]));
        if (r->folder) buf_put(&action, STR(FZTA_FOLDER_PREFIX));
        fzta_join_args(&line, &action);
        fzt_strings_drop(&line);
    }
    fzta_rows_push(out, buf_str(&r->name), buf_str(&r->description), buf_str(&action));
    buf_drop(&action);
}

STATUS enum status fzta_strip_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                   struct fzta_cause *err) {
    struct buf tab = FZTA_BUF;
    enum status st = tab_here(ctx, &tab, err);
    if (st == status_ok && !fzta_core_enter(err)) st = status_failed;
    if (st == status_ok) {
        str *path = fzta_strs_of(args);
        struct strip_palette_rows rows = {0};
        struct error why;
        st = strip_palette_list(buf_str(&tab), path, args->len, &rows, &why);
        fzta_reach_leave();
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
            fzta_fail(err, STR("the strip couldn't be read"));
        }
        for (size_t i = 0; st == status_ok && i < rows.len; i++) strip_row(&rows.items[i], out);
        strip_palette_rows_drop(&rows);
        fzta_strs_free(path, args->len);
    }
    buf_drop(&tab);
    return st;
}

STATUS enum status fzta_strip_do(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                 const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)out;
    (void)said;
    struct buf tab = FZTA_BUF, client = FZTA_BUF, failed = FZTA_BUF;
    buf_put(&client, ctx->client);
    enum status st = tab_here(ctx, &tab, err);
    if (st == status_ok && client.len == 0) st = fzta_caller_client(&client, err);
    if (st == status_ok && !fzta_core_enter(err)) st = status_failed;
    if (st == status_ok) {
        str *words = fzta_strs_of(args);
        st = strip_palette_do(buf_str(&tab), buf_str(&client), words, args->len, &failed);
        fzta_reach_leave();
        if (st != status_ok) fzta_fail(err, buf_str(&failed));
        fzta_strs_free(words, args->len);
    }
    buf_drop(&failed);
    buf_drop(&client);
    buf_drop(&tab);
    return st;
}
