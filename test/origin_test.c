// A pane left open by a build before this one comes back as what it was: the words it ran are read into its run.
#include "../src/fzta.h"
#include "check.h"

#include <fzt_automate.h>

// A pane a build before ran by fzt-automate's words is read once into its run, Nelson's other words left as words.
static void runs_carry_the_words_they_replace(void) {
    struct allocator *a = alloc_heap();
    const str run_all[] = {STR("--run")};
    struct lang_app_run *run = fzta_carry(a, run_all, 1, STR(""));
    const struct lang_fzt_automate_menu *menu = run != nullptr ? lang_app_run_get_fzt_automate_menu(run) : nullptr;
    CHECK(menu != nullptr && menu->run_all && !menu->main);
    lang_free(a, &lang_app_run_desc, run);
    const str launch[] = {STR("launch-claude"), STR("D:/w")};
    run = fzta_carry(a, launch, 2, STR(""));
    const struct lang_fzt_automate_launch_claude *claude =
        run != nullptr ? lang_app_run_get_fzt_automate_launch_claude(run) : nullptr;
    CHECK(claude != nullptr && str_eq(claude->folder, STR("D:/w")));
    lang_free(a, &lang_app_run_desc, run);
    const str codex[] = {STR("launch-codex")};
    run = fzta_carry(a, codex, 1, STR(""));
    CHECK(run != nullptr && lang_app_run_get_fzt_automate_launch_codex(run) != nullptr);
    lang_free(a, &lang_app_run_desc, run);
    const str work_words[] = {STR("work-on-app"), STR("codex"), STR("@4")};
    run = fzta_carry(a, work_words, 3, STR(""));
    const struct lang_fzt_automate_work_on_app *carried =
        run != nullptr ? lang_app_run_get_fzt_automate_work_on_app(run) : nullptr;
    CHECK(carried != nullptr && carried->agent == lang_fzt_automate_agent_codex && carried->has_tab &&
          carried->tab == 4);
    lang_free(a, &lang_app_run_desc, run);
    const str others[] = {STR("lights"), STR("off")};
    CHECK(fzta_carry(a, others, 2, STR("")) == nullptr);
    const str bad[] = {STR("work-on-app"), STR("vim")};
    CHECK(fzta_carry(a, bad, 2, STR("")) == nullptr);
}

int main(void) {
    runs_carry_the_words_they_replace();
    return check_end("origin_test");
}
