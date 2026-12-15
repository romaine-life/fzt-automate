// The menu and the popup's tests, new with the port (the Rust had none for them): picks, action
// lines, the palette's rows, command folders, the world's requests, overruns and the times the last
// output is stamped with, so the sanitizers and the allocator's leak list run over them.
#include "../src/fzta.h"

#include <test_harness.h>
#include <platform.h>

static struct fzt_item item_of(str name, str kind, str target) {
    struct fzt_item it = {.parent_idx = -1, .property_of = -1};
    fzt_strings_push(&it.fields, name);
    if (kind.len > 0) fzt_item_set_action(&it, kind, target);
    return it;
}

// ---- popup.rs: picks

TEST(a_url_pick_is_its_target) {
    struct fzt_item it = item_of(STR("Photos"), STR("url"), STR("photos.google.com"));
    struct buf line = FZTA_BUF;
    EXPECT_EQ(fzta_classify(&it, STR(""), false, &line), fzta_pick_url);
    EXPECT_STR_EQ(buf_str(&line), STR("photos.google.com"));
    buf_drop(&line);
    fzt_item_drop(&it);
}

TEST(a_command_pick_runs_its_action_or_its_name) {
    struct fzt_item it = item_of(STR("Git"), STR("command"), STR("gitprune"));
    struct buf line = FZTA_BUF;
    EXPECT_EQ(fzta_classify(&it, STR(""), false, &line), fzta_pick_command);
    EXPECT_STR_EQ(buf_str(&line), STR("gitprune"));
    fzt_item_drop(&it);
    buf_clear(&line);
    // A leaf with no action runs by its name.
    it = item_of(STR("notepad"), STR(""), STR(""));
    EXPECT_EQ(fzta_classify(&it, STR(""), false, &line), fzta_pick_command);
    EXPECT_STR_EQ(buf_str(&line), STR("notepad"));
    fzt_item_drop(&it);
    buf_clear(&line);
    // A folder runs nothing.
    it = item_of(STR("Windows"), STR("command"), STR("folder:windows"));
    EXPECT_EQ(fzta_classify(&it, STR(""), false, &line), fzta_pick_none);
    EXPECT_EQ(line.len, 0U);
    fzt_item_drop(&it);
    buf_drop(&line);
}

TEST(text_typed_for_an_input_is_one_quoted_argument) {
    struct fzt_item it = item_of(STR("Search"), STR("command"), STR("claude-search"));
    struct buf line = FZTA_BUF;
    EXPECT_EQ(fzta_classify(&it, STR("it's late"), true, &line), fzta_pick_command);
    EXPECT_STR_EQ(buf_str(&line), STR("claude-search 'it''s late'"));
    buf_drop(&line);
    fzt_item_drop(&it);
}

TEST(a_takeover_is_an_app_a_terminal_builtin_or_a_program_not_quick) {
    struct fzt_item it = item_of(STR("x"), STR("command"), STR("x"));
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("explore"), &s, &err), status_ok);
    EXPECT_EQ(fzta_is_takeover(&s, &it), true);
    fzta_step_drop(&s);
    EXPECT_EQ(fzta_resolve(STR("fnlock"), &s, &err), status_ok);
    EXPECT_EQ(fzta_is_takeover(&s, &it), false);
    fzta_step_drop(&s);
    EXPECT_EQ(fzta_resolve(STR("notepad.exe"), &s, &err), status_ok);
    EXPECT_EQ(fzta_is_takeover(&s, &it), true);
    it.quick = true;
    EXPECT_EQ(fzta_is_takeover(&s, &it), false);
    fzta_step_drop(&s);
    EXPECT_EQ(fzta_resolve(STR("system:notes notes.exe"), &s, &err), status_ok);
    EXPECT_EQ(fzta_is_takeover(&s, &it), true);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
    fzt_item_drop(&it);
    EXPECT_STR_EQ(fzta_item_name(&(struct fzt_item){0}), STR("command"));
}

// ---- run.rs: action lines

TEST(an_action_line_resolves_to_a_builtin_a_program_or_an_app) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    struct buf label = FZTA_BUF;
    EXPECT_EQ(fzta_resolve(STR("focus 'My Window'"), &s, &err), status_ok);
    EXPECT_EQ(s.kind, fzta_step_builtin);
    EXPECT_EQ(s.args.len, 1U);
    EXPECT_STR_EQ(buf_str(&s.args.items[0]), STR("My Window"));
    fzta_step_label(&s, &label);
    EXPECT_STR_EQ(buf_str(&label), STR("focus"));
    fzta_step_drop(&s);
    buf_clear(&label);
    EXPECT_EQ(fzta_resolve(STR("C:/Tools/Thing.exe --go"), &s, &err), status_ok);
    EXPECT_EQ(s.kind, fzta_step_program);
    EXPECT_EQ(s.role, false);
    EXPECT_EQ(s.args.len, 2U);
    fzta_step_label(&s, &label);
    EXPECT_STR_EQ(buf_str(&label), STR("Thing"));
    fzta_step_drop(&s);
    buf_clear(&label);
    EXPECT_EQ(fzta_resolve(STR("system:notes notes.exe"), &s, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&s.app), STR("notes"));
    fzta_step_label(&s, &label);
    EXPECT_STR_EQ(buf_str(&label), STR("notes"));
    fzta_step_drop(&s);
    buf_drop(&label);
    fzta_cause_drop(&err);
}

TEST(an_action_line_that_cant_run_says_why) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    struct buf text = FZTA_BUF;
    EXPECT_EQ(fzta_resolve(STR("system:notes"), &s, &err), status_failed);
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("the entry has no action"));
    fzta_cause_drop(&err);
    buf_clear(&text);
    EXPECT_EQ(fzta_resolve(STR("system:notes fnlock"), &s, &err), status_failed);
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("the notes app runs fnlock, a built-in; a system app runs a program"));
    fzta_cause_drop(&err);
    buf_clear(&text);
    EXPECT_EQ(fzta_program_path(STR("no-such-program-fzta-test"), &text, &err), status_failed);
    buf_clear(&text);
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("no-such-program-fzta-test isn't installed here (not on PATH)"));
    fzta_cause_drop(&err);
    buf_drop(&text);
}

TEST(an_exit_is_said_as_go_said_it) {
    struct buf text = FZTA_BUF;
    fzta_exit_text(&(struct platform_exit_status){platform_exit_code, 3}, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("exit status 3"));
    buf_drop(&text);
}

// ---- handoff.rs and tabdir.rs

TEST(a_bookmark_without_a_scheme_gets_https) {
    struct buf out = FZTA_BUF;
    fzta_with_scheme(STR("photos.google.com"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("https://photos.google.com"));
    buf_clear(&out);
    fzta_with_scheme(STR("mailto:me@example.com"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("mailto:me@example.com"));
    buf_clear(&out);
    fzta_with_scheme(STR("ms-settings:display"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("ms-settings:display"));
    buf_clear(&out);
    fzta_with_scheme(STR("1x:y"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("https://1x:y"));
    buf_drop(&out);
}

TEST(a_tab_folder_is_the_first_report_cleaned) {
    struct buf out = FZTA_BUF;
    str reports[3] = {STR(" "), STR("file://pc/D:/repos//ix/"), STR("C:/elsewhere")};
    fzta_clean_tab_folder(reports, 3, &out);
    EXPECT_STR_EQ(buf_str(&out), fzt_is_windows() ? STR("D:\\repos\\ix") : STR("D:/repos/ix"));
    buf_clear(&out);
    str none[2] = {STR(""), STR("")};
    fzta_clean_tab_folder(none, 2, &out);
    EXPECT_EQ(out.len, 0U);
    buf_drop(&out);
    uint32_t id = 0;
    EXPECT_EQ(fzta_parse_tab(STR("@12"), &id), true);
    EXPECT_EQ(id, 12U);
    EXPECT_EQ(fzta_parse_tab(STR("12"), &id), false);
    EXPECT_EQ(fzta_parse_tab(STR("@"), &id), false);
    EXPECT_EQ(fzta_parse_tab(STR("@99999999999"), &id), false);
}

// ---- palette.rs

TEST(palette_rows_skip_empty_lines_and_carriage_returns) {
    struct fzt_strings rows = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_read_palette_rows(STR("a\r\n\nb\nc"), &rows, &err), status_ok);
    EXPECT_EQ(rows.len, 3U);
    EXPECT_STR_EQ(buf_str(&rows.items[0]), STR("a"));
    EXPECT_STR_EQ(buf_str(&rows.items[2]), STR("c"));
    fzt_strings_drop(&rows);
}

TEST(palette_rows_graft_as_a_folder_of_submenus) {
    struct fzt_items items = {0};
    struct fzt_strings rows = {0};
    fzt_strings_push(&rows, STR("0\tTabs\t\t\tt1"));
    fzt_strings_push(&rows, STR("1\tSub\tthe sub\t\tt2\ta,b c"));
    fzt_strings_push(&rows, STR("5\ttoo deep\t\t\tx"));
    fzt_strings_push(&rows, STR("0\tshort"));
    fzt_strings_push(&rows, STR("0\tAsk\t\tname\tt3"));
    fzta_graft_palette(&items, &rows);
    EXPECT_EQ(items.len, 4U);
    const struct fzt_item *folder = &items.items[0];
    EXPECT_STR_EQ(fzt_item_name(folder), STR("tmux"));
    EXPECT_EQ(folder->injected, true);
    EXPECT_EQ(folder->has_children, true);
    EXPECT_EQ(folder->tag_default, true);
    const struct fzt_item *tabs = &items.items[1];
    EXPECT_EQ(tabs->depth, 1);
    EXPECT_EQ(tabs->parent_idx, 0);
    EXPECT_EQ(tabs->has_children, true);
    EXPECT_EQ(tabs->has_action, false);
    EXPECT_STR_EQ(buf_str(&tabs->path), STR("tmux \xE2\x80\xBA Tabs"));
    const struct fzt_item *sub = &items.items[2];
    EXPECT_EQ(sub->depth, 2);
    EXPECT_EQ(sub->parent_idx, 1);
    EXPECT_EQ(sub->fields.len, 2U);
    EXPECT_EQ(sub->tags.len, 3U);
    EXPECT_STR_EQ(buf_str(&sub->tags.items[2]), STR("c"));
    EXPECT_STR_EQ(buf_str(&sub->path), STR("tmux \xE2\x80\xBA Tabs \xE2\x80\xBA Sub"));
    struct buf pick = FZTA_BUF;
    fzta_palette_pick(sub, STR(""), false, &pick);
    EXPECT_STR_EQ(buf_str(&pick), STR("t2"));
    buf_clear(&pick);
    const struct fzt_item *ask = &items.items[3];
    EXPECT_STR_EQ(buf_str(&ask->input), STR("name"));
    EXPECT_EQ(ask->parent_idx, 0);
    fzta_palette_pick(ask, STR("hi"), true, &pick);
    EXPECT_STR_EQ(buf_str(&pick), STR("t3\thi"));
    buf_drop(&pick);
    fzt_strings_drop(&rows);
    fzt_items_drop(&items);
}

TEST(a_coloured_palette_row_is_plain_for_search_and_styled_to_draw) {
    struct fzt_item it = {0};
    // The sessions role's colours, as the row brings them: ESC [31m.
    const char esc = 27;
    struct buf red = FZTA_BUF;
    buf_format(&red, "%c[31mRed%c[0m", esc, esc);
    fzta_palette_fields(buf_str(&red), STR(""), &it);
    buf_drop(&red);
    EXPECT_EQ(it.fields.len, 1U);
    EXPECT_STR_EQ(buf_str(&it.fields.items[0]), STR("Red"));
    EXPECT_EQ(it.styled_fields.len, 1U);
    fzt_item_drop(&it);
    it = (struct fzt_item){0};
    fzta_palette_fields(STR("Plain"), STR("words"), &it);
    EXPECT_EQ(it.fields.len, 2U);
    EXPECT_EQ(it.styled_fields.len, 0U);
    fzt_item_drop(&it);
}

// ---- folders.rs

TEST(a_programs_lines_are_rows) {
    struct fzta_rows rows = {0};
    fzta_rows_from_text(STR("one\r\n\ntwo\tthe second\tfocus 2\nthree\t\tfolder:windows\n"), &rows);
    EXPECT_EQ(rows.len, 3U);
    EXPECT_STR_EQ(buf_str(&rows.items[0].name), STR("one"));
    EXPECT_EQ(rows.items[0].action.len, 0U);
    EXPECT_STR_EQ(buf_str(&rows.items[1].description), STR("the second"));
    EXPECT_STR_EQ(buf_str(&rows.items[1].action), STR("focus 2"));
    EXPECT_STR_EQ(buf_str(&rows.items[2].action), STR("folder:windows"));
    fzta_rows_drop(&rows);
}

TEST(a_builtin_that_lists_nothing_cant_fill_a_folder) {
    struct fzta_rows rows = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_folder_rows(STR("fnlock"), &rows, &err), status_failed);
    struct buf text = FZTA_BUF;
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("fnlock doesn't list anything, so it can't fill a folder"));
    buf_drop(&text);
    fzta_cause_drop(&err);
    fzta_rows_drop(&rows);
}

TEST(command_folders_are_found_by_their_path) {
    struct fzta_folders f;
    fzta_folders_init(&f);
    struct fzt_items items = {0};
    struct fzt_item *tools = fzt_items_push(&items);
    *tools = item_of(STR("Tools"), STR(""), STR(""));
    struct fzt_item *win = fzt_items_push(&items);
    *win = item_of(STR("Open"), STR("command"), STR("folder:windows"));
    win->parent_idx = 0;
    fzta_folders_reset(&f, &items);
    EXPECT_EQ(items.items[1].has_children, true);
    EXPECT_EQ(items.items[0].has_children, false);
    struct buf path = FZTA_BUF;
    fzta_item_path(&items, 1, &path);
    EXPECT_STR_EQ(buf_str(&path), fzt_is_windows() ? STR("Tools\\Open") : STR("Tools/Open"));
    EXPECT_EQ(f.provider.is_volatile(f.provider.self, buf_str(&path)), true);
    EXPECT_EQ(f.provider.is_volatile(f.provider.self, STR("Tools")), false);
    struct fzt_strings searched = {0};
    f.provider.searched_folders(f.provider.self, &searched);
    EXPECT_EQ(searched.len, 1U);
    fzt_strings_drop(&searched);
    // --open names a folder, or the command behind one.
    struct fzt_strings want = {0};
    struct fzt_strings got = {0};
    fzt_strings_push(&want, STR("Tools"));
    fzt_strings_push(&want, STR("windows"));
    fzta_folders_open(&f, &want, &got);
    EXPECT_EQ(got.len, 2U);
    EXPECT_STR_EQ(buf_str(&got.items[1]), STR("Open"));
    fzt_strings_drop(&got);
    fzt_strings_drop(&want);
    buf_drop(&path);
    fzt_items_drop(&items);
    fzta_folders_drop(&f);
}

// ---- menu.rs

TEST(menu_arguments_are_read_as_the_rust_read_them) {
    str args[] = {STR("--popup"), STR("--tab"), STR("@3"), STR("--client"), STR("c1"), STR("--open"),
                  STR("tmux/Tabs"), STR("--title")};
    struct fzta_menu_options o = fzta_parse_menu_args(args, 8);
    EXPECT_EQ(o.popup, true);
    EXPECT_EQ(o.run_all, false);
    EXPECT_STR_EQ(o.tab, STR("@3"));
    EXPECT_STR_EQ(o.client, STR("c1"));
    EXPECT_STR_EQ(o.title, STR("What would you like to do?"));
    EXPECT_STR_EQ(o.header, STR("Name\tDescription"));
    EXPECT_EQ(fzta_closed_code(&o), 130);
    o.run_all = true;
    EXPECT_EQ(fzta_closed_code(&o), 0);
    struct fzt_strings start = {0};
    fzta_start_folder(o.open, &start);
    EXPECT_EQ(start.len, 2U);
    EXPECT_STR_EQ(buf_str(&start.items[1]), STR("Tabs"));
    fzt_strings_drop(&start);
    fzta_start_folder(STR(""), &start);
    EXPECT_EQ(start.len, 0U);
}

TEST(a_menu_without_a_cache_is_its_header_and_the_palette) {
    struct fzta_folders f;
    fzta_folders_init(&f);
    struct fzt_strings rows = {0};
    fzt_strings_push(&rows, STR("0\tTabs\t\t\tt1"));
    struct fzt_items items = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_load_menu(STR("Z:/no/such/menu-cache.yaml"), STR("Name\tDescription"), &rows, &f, &items, &err),
              status_ok);
    EXPECT_EQ(items.len, 3U);
    EXPECT_EQ(items.items[0].depth, -1);
    EXPECT_EQ(items.items[0].fields.len, 2U);
    EXPECT_STR_EQ(fzt_item_name(&items.items[1]), STR("tmux"));
    fzt_items_drop(&items);
    fzt_strings_drop(&rows);
    fzta_folders_drop(&f);
}

TEST(the_menu_config_is_the_rusts) {
    struct fzta_folders f;
    fzta_folders_init(&f);
    struct fzta_menu_options o = fzta_parse_menu_args(nullptr, 0);
    struct fzt_config cfg;
    fzta_menu_config(&o, STR("Z:/no/such/folder"), &f, &cfg);
    EXPECT_EQ(cfg.border, true);
    EXPECT_EQ(cfg.tiered, true);
    EXPECT_EQ(cfg.depth_penalty, 5);
    EXPECT_EQ(cfg.header_lines, 1U);
    EXPECT_EQ(cfg.nth.len, 1U);
    EXPECT_EQ(cfg.initial_menu_version, 0);
    EXPECT_EQ(cfg.frontend_commands.len, 3U);
    EXPECT_STR_EQ(buf_str(&cfg.frontend_commands.items[2].action), STR("toggle-states"));
    EXPECT_STR_EQ(buf_str(&cfg.frontend_name), STR("automate"));
    EXPECT_EQ(cfg.provider == &f.provider, true);
    fzt_config_drop(&cfg);
    fzta_folders_drop(&f);
}

// ---- popup.rs: the world's requests

TEST(a_takeover_opens_after_the_tab_for_its_client) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("notepad.exe a.txt"), &s, &err), status_ok);
    buf_put(&s.dir, STR("D:/repos"));
    struct fzta_tab_request r;
    EXPECT_EQ(fzta_takeover_request(STR("@7"), STR("client-1"), &s, &r, &err), status_ok);
    EXPECT_EQ(r.req.after, true);
    EXPECT_EQ(r.req.detached, true);
    EXPECT_EQ(r.req.has_app, false);
    EXPECT_EQ(lang_target_get_tab(r.req.target)->id, 7U);
    EXPECT_STR_EQ(lang_target_get_client(r.req.background_for)->name, STR("client-1"));
    EXPECT_EQ(r.req.program->argv.len, 2U);
    EXPECT_STR_EQ(r.req.program->argv.items[1], STR("a.txt"));
    EXPECT_STR_EQ(r.req.program->working_directory, STR("D:/repos"));
    EXPECT_EQ(r.req.program->keep, lang_keep_failed);
    EXPECT_EQ(r.req.options.len, 0U);
    // An outsider's program keeps a terminal: it isn't the world's to run in a native pane.
    EXPECT_EQ(r.req.native, false);
    fzta_tab_request_drop(&r);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

// A built-in's takeover is the role's words, started natively (-N): sessions refuses the world's
// file on a pseudo-console (ORD-1049, ORD-1050).
TEST(a_builtins_takeover_is_a_native_pane) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("resume-claude abc"), &s, &err), status_ok);
    struct fzta_tab_request r;
    EXPECT_EQ(fzta_takeover_request(STR("@7"), STR("client-1"), &s, &r, &err), status_ok);
    EXPECT_EQ(r.req.native, true);
    CHECK_EQ(r.req.program->argv.len, 4U);
    EXPECT_STR_EQ(r.req.program->argv.items[1], STR(FZTA_ROLE));
    EXPECT_STR_EQ(r.req.program->argv.items[2], STR("resume-claude"));
    fzta_tab_request_drop(&r);
    struct fzta_respawn_request p;
    EXPECT_EQ(fzta_respawn_pick_request(3, STR("D:/x"), &s, &p, &err), status_ok);
    EXPECT_EQ(lang_request_get_pane_respawn(&p.batch.requests.items[0])->native, true);
    fzta_respawn_request_drop(&p);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

TEST(a_takeover_needs_the_tab_and_the_client) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("notepad.exe"), &s, &err), status_ok);
    struct fzta_tab_request r;
    struct buf text = FZTA_BUF;
    EXPECT_EQ(fzta_takeover_request(STR("@7"), STR(""), &s, &r, &err), status_failed);
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("the world didn't say which tab the menu is over"));
    fzta_tab_request_drop(&r);
    fzta_cause_drop(&err);
    buf_clear(&text);
    EXPECT_EQ(fzta_takeover_request(STR("7"), STR("c"), &s, &r, &err), status_failed);
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("not a tab: \"7\""));
    fzta_tab_request_drop(&r);
    buf_drop(&text);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

TEST(a_system_app_opens_its_one_tab_in_the_system_session) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("system:notes notes.exe"), &s, &err), status_ok);
    struct fzta_tab_request r;
    EXPECT_EQ(fzta_takeover_request(STR("@1"), STR("c"), &s, &r, &err), status_ok);
    EXPECT_EQ(r.req.has_app, true);
    EXPECT_STR_EQ(r.req.app, STR("notes"));
    EXPECT_EQ(r.req.after, false);
    EXPECT_STR_EQ(*lang_target_get_session_named(r.req.target), STR("system"));
    EXPECT_EQ(r.req.program->keep, lang_keep_relaunch);
    EXPECT_EQ(r.req.program->argv.len, 1U);
    fzta_tab_request_drop(&r);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

TEST(a_pick_becomes_the_pane_by_one_respawn) {
    struct fzta_step s = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_resolve(STR("notepad.exe a.txt"), &s, &err), status_ok);
    struct fzta_respawn_request r;
    EXPECT_EQ(fzta_respawn_pick_request(3, STR("D:/x"), &s, &r, &err), status_ok);
    EXPECT_EQ(r.batch.requests.len, 1U);
    const struct lang_pane_respawn *p = lang_request_get_pane_respawn(&r.batch.requests.items[0]);
    EXPECT_EQ(p != nullptr, true);
    EXPECT_EQ(p->kill, true);
    EXPECT_EQ(lang_target_get_pane(p->target)->id, 3U);
    EXPECT_EQ(p->program->argv.len, 2U);
    EXPECT_STR_EQ(p->program->working_directory, STR("D:/x"));
    EXPECT_EQ(p->program->keep, lang_keep_none);
    EXPECT_EQ(p->native, false);
    fzta_respawn_request_drop(&r);
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
}

TEST(the_pick_line_is_the_action_or_what_the_picker_printed) {
    struct fzt_terminal_pick p = {0};
    struct buf line = FZTA_BUF;
    fzt_set(&p.kind, STR("select"));
    p.has_item = true;
    p.item = item_of(STR("Git"), STR("command"), STR("gitprune"));
    fzta_pick_line(&p, &line);
    EXPECT_STR_EQ(buf_str(&line), STR("gitprune"));
    buf_clear(&line);
    fzt_set(&p.kind, STR("input"));
    fzt_set(&p.item.input, STR("words"));
    fzt_set(&p.text, STR("x y"));
    fzta_pick_line(&p, &line);
    EXPECT_STR_EQ(buf_str(&line), STR("gitprune 'x y'"));
    buf_clear(&line);
    fzt_set(&p.kind, STR("command"));
    fzt_set(&p.output, STR("synced"));
    fzta_pick_line(&p, &line);
    EXPECT_STR_EQ(buf_str(&line), STR("synced"));
    buf_drop(&line);
    fzt_terminal_pick_drop(&p);
}

// ---- popup.rs: overruns and the last output

TEST(overruns_are_kept_sorted_compact_and_true) {
    struct fzt_strings paths = {0};
    fzt_strings_push(&paths, STR("b"));
    fzt_strings_push(&paths, STR("a\"\n"));
    struct buf out = FZTA_BUF;
    fzta_write_overruns(&paths, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("{\"a\\\"\\n\":true,\"b\":true}"));
    struct fzt_strings read = {0};
    fzta_read_overruns(buf_str(&out), &read);
    EXPECT_EQ(read.len, 2U);
    EXPECT_EQ(fzt_strings_has(&read, STR("a\"\n")), true);
    fzt_strings_drop(&read);
    fzta_read_overruns(STR("{\"x\":true,\"y\":false}"), &read);
    EXPECT_EQ(read.len, 1U);
    fzt_strings_drop(&read);
    // serde read a map of booleans or nothing.
    fzta_read_overruns(STR("{\"x\":true,\"y\":1}"), &read);
    EXPECT_EQ(read.len, 0U);
    fzta_read_overruns(STR("[true]"), &read);
    EXPECT_EQ(read.len, 0U);
    buf_drop(&out);
    fzt_strings_drop(&paths);
}

TEST(times_are_go_rfc3339) {
    struct buf out = FZTA_BUF;
    fzta_rfc3339(0, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("1970-01-01T00:00:00Z"));
    buf_clear(&out);
    fzta_rfc3339(1700000000, -8 * 3600, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("2023-11-14T14:13:20-08:00"));
    buf_clear(&out);
    fzta_rfc3339(1700000000, 19800, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("2023-11-15T03:43:20+05:30"));
    buf_clear(&out);
    fzta_rfc3339(-1, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("1969-12-31T23:59:59Z"));
    buf_drop(&out);
}
