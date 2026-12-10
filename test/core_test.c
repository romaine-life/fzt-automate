// The core's tests, new with the port: tool:<name>'s clear failure, the
// failures' words, the action's arguments, the menu service's answers and the cache's YAML, Go's
// times, and the built-ins' table, so the sanitizers and the allocator's leak list run over them.
#include "../src/fzta.h"

#include <ammon_test.h>
#include <platform.h>

// ---- tools.rs

TEST(tool_path_fails_clearly) {
    struct buf out = FZTA_BUF;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_tool_path(STR("fzt-picker"), STR(""), &out, &err), status_failed);
    EXPECT_EQ(out.len, 0U);
    struct buf screen = FZTA_BUF;
    fzta_on_screen(&err, &screen);
    EXPECT_CONTAINS(buf_str(&screen), "tool:fzt-picker: finding an installed tool isn't ported to C");
    buf_drop(&screen);
    buf_drop(&out);
    fzta_cause_drop(&err);
}

// ---- said.rs

TEST(on_screen_joins_what_each_failure_says) {
    struct fzta_cause c = {0};
    fzta_detail(&c, STR("dial tcp: refused"));
    fzta_fail(&c, STR("can't reach the menu service"));
    fzta_fail(&c, STR("the menu didn't sync"));
    struct buf s = FZTA_BUF;
    fzta_on_screen(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("the menu didn't sync: can't reach the menu service (more in fzt-automate.log)"));
    buf_clear(&s);
    fzta_cause_text(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("the menu didn't sync: can't reach the menu service: dial tcp: refused"));
    buf_drop(&s);
    fzta_cause_drop(&c);
}

TEST(on_screen_stops_at_a_told_failure_and_drops_repeats) {
    struct fzta_cause c = {0};
    fzta_detail(&c, STR("under"));
    fzta_told(&c, STR("the whole account"));
    fzta_fail(&c, STR("lights"));
    fzta_fail(&c, STR("lights"));
    struct buf s = FZTA_BUF;
    fzta_on_screen(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("lights: the whole account"));
    buf_drop(&s);
    fzta_cause_drop(&c);
}

TEST(on_screen_with_no_failure_points_to_the_log) {
    struct fzta_cause c = {0};
    fzta_detail(&c, STR("os error 5"));
    struct buf s = FZTA_BUF;
    fzta_on_screen(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("something failed (more in fzt-automate.log)"));
    EXPECT_EQ(fzta_has_failure(&c), false);
    fzta_said_or(&c, STR("it failed"));
    EXPECT_EQ(fzta_has_failure(&c), true);
    buf_drop(&s);
    fzta_cause_drop(&c);
}

TEST(a_failure_alone_points_nowhere) {
    struct fzta_cause c = {0};
    fzta_failf(&c, "a %c quote is never closed", '\'');
    struct buf s = FZTA_BUF;
    fzta_on_screen(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("a ' quote is never closed"));
    buf_drop(&s);
    fzta_cause_drop(&c);
}

TEST(answered_says_what_a_status_means) {
    struct fzta_cause c = {0};
    fzta_answered(&c, STR("Hubitat"), 503, STR("  busy\n"));
    struct buf s = FZTA_BUF;
    fzta_cause_text(&c, &s);
    EXPECT_STR_EQ(buf_str(&s),
                  STR("Hubitat is down or restarting; try again in a minute: HTTP 503 Service Unavailable: busy"));
    buf_drop(&s);
    fzta_cause_drop(&c);
    fzta_answered(&c, STR("Forgejo"), 404, STR(""));
    s = FZTA_BUF;
    fzta_cause_text(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("Forgejo doesn't have it: HTTP 404 Not Found"));
    buf_drop(&s);
    fzta_cause_drop(&c);
}

TEST(masked_cuts_on_a_character) {
    struct buf s = FZTA_BUF;
    fzta_masked(STR("ab\xc3\xa9z"), 3, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("ab [truncated]"));
    buf_clear(&s);
    fzta_masked(STR("short"), 16, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("short"));
    buf_drop(&s);
}

TEST(the_menu_s_words_are_its_own_failures) {
    struct fzta_cause c = {0};
    fzta_menu_answered(&c, 409);
    fzta_menu_fail(&c, STR("the menu wasn't saved"));
    struct buf s = FZTA_BUF;
    fzta_menu_report(STR("menu save"), &c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("the menu wasn't saved: the menu changed elsewhere; sync first"));
    buf_clear(&s);
    // said.rs's screen sees no failure of its own in the menu's.
    fzta_fail(&c, STR("the menu didn't sync"));
    fzta_on_screen(&c, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("the menu didn't sync (more in fzt-automate.log)"));
    buf_drop(&s);
    fzta_cause_drop(&c);
    struct fzta_cause none = {0};
    s = FZTA_BUF;
    fzta_menu_report(STR("menu sync"), &none, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("menu sync failed"));
    buf_drop(&s);
}

// ---- args.rs

static void split(const char *line, struct fzt_strings *out, enum status want) {
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_split_args(str_from(line), out, &err), want);
    fzta_cause_drop(&err);
}

TEST(split_args_reads_quotes_with_no_shell) {
    struct fzt_strings a = {0};
    split("lights  off\t30", &a, status_ok);
    EXPECT_EQ(a.len, 3U);
    EXPECT_STR_EQ(buf_str(&a.items[2]), STR("30"));
    fzt_strings_drop(&a);
    a = (struct fzt_strings){0};
    split("code 'C:\\Program Files\\x' \"it\"\"s\" '' 'a''b'", &a, status_ok);
    EXPECT_EQ(a.len, 5U);
    EXPECT_STR_EQ(buf_str(&a.items[1]), STR("C:\\Program Files\\x"));
    EXPECT_STR_EQ(buf_str(&a.items[2]), STR("it\"s"));
    EXPECT_STR_EQ(buf_str(&a.items[3]), STR(""));
    EXPECT_STR_EQ(buf_str(&a.items[4]), STR("a'b"));
    struct buf joined = FZTA_BUF;
    fzta_join_args(&a, &joined);
    EXPECT_STR_EQ(buf_str(&joined), STR("code 'C:\\Program Files\\x' 'it\"s' '' 'a''b'"));
    buf_drop(&joined);
    fzt_strings_drop(&a);
    a = (struct fzt_strings){0};
    split("echo \"open", &a, status_failed);
    fzt_strings_drop(&a);
}

static void upper_lookup(void *ctx, str name, struct buf *out) {
    (void)ctx;
    buf_put(out, STR("<"));
    buf_put(out, name);
    buf_put(out, STR(">"));
}

TEST(expand_braces_replaces_each_name) {
    struct buf s = FZTA_BUF;
    fzta_expand_braces(STR("a${X}b${}c${unclosed"), upper_lookup, nullptr, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("a<X>b<>c${unclosed"));
    buf_drop(&s);
}

TEST(a_name_off_the_world_s_list_is_not_set) {
    struct buf s = FZTA_BUF;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_expand_arg(STR("${FZTA_NOT_A_WORLD_NAME}/${ALSO_NOT}"), &s, &err), status_failed);
    struct buf screen = FZTA_BUF;
    fzta_on_screen(&err, &screen);
    EXPECT_STR_EQ(buf_str(&screen), STR("FZTA_NOT_A_WORLD_NAME, ALSO_NOT is not set"));
    buf_drop(&screen);
    fzta_cause_drop(&err);
    EXPECT_EQ(fzta_expand_arg(STR("plain"), &s, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&s), STR("plain"));
    buf_drop(&s);
}

// ---- roles.rs

TEST(tool_role_reads_a_reference) {
    struct buf role = FZTA_BUF;
    // A process the launcher didn't start knows no world names.
    EXPECT_EQ(fzta_tool_role(STR("sessions"), &role), false);
    EXPECT_STR_EQ(buf_str(&role), STR("sessions"));
    EXPECT_EQ(fzta_tool_role(STR("ordos/Sessions.EXE"), &role), false);
    EXPECT_STR_EQ(buf_str(&role), STR("Sessions"));
    EXPECT_EQ(fzta_tool_role(STR("x/readme.md"), &role), false);
    EXPECT_STR_EQ(buf_str(&role), STR(""));
    buf_drop(&role);
}

TEST(first_argument_follows_the_program) {
    struct buf s = FZTA_BUF;
    fzta_first_argument(STR("\"C:\\ix\\ix.exe\" sessions -x"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("sessions"));
    buf_clear(&s);
    fzta_first_argument(STR("  ix.exe\t\"fzt\""), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("fzt"));
    buf_clear(&s);
    fzta_first_argument(STR("ix.exe"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR(""));
    buf_drop(&s);
}

// ---- frontend/sync.rs

TEST(read_answer_reads_as_go_fills_its_struct) {
    struct fzta_fetched f;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_read_answer(STR("{\"Tree\":[{\"name\":\"a\"}],\"version\":7,\"updatedAt\":\"2026-01-02T03:04:05Z\"}"),
                               &f, &err),
              status_ok);
    EXPECT_STR_EQ(buf_str(&f.tree), STR("[{\"name\":\"a\"}]"));
    EXPECT_EQ(f.version, 7);
    EXPECT_STR_EQ(buf_str(&f.updated_at), STR("2026-01-02T03:04:05Z"));
    fzta_fetched_drop(&f);
    EXPECT_EQ(fzta_read_answer(STR("null"), &f, &err), status_ok);
    EXPECT_EQ(f.version, 0);
    EXPECT_EQ(f.tree.len, 0U);
    fzta_fetched_drop(&f);
    EXPECT_EQ(fzta_read_answer(STR("{\"version\":1.5}"), &f, &err), status_failed);
    struct buf s = FZTA_BUF;
    fzta_cause_text(&err, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("json: cannot unmarshal number 1.5 into Go struct field .version of type int"));
    fzta_cause_drop(&err);
    buf_clear(&s);
    EXPECT_EQ(fzta_read_answer(STR("{\"tree\":{}}"), &f, &err), status_failed);
    fzta_cause_text(&err, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("json: cannot unmarshal object into Go struct field .tree of type []interface {}"));
    fzta_cause_drop(&err);
    buf_clear(&s);
    EXPECT_EQ(fzta_read_answer(STR("[]"), &f, &err), status_failed);
    fzta_cause_text(&err, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("json: cannot unmarshal array into Go value"));
    fzta_cause_drop(&err);
    buf_drop(&s);
}

TEST(save_body_sorts_keys_and_writes_none_as_null) {
    struct buf s = FZTA_BUF;
    fzta_save_body(STR("[{\"name\":\"x\",\"children\":[{\"z\":1,\"a\":\"\\u00e9\"}],\"action\":\"a\"}]"), 3, &s);
    EXPECT_STR_EQ(buf_str(&s),
                  STR("{\"baseVersion\":3,\"tree\":[{\"action\":\"a\",\"children\":[{\"a\":\"\xc3\xa9\",\"z\":1}],\"name\":\"x\"}]}"));
    buf_clear(&s);
    fzta_save_body(STR("[]"), 0, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("{\"baseVersion\":0,\"tree\":null}"));
    buf_drop(&s);
}

// ---- A work machine's menu (workmachine.rs)

TEST(a_work_machines_tree_file_is_written_as_go_does) {
    struct buf s = FZTA_BUF;
    fzta_work_file(3, STR("2026-01-02T03:04:05.006Z"),
                   STR("[{\"name\":\"a\xe2\x80\xa8" "b\xe2\x80\xa9\",\"items\":[],\"x\":{\"b\":1,\"a\":\"<&>\"}}]"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("{\n"
                                   "  \"version\": 3,\n"
                                   "  \"updatedAt\": \"2026-01-02T03:04:05.006Z\",\n"
                                   "  \"tree\": [\n"
                                   "    {\n"
                                   "      \"items\": [],\n"
                                   "      \"name\": \"a\\u2028b\\u2029\",\n"
                                   "      \"x\": {\n"
                                   "        \"a\": \"<&>\",\n"
                                   "        \"b\": 1\n"
                                   "      }\n"
                                   "    }\n"
                                   "  ]\n"
                                   "}\n"));
    buf_clear(&s);
    fzta_work_file(0, STR(""), STR(""), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("{\n  \"version\": 0,\n  \"updatedAt\": \"\",\n  \"tree\": null\n}\n"));
    buf_drop(&s);
}

TEST(a_work_machine_is_named_by_profile_num_off_windows) {
    struct buf had = FZTA_BUF;
    bool was = platform_env(platform_env_profile_num, &had);
    struct buf tree = FZTA_BUF;
    platform_env_set(platform_env_profile_num, STR(" 3 "));
    EXPECT_EQ(fzta_work_machine_tree(&tree), !fzt_is_windows());
    EXPECT_STR_EQ(buf_str(&tree), fzt_is_windows() ? STR("") : STR("trees/profile-3-menu.json"));
    buf_clear(&tree);
    platform_env_set(platform_env_profile_num, STR(""));
    EXPECT(!fzta_work_machine_tree(&tree));
    if (was) platform_env_set(platform_env_profile_num, buf_str(&had));
    else platform_env_remove(platform_env_profile_num);
    buf_drop(&tree);
    buf_drop(&had);
}

// git in dir, which must exit well.
static void work_git_ok(str dir, const str *args, size_t n) {
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    EXPECT_EQ(fzta_git(dir, args, n, nullptr, 0, STR(""), &ran, &why), status_ok);
    if (!fzta_exited_well(&ran.exit)) printf("git %.*s: %.*s\n", (int)args[0].len, args[0].ptr, (int)ran.output.len,
                                             ran.output.ptr);
    EXPECT(fzta_exited_well(&ran.exit));
    buf_drop(&ran.output);
}

// The sync and save against a bare repo in the temp folder standing in for GitHub's copy: the
// fetch clones the store, a save pushes the next version, and a save from a stale base is refused.
// Only git runs, on this PC, so it runs in session 0 too.
TEST(a_work_machines_menu_round_trips_through_git) {
    struct fzta_ran probe = {.output = FZTA_BUF};
    struct error no_git;
    const str version[] = {STR("--version")};
    if (fzta_git(STR("."), version, 1, nullptr, 0, STR(""), &probe, &no_git) != status_ok) {
        buf_drop(&probe.output);
        printf("(no git here: left out) ");
        return;
    }
    buf_drop(&probe.output);
    struct buf base = FZTA_BUF;
    struct buf dir = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    platform_temp_dir(&base);
    buf_format(&leaf, "fzta-work-%u", (unsigned)platform_process_id());
    platform_path_join(&dir, buf_str(&base), buf_str(&leaf));
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    (void)platform_dir_create_all(buf_str(&dir), &why);
    struct buf remote = FZTA_BUF;
    struct buf seed = FZTA_BUF;
    struct buf cache = FZTA_BUF;
    struct buf store = FZTA_BUF;
    struct buf file = FZTA_BUF;
    platform_path_join(&remote, buf_str(&dir), STR("remote.git"));
    platform_path_join(&seed, buf_str(&dir), STR("seed"));
    platform_path_join(&cache, buf_str(&dir), STR("cache"));
    platform_path_join(&store, buf_str(&cache), STR("store"));
    platform_path_join(&file, buf_str(&seed), STR("trees/profile-3-menu.json"));
    const str init_bare[] = {STR("init"), STR("-q"), STR("--bare"), STR("-b"), STR("main"), buf_str(&remote)};
    work_git_ok(buf_str(&dir), init_bare, 6);
    const str init_seed[] = {STR("init"), STR("-q"), STR("-b"), STR("main"), buf_str(&seed)};
    work_git_ok(buf_str(&dir), init_seed, 5);
    (void)platform_dir_create_all(platform_path_parent(buf_str(&file)), &why);
    EXPECT_EQ(platform_file_write(buf_str(&file),
                                  STR("{\"version\":1,\"updatedAt\":\"2026-01-02T03:04:05.000Z\","
                                      "\"tree\":[{\"name\":\"a\"}]}\n"),
                                  &why),
              status_ok);
    const str add[] = {STR("add"), STR("-A")};
    work_git_ok(buf_str(&seed), add, 2);
    const str commit[] = {STR("-c"), STR("user.name=t"), STR("-c"), STR("user.email=t@t"), STR("-c"),
                          STR("commit.gpgsign=false"), STR("commit"), STR("-q"), STR("-m"), STR("v1")};
    work_git_ok(buf_str(&seed), commit, 10);
    const str push[] = {STR("push"), STR("-q"), buf_str(&remote), STR("main")};
    work_git_ok(buf_str(&seed), push, 4);

    str tree = STR("trees/profile-3-menu.json");
    struct fzta_cause err = {0};
    struct fzta_fetched f;
    EXPECT_EQ(fzta_fetch_work(buf_str(&remote), buf_str(&store), tree, &f, &err), status_ok);
    EXPECT_EQ(f.version, 1);
    EXPECT_STR_EQ(buf_str(&f.updated_at), STR("2026-01-02T03:04:05.000Z"));
    EXPECT_STR_EQ(buf_str(&f.tree), STR("[{\"name\":\"a\"}]"));
    fzta_fetched_drop(&f);
    fzta_cause_drop(&err);

    int64_t saved = 0;
    err = (struct fzta_cause){0};
    EXPECT_EQ(fzta_save_work(buf_str(&remote), buf_str(&store), tree, STR("[{\"name\":\"b\"}]"), 1, &saved, &err),
              status_ok);
    EXPECT_EQ(saved, 2);
    fzta_cause_drop(&err);
    err = (struct fzta_cause){0};
    EXPECT_EQ(fzta_fetch_work(buf_str(&remote), buf_str(&store), tree, &f, &err), status_ok);
    EXPECT_EQ(f.version, 2);
    EXPECT_STR_EQ(buf_str(&f.tree), STR("[{\"name\":\"b\"}]"));
    fzta_fetched_drop(&f);
    fzta_cause_drop(&err);

    err = (struct fzta_cause){0};
    EXPECT_EQ(fzta_save_work(buf_str(&remote), buf_str(&store), tree, STR("[]"), 1, &saved, &err), status_failed);
    struct buf text = FZTA_BUF;
    fzta_cause_text(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("conflict — sync first"));
    buf_drop(&text);
    fzta_cause_drop(&err);

    (void)platform_dir_remove_all(buf_str(&dir), &why);
    // The process door's records, given back as the world's end does.
    platform_outsider_starts_finish();
#ifdef _WIN32
    // Windows' job objects, which name each process started.
    platform_jobs_finish();
#endif
    buf_drop(&file);
    buf_drop(&store);
    buf_drop(&cache);
    buf_drop(&seed);
    buf_drop(&remote);
    buf_drop(&leaf);
    buf_drop(&dir);
    buf_drop(&base);
}

TEST(menu_to_yaml_writes_the_loader_s_fields) {
    struct buf s = FZTA_BUF;
    fzta_menu_to_yaml(STR("[{\"name\":\"Lights \\\"off\\\"\",\"description\":\"d\",\"other\":1,\"quick\":true,"
                          "\"hidden\":false,\"input\":\"how long\",\"tags\":[\"a\",2,\"b\"],"
                          "\"children\":[{\"name\":\"in\\tside\",\"action\":\"x\"}]},"
                          "{\"name\":\"empty\",\"children\":[1]},\"skipped\"]"),
                      &s);
    EXPECT_STR_EQ(buf_str(&s), STR("- name: \"Lights \\\"off\\\"\"\n"
                                   "  description: \"d\"\n"
                                   "  quick: true\n"
                                   "  input: \"how long\"\n"
                                   "  tags:\n"
                                   "    - \"a\"\n"
                                   "    - \"b\"\n"
                                   "  children:\n"
                                   "    - name: \"in\\tside\"\n"
                                   "      action: \"x\"\n"
                                   "- name: \"empty\"\n"
                                   "  children: []\n"));
    buf_clear(&s);
    fzta_menu_to_yaml(STR(""), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("[]\n"));
    buf_drop(&s);
}

TEST(rfc3339_reads_go_s_nano_layout) {
    int64_t t = 0;
    int32_t ns = 0;
    EXPECT_EQ(fzta_parse_rfc3339(STR("1970-01-01T00:00:01Z"), &t, &ns), true);
    EXPECT_EQ(t, 1);
    EXPECT_EQ(ns, 0);
    EXPECT_EQ(fzta_parse_rfc3339(STR("2026-12-09T16:10:20.5-08:00"), &t, &ns), true);
    EXPECT_EQ(t, 1796861420);
    EXPECT_EQ(ns, 500000000);
    EXPECT_EQ(fzta_parse_rfc3339(STR("2026-02-30T00:00:00Z"), &t, &ns), false);
    EXPECT_EQ(fzta_parse_rfc3339(STR("yesterday"), &t, &ns), false);
}

TEST(newer_than_cache_compares_with_the_file) {
    struct buf dir = FZTA_BUF;
    struct buf base = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    platform_temp_dir(&base);
    buf_format(&leaf, "fzta-test-%u", (unsigned)platform_process_id());
    platform_path_join(&dir, buf_str(&base), buf_str(&leaf));
    buf_drop(&base);
    struct error why;
    EXPECT_EQ(platform_dir_create_all(buf_str(&dir), &why), status_ok);
    struct fzta_cause err = {0};
    bool newer = true;
    EXPECT_EQ(fzta_menu_newer_than_cache(buf_str(&dir), STR(""), &newer, &err), status_ok);
    EXPECT_EQ(newer, false);
    // No cache is stale.
    EXPECT_EQ(fzta_menu_newer_than_cache(buf_str(&dir), STR("2000-01-01T00:00:00Z"), &newer, &err), status_ok);
    EXPECT_EQ(newer, true);
    struct buf cache = FZTA_BUF;
    platform_path_join(&cache, buf_str(&dir), STR(FZTA_MENU_CACHE_FILE));
    EXPECT_EQ(platform_file_write(buf_str(&cache), STR("[]\n"), &why), status_ok);
    EXPECT_EQ(fzta_menu_newer_than_cache(buf_str(&dir), STR("2000-01-01T00:00:00Z"), &newer, &err), status_ok);
    EXPECT_EQ(newer, false);
    EXPECT_EQ(fzta_menu_newer_than_cache(buf_str(&dir), STR("3000-01-01T00:00:00Z"), &newer, &err), status_ok);
    EXPECT_EQ(newer, true);
    EXPECT_EQ(fzta_menu_newer_than_cache(buf_str(&dir), STR("soon"), &newer, &err), status_failed);
    struct buf s = FZTA_BUF;
    fzta_menu_said(&err, STR("x"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("couldn't check for a newer menu: the menu service's answer was unreadable"));
    buf_drop(&s);
    fzta_cause_drop(&err);
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&cache);
    buf_drop(&leaf);
    buf_drop(&dir);
}

TEST(go_duration_reads_as_go_writes_it) {
    struct buf s = FZTA_BUF;
    fzta_go_duration(0, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("0s"));
    buf_clear(&s);
    fzta_go_duration(59LL * 60 * 1000000000, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("59m0s"));
    buf_clear(&s);
    fzta_go_duration(-(2LL * 3600 + 60) * 1000000000, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("-2h1m0s"));
    buf_clear(&s);
    fzta_go_duration(1500000, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("1.5ms"));
    buf_drop(&s);
}

// ---- builtins.rs and lib.rs

TEST(the_built_ins_are_in_name_order_and_listed) {
    struct buf list = FZTA_BUF;
    fzta_builtin_list(&list);
    EXPECT_CONTAINS(buf_str(&list), "  claude-search [words]                    search every past Claude session");
    EXPECT_CONTAINS(buf_str(&list), "  explore                                  pick a folder, then open it in Explorer\n");
    buf_drop(&list);
    EXPECT_EQ(fzta_builtin_find(STR("show")) != nullptr, true);
    EXPECT_EQ(fzta_builtin_bare(STR("show")) == nullptr, true);
    EXPECT_EQ(fzta_builtin_bare(STR("reboot")) != nullptr, true);
    EXPECT_EQ(fzta_builtin_find(STR("nope")) == nullptr, true);
}

TEST(command_name_drops_the_folder_and_exe) {
    struct buf s = FZTA_BUF;
    fzta_command_name(STR("C:\\ix\\Lights.EXE"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("lights"));
    buf_clear(&s);
    fzta_command_name(STR("/usr/bin/reboot"), &s);
    EXPECT_STR_EQ(buf_str(&s), STR("reboot"));
    buf_drop(&s);
}
