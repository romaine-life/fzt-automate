// Deleting what was said in Claude's sessions (search.c): whoever isn't a person at a terminal is refused before
// anything is asked of the database.
#include "../src/fzta.h"
#include "check.h"

#include <platform/file.h>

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
    a_claude_is_refused();
    return check_end("search_test");
}


[[gnu::used]] static const char again[] = "night-run-1226"; // only so that genesis part runs it again
