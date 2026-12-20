// The text fzt-automate writes with ix/base (dates, hex, UTF-8) reads as it did with its own code.
#include "../src/fzta.h"
#include "check.h"

#include <gotext.h>

static bool same(const struct buf *b, const char *want) {
    return str_eq(buf_str(b), str_from(want));
}

static void query_escape_is_go(void) {
    struct buf out = FZTA_BUF;
    gotext_query_escape(STR("a b/c\xc3\xa9~"), &out);
    CHECK(same(&out, "a+b%2Fc%C3%A9~"));
    buf_drop(&out);
}

static void trim_and_one_line_read_runes(void) {
    CHECK(str_eq(fzta_trim(STR("\xe3\x80\x80 x y\t\xc2\xa0")), STR("x y")));
    CHECK(str_eq(fzta_trim(STR(" \t ")), STR("")));
    struct buf out = FZTA_BUF;
    fzta_one_line(STR("  \xc3\xa9t\xc3\xa9\n\n  hiver  "), 7, &out);
    CHECK(same(&out, "\xc3\xa9t\xc3\xa9 hiv"));
    buf_drop(&out);
}

static void an_old_time_is_its_day(void) {
    struct buf out = FZTA_BUF;
    // Mid-day UTC, so every zone's day is the same.
    int64_t then = date_days(2026, 3, 14) * 86400 + 12 * 3600;
    fzta_ago(then, then + (int64_t)30 * 86400, &out);
    CHECK(same(&out, "2026-03-14"));
    buf_drop(&out);
}

int main(void) {
    query_escape_is_go();
    trim_and_one_line_read_runes();
    an_old_time_is_its_day();
    return check_end("text_test");
}
