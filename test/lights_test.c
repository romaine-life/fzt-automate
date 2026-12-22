// `lights` (src/lights.c): its arguments as before, and what it says when home can't be asked. Nothing reaches a hub: what
// the ask then does is ix/automations' own tests'.
#include "../src/fzta.h"
#include "check.h"

static struct fzt_strings words(const char *a, const char *b, const char *c) {
    struct fzt_strings s = {0};
    const char *all[] = {a, b, c};
    for (size_t i = 0; i < 3 && all[i] != nullptr; i++) fzt_strings_push(&s, str_from(all[i]));
    return s;
}

// The last ask's words, which its color is a part of: kept until the next.
static struct fzt_strings asked;

static bool asks(const char *a, const char *b, const char *c, struct fzta_lights_asked *out) {
    fzt_strings_drop(&asked);
    asked = words(a, b, c);
    struct fzta_cause err = {0};
    bool ok = fzta_lights_ask(&asked, out, &err) == status_ok;
    fzta_cause_drop(&err);
    return ok;
}

static void the_arguments_are_read_as_before(void) {
    struct fzta_lights_asked a;
    CHECK(asks("off", nullptr, nullptr, &a) && a.mode == fzta_lights_off && a.minutes == 30);
    CHECK(asks("night", "red", nullptr, &a) && a.mode == fzta_lights_night && str_eq(a.color, STR("red")) &&
          a.minutes == 120);
    CHECK(asks("night", "45", nullptr, &a) && str_eq(a.color, STR("warm")) && a.minutes == 45);
    CHECK(!asks("off", "45", nullptr, &a));
    CHECK(!asks("night", "pink", nullptr, &a));
    CHECK(!asks("night", "red", "1441", &a));
    CHECK(!asks("on", "now", nullptr, &a));
}

STATUS static enum status away(void *ctx, str ask, struct retry_stop *stop, struct buf *answer, struct error *err) {
    (void)ctx, (void)ask, (void)stop, (void)answer;
    error_set(err, "made up: no PC answers");
    return status_failed;
}

static void with_home_away_nothing_is_changed(void) {
    const struct lang_line line = lang_line_to((struct lang_carrier){.carry = away});
    struct fzt_strings w = words("night", "red", "60");
    struct buf said = FZTA_BUF, screen = FZTA_BUF;
    struct fzta_cause err = {0};
    CHECK(fzta_lights_over(&line, &w, &said, &err) == status_failed);
    CHECK(said.len == 0);
    fzta_on_screen(&err, &screen);
    CHECK(str_starts_with(buf_str(&screen), STR("nothing was changed: ix's data can't be reached")));
    fzt_strings_drop(&w);
    buf_drop(&said);
    buf_drop(&screen);
    fzta_cause_drop(&err);
}

int main(void) {
    the_arguments_are_read_as_before();
    with_home_away_nothing_is_changed();
    fzt_strings_drop(&asked);
    return check_end("lights_test");
}
