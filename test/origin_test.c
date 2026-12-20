// "claude for this app" knows the tab it came from: the menu's takeover gives work-on-app the tab it is over as its
// last word, and the menu names the row for that tab's app.
#include "../src/fzta.h"
#include "check.h"

#include <fzt_automate.h>

static bool text_has(const struct fzta_cause *c, const char *want) {
    struct buf text = FZTA_BUF;
    fzta_cause_text(c, &text);
    bool has = str_find(buf_str(&text), str_from(want)) < text.len;
    buf_drop(&text);
    return has;
}

static void the_takeover_gives_the_tab_it_is_over(void) {
    struct fzta_step s;
    struct fzta_cause err = {0};
    CHECK(fzta_resolve(STR("work-on-app claude"), &s, &err) == status_ok);
    struct fzta_tab_request req;
    CHECK(fzta_takeover_request(STR("@7"), STR("client-1"), &s, &req, &err) == status_ok);
    CHECK(req.argc == 4);
    if (req.argc == 4) {
        CHECK(str_eq(req.argv[0], STR(FZTA_ROLE)));
        CHECK(str_eq(req.argv[1], STR("work-on-app")));
        CHECK(str_eq(req.argv[2], STR("claude")));
        CHECK(str_eq(req.argv[3], STR("@7")));
    }
    // The option stays, as the Ctrl+T chord's.
    CHECK(req.has_option && str_eq(req.option.value, STR("@7")));
    fzta_tab_request_drop(&req);
    fzta_step_drop(&s);
    // A built-in that reads no origin is given none.
    CHECK(fzta_resolve(STR("resume-claude"), &s, &err) == status_ok);
    CHECK(fzta_takeover_request(STR("@7"), STR("client-1"), &s, &req, &err) == status_ok);
    CHECK(req.argc == 2);
    fzta_tab_request_drop(&req);
    fzta_step_drop(&s);
    CHECK(fzta_cause_empty(&err));
    fzta_cause_drop(&err);
}

static void work_on_app_takes_the_tab_from_its_word(void) {
    struct fzt_strings args = {0};
    fzt_strings_push(&args, STR("claude"));
    fzt_strings_push(&args, STR("seven"));
    struct fzta_ctx ctx = {STR("")};
    struct buf said = FZTA_BUF;
    struct fzta_cause err = {0};
    CHECK(fzta_work_on_app(&ctx, nullptr, &args, &said, &err) == status_failed);
    CHECK(text_has(&err, "usage: work-on-app"));
    fzta_cause_drop(&err);
    // Given its tab, it never says the world didn't say which: here, in no world, it goes on to ask what that tab
    // runs, and that is what fails.
    buf_clear(&args.items[1]);
    buf_put(&args.items[1], STR("@7"));
    CHECK(fzta_work_on_app(&ctx, nullptr, &args, &said, &err) == status_failed);
    CHECK(!text_has(&err, "which tab this was started from"));
    CHECK(text_has(&err, "the world can't say what the tab you came from is running"));
    fzta_cause_drop(&err);
    buf_drop(&said);
    fzt_strings_drop(&args);
}

static void the_rows_are_named_for_the_app(void) {
    str menu = STR("- name: \"claude for this app\"\n"
                   "  action: \"work-on-app claude\"\n"
                   "- name: \"codex for this app\"\n"
                   "  action: \"work-on-app codex\"\n"
                   "- name: \"string lab\"\n"
                   "  action: \"launch 'String Lab' tool:string-lab\"\n");
    struct fzt_items items = {0};
    struct error why;
    CHECK(fzt_load_yaml(menu, &items, &why) == status_ok);
    CHECK(items.len == 3);
    fzta_name_work_rows(&items, STR(""));
    if (items.len == 3) CHECK(str_eq(buf_str(&items.items[0].fields.items[0]), STR("claude for this app")));
    fzta_name_work_rows(&items, STR("spotify"));
    if (items.len == 3) {
        CHECK(str_eq(buf_str(&items.items[0].fields.items[0]), STR("claude for spotify")));
        CHECK(str_eq(buf_str(&items.items[1].fields.items[0]), STR("codex for spotify")));
        CHECK(str_eq(buf_str(&items.items[2].fields.items[0]), STR("string lab")));
    }
    fzt_items_drop(&items);
}

// What ix's own code opens is a run: work-on-app's typed tab is its origin, as its word was; and a pane a build before
// ran by fzt-automate's words is read once into its run, Nelson's other words left as words.
static void runs_carry_the_words_they_replace(void) {
    struct fzta_ctx ctx = {STR("")};
    struct buf said = FZTA_BUF;
    struct fzta_cause err = {0};
    struct lang_fzt_automate_work_on_app work = {.agent = lang_fzt_automate_agent_claude, .tab = 7, .has_tab = true};
    CHECK(fzta_work_on_app_typed(&ctx, nullptr, &work, &said, &err) == status_failed);
    CHECK(!text_has(&err, "which tab this was started from"));
    CHECK(text_has(&err, "the world can't say what the tab you came from is running"));
    fzta_cause_drop(&err);
    buf_drop(&said);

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

    // The main menu's run says the tab it is for, as its options.
    struct lang_fzt_automate_menu main_menu = {.main = true, .tab = 3, .has_tab = true, .client = STR("c1"),
                                               .open = STR("tmux")};
    struct buf tab = FZTA_BUF;
    struct fzta_menu_options o = fzta_menu_options_of(&main_menu, &tab);
    CHECK(o.main && !o.run_all && str_eq(o.tab, STR("@3")) && str_eq(o.client, STR("c1")) && str_eq(o.open, STR("tmux")));
    buf_drop(&tab);
}

int main(void) {
    the_takeover_gives_the_tab_it_is_over();
    runs_carry_the_words_they_replace();
    work_on_app_takes_the_tab_from_its_word();
    the_rows_are_named_for_the_app();
    return check_end("origin_test");
}
