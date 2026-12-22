// The picker the menu app draws for another app (serve.c), started typed (FztAutomatePick): what is typed finds a row by
// its name or its description, and the picked row's number is what comes back.
#include "../src/fzta.h"
#include "check.h"

#include <platform.h>

STATUS static enum status frame_drawn(void *self, const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown,
                                      struct error *err) {
    (void)self;
    (void)frame;
    (void)shown;
    (void)err;
    return status_ok;
}

// Opens the picker over two rows, types keys, and hangs up: the row picked, 0 for none.
static uint32_t picked(const char *keys) {
    const struct lang_row rows[] = {
        {.name = STR("Refresh"), .description = STR("fetch the feeds"), .id = 5},
        {.name = STR("Close"), .description = STR("leave the reader"), .id = 6},
    };
    struct buf lines = FZTA_BUF;
    fzta_picker_rows(rows, sizeof rows / sizeof rows[0], &lines);
    struct lang_fzt_automate_pick pick = {.title = STR("--feed")};
    struct lang_app_run run = {0};
    lang_app_run_set_fzt_automate_pick(&run, &pick);
    struct lang_menu_start start = {.cols = 60, .rows = 12, .run = &run};
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 60, 12, (struct fzt_served_output){.draw = frame_drawn});
    fzt_served_input(&input, str_from(keys));
    fzt_served_hang_up(&input);
    struct buf out = FZTA_BUF;
    struct buf errout = FZTA_BUF;
    struct fzta_menu_io io = {
        .start = &start, .rows = buf_str(&lines), .screen = &screen, .out = &out, .errout = &errout};
    int code = fzta_serve_menu(&io);
    CHECK(errout.len == 0);
    uint32_t row = 0;
    struct buf text = FZTA_BUF;
    if (!fzta_picker_output(code, buf_str(&out), &row, &text)) row = 0;
    buf_drop(&text);
    buf_drop(&errout);
    buf_drop(&out);
    buf_drop(&lines);
    fzt_served_input_drop(&input);
    return row;
}

// A run this build doesn't know (another build's, side by side with it in a release) ends at once and says so.
static void a_run_it_doesnt_know_ends_at_once(void) {
    struct lang_app_run run = {0};
    struct lang_menu_start start = {.cols = 60, .rows = 12, .run = &run};
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 60, 12, (struct fzt_served_output){.draw = frame_drawn});
    struct buf out = FZTA_BUF;
    struct buf errout = FZTA_BUF;
    struct fzta_menu_io io = {.start = &start, .screen = &screen, .out = &out, .errout = &errout};
    CHECK(fzta_serve_menu(&io) == 2);
    str said = buf_str(&errout);
    CHECK(str_find(said, STR("something it doesn't draw")) < said.len);
    if (io.screen != nullptr) fzt_served_drop(io.screen);
    buf_drop(&errout);
    buf_drop(&out);
    fzt_served_input_drop(&input);
}

int main(void) {
    CHECK(picked("close\r") == 6);
    CHECK(picked("reader\r") == 6);
    CHECK(picked("neither\r") == 0);
    CHECK(picked("") == 0);
    a_run_it_doesnt_know_ends_at_once();
    return check_end("picker_test");
}
