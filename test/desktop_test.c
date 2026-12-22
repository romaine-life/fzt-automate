// The windows folder, which Alt+Tab opens: every window but ix's own, which he is in as he looks.
#include "../src/fzta.h"
#include "check.h"

int main(void) {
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
