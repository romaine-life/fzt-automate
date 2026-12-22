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

// A pick of the menu that is one of fzt-automate's own opens typed, with no words, as its words of a build before are
// read; the rest of his rows keep theirs.
static void picks_open_typed(void) {
    struct fzta_cause err = {0};
    struct fzta_step s;
    struct fzta_tab_request req;
    CHECK(fzta_resolve(STR("work-on-app codex"), &s, &err) == status_ok);
    CHECK(fzta_takeover_request(STR("@4"), STR("c"), &s, &req, &err) == status_ok);
    const struct lang_fzt_automate_work_on_app *work =
        req.run != nullptr ? lang_app_run_get_fzt_automate_work_on_app(req.run) : nullptr;
    CHECK(work != nullptr && work->agent == lang_fzt_automate_agent_codex && work->has_tab && work->tab == 4);
    CHECK(req.native && req.program.argv.len == 0 && req.has_option);
    fzta_tab_request_drop(&req);
    fzta_step_drop(&s);
    CHECK(fzta_resolve(STR("launch-claude D:/w"), &s, &err) == status_ok);
    struct fzta_respawn_request again;
    CHECK(fzta_respawn_pick_request(3, STR("D:/r"), &s, &again, &err) == status_ok);
    const struct lang_fzt_automate_launch_claude *claude =
        again.run != nullptr ? lang_app_run_get_fzt_automate_launch_claude(again.run) : nullptr;
    CHECK(claude != nullptr && str_eq(claude->folder, STR("D:/w")));
    fzta_respawn_request_drop(&again);
    fzta_step_drop(&s);
    CHECK(fzta_resolve(STR("resume-claude"), &s, &err) == status_ok);
    CHECK(fzta_takeover_request(STR("@4"), STR("c"), &s, &req, &err) == status_ok);
    CHECK(req.run == nullptr && req.program.argv.len == 2 && str_eq(req.program.argv.items[1], STR("resume-claude")));
    fzta_tab_request_drop(&req);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

int main(void) {
    runs_carry_the_words_they_replace();
    picks_open_typed();
    return check_end("origin_test");
}
