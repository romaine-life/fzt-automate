// The app's run ends at once when no thread of it is left; and at night (reach_night_test.c) one that outlives it (a
// built-in left with Escape) reaches nothing once the run has ended.
#include "../src/fzta.h"
#include "check.h"

#include <platform/test_waited.h>

#ifndef REACH_NIGHT
#define REACH_NIGHT false
#endif

int main(void) {
    size_t live = alloc_live();
    // No thread left: the run ends at once.
    fzta_reach_begin();
    struct fzta_reach r = fzta_reach_here();
    CHECK(fzta_reach_enter());
    fzta_reach_leave();
    fzta_reach_let_go(&r);
    struct platform_waited w;
    platform_waited_begin(&w);
    fzta_reach_end();
    CHECK(platform_waited_end(&w) < FZTA_REACH_END_MS / 2); // not the wait for one that is left
    if (REACH_NIGHT) {
        // One still held when the wait is over: from then on nothing goes through it.
        fzta_reach_begin();
        r = fzta_reach_here();
        fzta_reach_end();
        fzta_reach_give(r);
        CHECK(!fzta_reach_enter());
        struct fzta_cause err = {0};
        CHECK(fzta_core_system_session(&err) != status_ok);
        fzta_cause_drop(&err);
        fzta_reach_let_go(&r);
        fzta_reach_give((struct fzta_reach){0});
    }
    CHECK(alloc_live() == live);
    return check_end("reach_test");
}
