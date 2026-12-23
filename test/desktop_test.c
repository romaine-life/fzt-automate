// The windows folder, which Alt+Tab opens: every window but ix's own, which he is in as he looks.
#include "../src/fzta.h"
#include "check.h"

// The row that says there is none runs nothing: only what the menu's file has runs by its name.
static void a_row_that_only_says_something_runs_nothing(void) {
    struct fzt_item row = {0};
    fzt_strings_push(&row.fields, STR("no other window is open"));
    struct buf line = FZTA_BUF;
    CHECK(fzta_classify(&row, STR(""), false, &line) == fzta_pick_none && line.len == 0);
    fzt_set(&row.path, STR("no other window is open"));
    CHECK(fzta_classify(&row, STR(""), false, &line) == fzta_pick_command);
    buf_drop(&line);
    fzt_item_drop(&row);
}

int main(void) {
    a_row_that_only_says_something_runs_nothing();
    struct fzta_windows ws = {0};
    fzta_windows_push(&ws, 11, 7, STR("ix"), STR("D:\\ix\\ix.exe"), STR(""));
    fzta_windows_push(&ws, 12, 8, STR("a page"), STR("C:\\b\\Browser.exe"), STR(""));
    struct fzta_rows rows = {0};
    fzta_window_rows_of(&ws, 7, &rows);
    CHECK(rows.len == 1);
    if (rows.len == 1) {
        CHECK(str_eq(buf_str(&rows.items[0].name), STR("browser")));
        CHECK(str_eq(buf_str(&rows.items[0].action), STR("focus 12")));
    }
    fzta_rows_drop(&rows);
    // With no other, a row says so.
    fzta_window_rows_of(&(struct fzta_windows){0}, 7, &rows);
    CHECK(rows.len == 1 && rows.items[0].action.len == 0);
    fzta_rows_drop(&rows);
    fzta_windows_drop(&ws);
    return check_end("desktop_test");
}
