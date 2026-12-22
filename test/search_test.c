// Deleting what was said in Claude's sessions (search.c): the second asking says how much goes and what stays, only its
// one row is a yes, and whoever isn't a person at a terminal is refused before anything is asked of the database.
#include "../src/fzta.h"
#include "check.h"

#include <platform.h>

static void the_second_asking_says_what_goes_and_what_stays(void) {
    struct fzta_forget f = {.session = STR("cafe"), .size = {.lines = 412, .agents = 3, .agent_lines = 120}};
    struct fzt_items items = {0};
    fzta_forget_items(&f, STR("my plan"), &items);
    CHECK(items.len > 3);
    CHECK(str_eq(buf_str(&items.items[0].fields.items[0]), STR("All 412 lines, and its 3 subagents' 120")));
    size_t yes = 0, nas = 0;
    for (size_t i = 1; i < items.len; i++) {
        str text = buf_str(&items.items[i].fields.items[0]);
        yes += str_eq(buf_str(&items.items[i].action_target), STR(FZTA_FORGET_YES)) ? 1U : 0U;
        nas += str_starts_with(text, STR("Stays: the NAS's copy")) ? 1U : 0U;
    }
    CHECK(yes == 1);
    CHECK(!str_eq(buf_str(&items.items[1].action_target), STR(FZTA_FORGET_YES))); // the one it opens at
    CHECK(nas == 1);
    fzt_items_drop(&items);
    f.place = 7;
    items = (struct fzt_items){0};
    fzta_forget_items(&f, STR("my plan"), &items);
    CHECK(str_eq(buf_str(&items.items[0].fields.items[0]), STR("my plan")));
    fzt_items_drop(&items);
}

static void a_claude_is_refused(void) {
    platform_env_set(platform_env_claude_session, STR("cafe"));
    struct fzta_forget f = {.session = STR("cafe"), .transcript = STR("cafe"), .place = 7};
    struct fzta_cause why = {0};
    uint64_t lines = 0;
    bool left = true;
    CHECK(fzta_forget(&f, 1, &lines, &left, &why) == status_failed && !left);
    struct buf said;
    buf_init(&said, alloc_heap());
    fzta_cause_text(&why, &said);
    CHECK(str_find(buf_str(&said), STR("only Nelson")) < said.len);
    CHECK(lines == 0);
    buf_drop(&said);
    fzta_cause_drop(&why);
    platform_env_remove(platform_env_claude_session);
}

int main(void) {
    the_second_asking_says_what_goes_and_what_stays();
    a_claude_is_refused();
    return check_end("search_test");
}
