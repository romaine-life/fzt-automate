// The agent launchers', repo picker's, workspace's and claude-search's tests: what they read from
// files and answers, and what they write and show. Nothing here starts a program, reaches a
// service or opens the picker.
#include "../src/fzta.h"

#include <ammon_test.h>
#include <platform.h>

// A fresh folder of the temp folder's for a test, named by it and this process.
static void temp_folder(const char *name, struct buf *out) {
    struct buf base = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    platform_temp_dir(&base);
    buf_format(&leaf, "fzta-%s-%u", name, (unsigned)platform_process_id());
    platform_path_join(out, buf_str(&base), buf_str(&leaf));
    struct error why;
    (void)platform_dir_remove_all(buf_str(out), &why);
    (void)platform_dir_create_all(buf_str(out), &why);
    buf_drop(&leaf);
    buf_drop(&base);
}

static void write_in(str dir, const char *name, str text) {
    struct buf p = FZTA_BUF;
    platform_path_join(&p, dir, str_from(name));
    struct error why;
    (void)platform_dir_create_all(platform_path_parent(buf_str(&p)), &why);
    (void)platform_file_write(buf_str(&p), text, &why);
    buf_drop(&p);
}

static yyjson_doc *json(const char *text) { return fzta_json_read(str_from(text), nullptr); }

static void said_of(struct fzta_cause *err, struct buf *out) {
    buf_clear(out);
    fzta_cause_text(err, out);
    fzta_cause_drop(err);
}

// ---- Text

TEST(one_line_joins_words_and_cuts_at_width) {
    struct buf out = FZTA_BUF;
    fzta_one_line(STR("  a\n b\tc  "), 40, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a b c"));
    buf_clear(&out);
    fzta_one_line(STR("a  b c"), 3, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a b"));
    buf_clear(&out);
    fzta_one_line(STR("h\xC3\xA9llo w\xC3\xB6rld"), 7, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("h\xC3\xA9llo w"));
    buf_drop(&out);
}

TEST(ago_says_minutes_hours_days_then_the_date) {
    const int64_t now = 2000000000;
    struct buf out = FZTA_BUF;
    fzta_ago(now - 90, now, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("1 min ago"));
    buf_clear(&out);
    fzta_ago(now - 7200, now, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("2 h ago"));
    buf_clear(&out);
    fzta_ago(now - (int64_t)3 * 86400, now, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("3 days ago"));
    buf_clear(&out);
    fzta_ago(now + 50, now, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("0 min ago"));
    buf_clear(&out);
    fzta_ago(now - (int64_t)20 * 86400, now, &out);
    EXPECT_EQ(out.len, 10);
    EXPECT_EQ(out.ptr[4], '-');
    EXPECT_EQ(out.ptr[7], '-');
    buf_drop(&out);
}

TEST(folder_label_names_the_repo_of_a_worktree) {
    struct buf out = FZTA_BUF;
    fzta_folder_label(STR("D:\\repos\\fzt-automate"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("fzt-automate"));
    buf_clear(&out);
    fzta_folder_label(STR("D:\\repos\\ix\\.claude\\worktrees\\wt-1"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("ix (worktree)"));
    buf_clear(&out);
    fzta_folder_label(STR("/home/n/"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("n"));
    buf_clear(&out);
    fzta_folder_label(STR("/"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("/"));
    buf_clear(&out);
    fzta_folder_label(STR(""), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("."));
    buf_drop(&out);
}

static void prompt_of(const char *message, struct buf *out) {
    buf_clear(out);
    yyjson_doc *doc = json(message);
    fzta_typed_prompt(yyjson_doc_get_root(doc), out);
    yyjson_doc_free(doc);
}

TEST(typed_prompt_is_text_typed_not_tool_output) {
    struct buf out = FZTA_BUF;
    prompt_of("{\"content\":\"  fix the build \\n\"}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR("fix the build"));
    prompt_of("{\"content\":\"<command-name>/clear</command-name>\"}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    prompt_of("{\"content\":[{\"type\":\"text\",\"text\":\"a \"},{\"TYPE\":\"text\",\"Text\":\"b\"}]}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a b"));
    prompt_of("{\"content\":[{\"type\":\"text\",\"text\":\"a\"},{\"type\":\"tool_result\",\"content\":\"x\"}]}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    prompt_of("{\"content\":[\"a\"]}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    prompt_of("{\"content\":7}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    buf_clear(&out);
    fzta_typed_prompt(nullptr, &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    buf_drop(&out);
}

TEST(image_name_is_the_file_name) {
    EXPECT_STR_EQ(fzta_image_name(STR("C:\\Program Files\\x\\claude.exe")), STR("claude.exe"));
    EXPECT_STR_EQ(fzta_image_name(STR("/usr/bin/claude")), STR("claude"));
    EXPECT_STR_EQ(fzta_image_name(STR("pwsh.exe")), STR("pwsh.exe"));
}

TEST(go_base_is_the_last_part) {
    EXPECT_STR_EQ(fzta_go_base(STR("D:/repos/a/")), STR("a"));
    EXPECT_STR_EQ(fzta_go_base(STR("")), STR("."));
    EXPECT_STR_EQ(fzta_go_base(STR("x")), STR("x"));
}

// ---- The Claude app

TEST(claude_code_runs_as_this_roles_built_in) {
    // Its argv is the world's file and this role, the built-in, then Claude Code's own flags: no
    // shell line.
    struct fzt_strings argv = {0};
    struct fzta_cause err = {0};
    bool role = false;
    EXPECT(fzta_builtin_find(STR("claude-code")) != nullptr);
    fzta_claude_code_words(STR("abc"), true, &argv);
    EXPECT_EQ(argv.len, 3);
    EXPECT_STR_EQ(buf_str(&argv.items[0]), STR("--resume"));
    EXPECT_STR_EQ(buf_str(&argv.items[1]), STR("abc"));
    EXPECT_STR_EQ(buf_str(&argv.items[2]), STR("--chrome"));
    fzt_strings_drop(&argv);
    fzta_claude_code_words(STR(""), false, &argv);
    EXPECT_EQ(argv.len, 0);
    fzt_strings_drop(&argv);
    struct buf world = FZTA_BUF;
    platform_world_file(&world);
    EXPECT_EQ(fzta_claude_argv(STR("claude-code"), STR("abc"), false, &argv, &role, &err), status_ok);
    EXPECT(role);
    EXPECT(argv.len == 5);
    if (argv.len == 5) {
        EXPECT_STR_EQ(buf_str(&argv.items[0]), buf_str(&world));
        EXPECT_STR_EQ(buf_str(&argv.items[1]), STR("fzt-automate"));
        EXPECT_STR_EQ(buf_str(&argv.items[2]), STR("claude-code"));
        EXPECT_STR_EQ(buf_str(&argv.items[3]), STR("--resume"));
    }
    fzt_strings_drop(&argv);
    // claude-harness is a role of the world's, its own name after the world's file.
    EXPECT_EQ(fzta_claude_argv(STR("claude-harness"), STR("abc"), false, &argv, &role, &err), status_ok);
    EXPECT(argv.len == 4);
    if (argv.len == 4) {
        EXPECT_STR_EQ(buf_str(&argv.items[0]), buf_str(&world));
        EXPECT_STR_EQ(buf_str(&argv.items[1]), STR("claude-harness"));
        EXPECT_STR_EQ(buf_str(&argv.items[2]), STR("-resume"));
    }
    fzt_strings_drop(&argv);
    buf_drop(&world);
    EXPECT_EQ(fzta_claude_argv(STR("zed"), STR(""), false, &argv, &role, &err), status_failed);
    struct buf s = FZTA_BUF;
    said_of(&err, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("the world's @claude-app is \"zed\": it can be claude-harness or claude-code"));
    buf_drop(&s);
    fzt_strings_drop(&argv);
}

// launch-claude and resume-claude run.
TEST(launch_and_resume_claude_are_ported) {
    EXPECT(fzta_builtin_find(STR("launch-claude"))->run == fzta_launch_claude);
    EXPECT(fzta_builtin_find(STR("resume-claude"))->run == fzta_resume_claude);
}

// ---- Claude sessions

TEST(claude_sessions_are_named_and_newest_first) {
    struct buf dir = FZTA_BUF;
    temp_folder("sessions", &dir);
    struct buf projects = FZTA_BUF;
    struct buf titles = FZTA_BUF;
    platform_path_join(&projects, buf_str(&dir), STR("projects"));
    platform_path_join(&titles, buf_str(&dir), STR("titles"));
    // A user line names the session's folder: the test's own, which is there.
    struct buf cwd = FZTA_BUF;
    fzta_go_quote(buf_str(&dir), &cwd);
    struct buf line = FZTA_BUF;
    buf_format(&line,
               "{\"type\":\"user\",\"cwd\":%.*s,\"message\":{\"content\":\"first   prompt here\"}}\n"
               "{\"type\":\"ai-title\",\"aiTitle\":\"Doing X\"}\n",
               (int)cwd.len, cwd.ptr);
    write_in(buf_str(&projects), "p1/s-ai.jsonl", buf_str(&line));
    buf_clear(&line);
    buf_format(&line,
               "{\"type\":\"user\",\"cwd\":%.*s,\"message\":{\"content\":\"named by claude-harness\"}}\r\n"
               "{\"type\":\"custom-title\",\"customTitle\":\"claude-harness\"}\n",
               (int)cwd.len, cwd.ptr);
    write_in(buf_str(&projects), "p1/s-placeholder.jsonl", buf_str(&line));
    buf_clear(&line);
    buf_format(&line, "{\"type\":\"user\",\"cwd\":%.*s,\"message\":{\"content\":\"titled by the pane\"}}\n",
               (int)cwd.len, cwd.ptr);
    write_in(buf_str(&projects), "p2/s-tab.jsonl", buf_str(&line));
    write_in(buf_str(&titles), "s-tab", STR("  Tab name \n"));
    // No title at all, no prompt, and a folder gone: none is listed.
    write_in(buf_str(&projects), "p2/s-untitled.jsonl", buf_str(&line));
    buf_clear(&line);
    buf_format(&line, "{\"type\":\"user\",\"cwd\":%.*s,\"isMeta\":true,\"message\":{\"content\":\"meta\"}}\n"
                      "{\"type\":\"ai-title\",\"aiTitle\":\"No prompt\"}\n",
               (int)cwd.len, cwd.ptr);
    write_in(buf_str(&projects), "p2/s-meta.jsonl", buf_str(&line));
    write_in(buf_str(&projects), "p2/s-gone.jsonl",
             STR("{\"type\":\"user\",\"cwd\":\"Q:\\\\nowhere\\\\at-all\",\"message\":{\"content\":\"hi\"}}\n"
                 "{\"type\":\"ai-title\",\"aiTitle\":\"Gone\"}\n"));
    write_in(buf_str(&projects), "p2/notes.txt", STR("not a transcript"));
    struct fzta_claude_sessions s = {0};
    fzta_claude_sessions(buf_str(&projects), buf_str(&titles), &s);
    EXPECT_EQ(s.len, 3);
    bool ai = false;
    bool placeholder = false;
    bool tab = false;
    for (size_t i = 0; i < s.len; i++) {
        str id = buf_str(&s.items[i].id);
        str name = buf_str(&s.items[i].name);
        if (str_eq(id, STR("s-ai"))) {
            ai = true;
            EXPECT_STR_EQ(name, STR("Doing X"));
            EXPECT_STR_EQ(buf_str(&s.items[i].prompt), STR("first   prompt here"));
            EXPECT_STR_EQ(buf_str(&s.items[i].folder), buf_str(&dir));
        } else if (str_eq(id, STR("s-placeholder"))) {
            placeholder = true;
            EXPECT_STR_EQ(name, STR("named by claude-harness"));
        } else if (str_eq(id, STR("s-tab"))) {
            tab = true;
            EXPECT_STR_EQ(name, STR("Tab name"));
        }
        if (i > 0) EXPECT(s.items[i - 1].active >= s.items[i].active);
    }
    EXPECT(ai && placeholder && tab);
    fzta_claude_sessions_drop(&s);
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&line);
    buf_drop(&cwd);
    buf_drop(&titles);
    buf_drop(&projects);
    buf_drop(&dir);
}

// resume-claude <id> starts in the session's own folder (ORD-1103): the cwd of its transcript's first
// user line, in whichever project folder it is, named or not.
TEST(a_named_session_resumes_in_its_own_folder) {
    struct buf dir = FZTA_BUF;
    temp_folder("session-folder", &dir);
    struct buf projects = FZTA_BUF;
    platform_path_join(&projects, buf_str(&dir), STR("projects"));
    write_in(buf_str(&projects), "D--repos/other.jsonl",
             STR("{\"type\":\"user\",\"cwd\":\"D:\\\\repos\",\"message\":{\"content\":\"elsewhere\"}}\n"));
    write_in(buf_str(&projects), "D--repos-app/s-1.jsonl",
             STR("{\"type\":\"summary\",\"summary\":\"x\"}\n"
                 "{\"type\":\"user\",\"cwd\":\"D:\\\\repos\\\\app\",\"isMeta\":true,\"message\":{\"content\":\"m\"}}\r\n"
                 "{\"type\":\"user\",\"cwd\":\"D:\\\\repos\\\\app\\\\sub\",\"message\":{\"content\":\"go\"}}\n"));
    write_in(buf_str(&projects), "D--repos-app/s-none.jsonl", STR("{\"type\":\"summary\",\"summary\":\"x\"}\n"));
    struct buf folder = FZTA_BUF;
    EXPECT(fzta_claude_session_folder(buf_str(&projects), STR("s-1"), &folder));
    EXPECT_STR_EQ(buf_str(&folder), STR("D:\\repos\\app"));
    buf_clear(&folder);
    EXPECT(fzta_claude_session_folder(buf_str(&projects), STR("other"), &folder));
    EXPECT_STR_EQ(buf_str(&folder), STR("D:\\repos"));
    buf_clear(&folder);
    // No transcript, one naming no folder, or an id that is a path: none, so it starts where it's typed.
    EXPECT(!fzta_claude_session_folder(buf_str(&projects), STR("s-missing"), &folder));
    EXPECT(!fzta_claude_session_folder(buf_str(&projects), STR("s-none"), &folder));
    EXPECT(!fzta_claude_session_folder(buf_str(&projects), STR("../D--repos-app/s-1"), &folder));
    EXPECT(!fzta_claude_session_folder(buf_str(&projects), STR(""), &folder));
    EXPECT_STR_EQ(buf_str(&folder), STR(""));
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&folder);
    buf_drop(&projects);
    buf_drop(&dir);
}

// ---- work-on-app

static void proc(struct fzta_processes *p, uint32_t pid, uint32_t parent, const char *exe, uint64_t started) {
    struct fzta_process *e = FZT_PUSH(p);
    *e = (struct fzta_process){pid, parent, FZTA_BUF, started, FZTA_BUF};
    buf_put(&e->exe, str_from(exe));
}

TEST(find_app_walks_newest_children_first) {
    struct fzta_processes procs = {0};
    proc(&procs, 1, 0, "pwsh.exe", 10);
    proc(&procs, 2, 1, "conhost.exe", 11);
    proc(&procs, 3, 1, "node.exe", 12);
    proc(&procs, 4, 1, "claude.exe", 13);
    proc(&procs, 5, 3, "Code.exe", 14);
    proc(&procs, 6, 4, "older.exe", 5); // started before its parent: a reused pid, not its child
    struct fzt_strings exes = {0};
    struct fzt_strings repos = {0};
    fzt_strings_push(&exes, STR("code.exe"));
    fzt_strings_push(&repos, STR("ix/code"));
    fzt_strings_push(&exes, STR("older.exe"));
    fzt_strings_push(&repos, STR("ix/older"));
    struct buf repo = FZTA_BUF;
    struct buf running = FZTA_BUF;
    fzta_find_app(&procs, 1, &exes, &repos, &repo, &running);
    EXPECT_STR_EQ(buf_str(&repo), STR("ix/code"));
    EXPECT_STR_EQ(buf_str(&running), STR(""));
    buf_clear(&repo);
    buf_clear(&running);
    struct fzt_strings none = {0};
    fzta_find_app(&procs, 1, &none, &none, &repo, &running);
    EXPECT_STR_EQ(buf_str(&repo), STR(""));
    EXPECT_STR_EQ(buf_str(&running), STR("claude.exe"));
    buf_clear(&running);
    fzta_find_app(&procs, 5, &none, &none, &repo, &running);
    EXPECT_STR_EQ(buf_str(&running), STR("Code.exe"));
    buf_clear(&running);
    fzta_find_app(&procs, 5, &exes, &repos, &repo, &running);
    EXPECT_STR_EQ(buf_str(&repo), STR("ix/code"));
    buf_clear(&repo);
    fzta_find_app(&procs, 99, &exes, &repos, &repo, &running);
    EXPECT_STR_EQ(buf_str(&repo), STR(""));
    EXPECT_STR_EQ(buf_str(&running), STR(""));
    buf_drop(&running);
    buf_drop(&repo);
    fzt_strings_drop(&repos);
    fzt_strings_drop(&exes);
    fzta_processes_drop(&procs);
}

TEST(app_repos_reads_state_json_by_lower_case_program) {
    struct buf dir = FZTA_BUF;
    temp_folder("apprepos", &dir);
    write_in(buf_str(&dir), "state.json", STR("{\"appRepos\":{\"Code.exe\":\"ix/code\",\"x.exe\":\"\"},\"other\":1}"));
    struct buf file = FZTA_BUF;
    platform_path_join(&file, buf_str(&dir), STR("state.json"));
    struct fzt_strings exes = {0};
    struct fzt_strings repos = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_app_repos(buf_str(&file), &exes, &repos, &err), status_ok);
    EXPECT_EQ(exes.len, 2);
    EXPECT_STR_EQ(buf_str(&exes.items[0]), STR("code.exe"));
    EXPECT_STR_EQ(buf_str(&repos.items[0]), STR("ix/code"));
    EXPECT_STR_EQ(buf_str(&repos.items[1]), STR(""));
    fzt_strings_drop(&repos);
    fzt_strings_drop(&exes);
    struct buf missing = FZTA_BUF;
    platform_path_join(&missing, buf_str(&dir), STR("none.json"));
    EXPECT_EQ(fzta_app_repos(buf_str(&missing), &exes, &repos, &err), status_failed);
    struct buf s = FZTA_BUF;
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "can't read which repo each app is in");
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&s);
    buf_drop(&missing);
    buf_drop(&file);
    buf_drop(&dir);
}

TEST(repo_checkout_keeps_a_checkout_and_refuses_a_plain_folder) {
    struct buf dir = FZTA_BUF;
    temp_folder("checkout", &dir);
    write_in(buf_str(&dir), "have/.git/HEAD", STR("ref: refs/heads/main\n"));
    write_in(buf_str(&dir), "plain/readme", STR("x"));
    struct buf got = FZTA_BUF;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_repo_checkout(nullptr, buf_str(&dir), STR("ix/have"), &got, &err), status_ok);
    struct buf want = FZTA_BUF;
    struct buf joined = FZTA_BUF;
    platform_path_join(&joined, buf_str(&dir), STR("have"));
    fzt_path_clean(&want, buf_str(&joined), fzt_is_windows());
    EXPECT_STR_EQ(buf_str(&got), buf_str(&want));
    buf_clear(&got);
    EXPECT_EQ(fzta_repo_checkout(nullptr, buf_str(&dir), STR("ix/plain"), &got, &err), status_failed);
    struct buf s = FZTA_BUF;
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "exists but isn't a git checkout");
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&s);
    buf_drop(&joined);
    buf_drop(&want);
    buf_drop(&got);
    buf_drop(&dir);
}

// ---- The repo picker

TEST(remote_name_is_the_repo_in_any_url) {
    EXPECT_STR_EQ(fzta_remote_name(STR("https://forgejo.romaine.life/ix/fzt-automate.git")), STR("fzt-automate"));
    EXPECT_STR_EQ(fzta_remote_name(STR("git@host:owner/repo.git/")), STR("repo"));
    EXPECT_STR_EQ(fzta_remote_name(STR("host:repo")), STR("repo"));
    EXPECT_STR_EQ(fzta_remote_name(STR("plain")), STR("plain"));
}

TEST(origin_url_reads_the_origin_section_only) {
    str url = STR("");
    EXPECT(fzta_origin_url(STR("[core]\n\tbare = false\n[remote \"origin\"]\n\turl = https://x/y.git  \n\tfetch = +r\n"),
                           &url));
    EXPECT_STR_EQ(url, STR("https://x/y.git"));
    EXPECT(fzta_origin_url(STR("[remote \"origin\"]\n  url=git@h:o/r.git\n"), &url));
    EXPECT_STR_EQ(url, STR("git@h:o/r.git"));
    EXPECT(!fzta_origin_url(STR("[remote \"origin\"]\n\tfetch = x\n[remote \"up\"]\n\turl = u\n"), &url));
    EXPECT(!fzta_origin_url(STR("x[remote \"origin\"]\n\turl = u\n"), &url));
    EXPECT(!fzta_origin_url(STR("[remote \"origin\"] [x]\n\turl = u\n"), &url));
    EXPECT(!fzta_origin_url(STR(""), &url));
}

TEST(claude_project_key_dashes_all_but_letters_and_digits) {
    struct buf out = FZTA_BUF;
    fzta_claude_project_key(STR("D:\\repos\\fzt-automate"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("D--repos-fzt-automate"));
    buf_clear(&out);
    fzta_claude_project_key(STR("/h/\xC3\xA9t\xC3\xA9"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("-h--t-"));
    buf_drop(&out);
}

TEST(in_checkout_takes_the_folder_and_its_worktrees) {
    EXPECT(fzta_in_checkout(STR("/d/repos/x/"), STR("/d/repos/x")));
    EXPECT(fzta_in_checkout(STR("/D/REPOS/X"), STR("/d/repos/x")));
    EXPECT(fzta_in_checkout(STR("/d/repos/x/.claude/worktrees/a"), STR("/d/repos/x")));
    EXPECT(!fzta_in_checkout(STR("/d/repos/x/.claude/worktrees"), STR("/d/repos/x")));
    EXPECT(!fzta_in_checkout(STR("/d/repos/xy"), STR("/d/repos/x")));
    EXPECT(!fzta_in_checkout(STR("/d/repos/x/src"), STR("/d/repos/x")));
}

static void repo(struct fzta_forgejo_repos *r, const char *name, int64_t updated) {
    struct fzta_forgejo_repo *e = FZT_PUSH(r);
    *e = (struct fzta_forgejo_repo){FZTA_BUF, FZTA_BUF, FZTA_BUF, false, false, updated};
    buf_put(&e->name, str_from(name));
    buf_format(&e->full_name, "ix/%s", name);
}

static void keyed(struct fzta_keyeds *k, const char *key, const char *dir, int64_t when) {
    struct fzta_keyed *e = FZT_PUSH(k);
    *e = (struct fzta_keyed){FZTA_BUF, FZTA_BUF, when};
    buf_put(&e->key, str_from(key));
    buf_put(&e->dir, str_from(dir));
}

TEST(repo_choices_put_starred_then_recent_then_updated) {
    struct fzta_forgejo_repos repos = {0};
    repo(&repos, "Alpha", 3);
    repo(&repos, "beta", 5);
    repo(&repos, "Gamma", 1);
    repo(&repos, "delta", 1);
    repo(&repos, "Eps", 2);
    repo(&repos, "Zed", 9);
    repo(&repos, "aa", 5);
    struct fzt_strings starred = {0};
    fzt_strings_push(&starred, STR("gamma"));
    struct fzta_keyeds checkouts = {0};
    keyed(&checkouts, "alpha", "/d/repos/alpha", 0);
    struct fzta_keyeds recent = {0};
    keyed(&recent, "delta", "", 100);
    keyed(&recent, "eps", "", 200);
    struct fzta_repo_choices c = {0};
    fzta_repo_choices(&repos, &starred, true, &checkouts, &recent, &c);
    const char *const order[] = {"Gamma", "Eps", "delta", "Zed", "aa", "beta", "Alpha"};
    EXPECT_EQ(c.len, 7);
    for (size_t i = 0; i < c.len && i < 7; i++) EXPECT_STR_EQ(buf_str(&c.items[i].name), str_from(order[i]));
    EXPECT(c.items[0].starred);
    EXPECT_STR_EQ(buf_str(&c.items[6].dir), STR("/d/repos/alpha"));
    EXPECT_EQ(c.items[1].recent, 200);
    fzta_repo_choices_drop(&c);
    // Unlisted: this PC's checkouts by name, the recent ones first.
    struct fzta_keyeds local = {0};
    keyed(&local, "zeta", "/d/repos/Zeta", 0);
    keyed(&local, "alpha", "/d/repos/alpha", 0);
    keyed(&local, "beta", "/d/repos/beta", 0);
    struct fzta_keyeds lately = {0};
    keyed(&lately, "zeta", "", 5);
    fzta_repo_choices(&repos, &starred, false, &local, &lately, &c);
    EXPECT_EQ(c.len, 3);
    EXPECT_STR_EQ(buf_str(&c.items[0].name), STR("Zeta"));
    EXPECT_STR_EQ(buf_str(&c.items[1].name), STR("alpha"));
    EXPECT_STR_EQ(buf_str(&c.items[2].name), STR("beta"));
    EXPECT_STR_EQ(buf_str(&c.items[0].full_name), STR(""));
    fzta_repo_choices_drop(&c);
    fzta_keyeds_drop(&lately);
    fzta_keyeds_drop(&local);
    fzta_keyeds_drop(&recent);
    fzta_keyeds_drop(&checkouts);
    fzt_strings_drop(&starred);
    fzta_forgejo_repos_drop(&repos);
}

TEST(repo_describe_joins_what_is_known) {
    struct fzta_repo_choice c = {FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, true, true, 1000, 0};
    buf_put(&c.full_name, STR("ix/x"));
    buf_put(&c.about, STR("does  a\nthing"));
    struct buf out = FZTA_BUF;
    fzta_repo_describe(&c, 1090, &out);
    struct buf want = FZTA_BUF;
    buf_put(&want, STR("\xE2\x98\x85 starred \xC2\xB7 last session 1 min ago \xC2\xB7 not on this PC: clones into "
                       FZTA_REPOS_ROOT " \xC2\xB7 ix \xC2\xB7 does a thing"));
    EXPECT_STR_EQ(buf_str(&out), buf_str(&want));
    buf_clear(&out);
    struct fzta_repo_choice d = {FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, false, false, 0, 0};
    buf_put(&d.dir, STR("/d/repos/x"));
    buf_put(&d.full_name, STR("/x"));
    fzta_repo_describe(&d, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("/"));
    buf_clear(&out);
    buf_clear(&d.full_name);
    buf_put(&d.full_name, STR("x"));
    fzta_repo_describe(&d, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("."));
    buf_clear(&out);
    buf_clear(&d.full_name);
    fzta_repo_describe(&d, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    struct fzta_repo_choices list = {0};
    *FZT_PUSH(&list) = c;
    *FZT_PUSH(&list) = d;
    struct fzt_items items = {0};
    fzta_repo_pick_items(&list, 1090, &items);
    EXPECT_EQ(items.len, 5);
    EXPECT_EQ(items.items[0].depth, -1);
    EXPECT_STR_EQ(buf_str(&items.items[1].fields.items[0]), STR(FZTA_REPOS_ROOT));
    EXPECT_STR_EQ(buf_str(&items.items[1].action_target), STR("repos"));
    EXPECT_STR_EQ(buf_str(&items.items[2].action_target), STR("browse"));
    EXPECT_STR_EQ(buf_str(&items.items[3].action_target), STR("0"));
    EXPECT_STR_EQ(buf_str(&items.items[4].action_target), STR("1"));
    fzt_items_drop(&items);
    fzta_repo_choices_drop(&list);
    buf_drop(&want);
    buf_drop(&out);
}

TEST(forgejo_repo_reads_an_answers_repo) {
    yyjson_doc *doc = json("{\"full_name\":\"ix/a\",\"name\":\"a\",\"description\":\"d\",\"mirror\":true,"
                           "\"updated_at\":\"2026-01-02T03:04:05Z\"}");
    struct fzta_forgejo_repos r = {0};
    fzta_forgejo_repo_of(yyjson_doc_get_root(doc), &r);
    yyjson_doc_free(doc);
    EXPECT_EQ(r.len, 1);
    EXPECT_STR_EQ(buf_str(&r.items[0].full_name), STR("ix/a"));
    EXPECT_STR_EQ(buf_str(&r.items[0].about), STR("d"));
    EXPECT(r.items[0].mirror);
    EXPECT(!r.items[0].archived);
    EXPECT_EQ(r.items[0].updated, (int64_t)1767323045 * 1000000000);
    fzta_forgejo_repos_drop(&r);
}

// ---- The workspace

TEST(trailing_commas_are_dropped) {
    struct buf out = FZTA_BUF;
    fzta_drop_trailing_commas(STR("{\"a\": [1, 2, ],\n}"), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("{\"a\": [1, 2 ]\n}"));
    buf_drop(&out);
}

static const char workspace_text[] = "{\n"
                                     "\t\"folders\": [\n"
                                     "\t\t{\"path\": \"D:/workspace\", \"name\": \"ws\"},\n"
                                     "\t\t{\"path\": \"D:\\\\repos\\\\a\"},\n"
                                     "\t],\n"
                                     "\t\"settings\": {\"z\": 1, \"a\": [true, null]},\n"
                                     "}\n";

TEST(workspace_edits_change_only_its_folders) {
    struct fzta_workspace_file ws;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_workspace_parse(str_from(workspace_text), STR("w"), &ws, &err), status_ok);
    EXPECT_EQ(ws.len, 2);
    EXPECT_STR_EQ(fzta_workspace_path(&ws, 1), STR("D:\\repos\\a"));
    EXPECT(!fzta_workspace_add(&ws, STR("D:/repos/a")));
    EXPECT(fzta_workspace_add(&ws, STR("D:\\repos\\b")));
    struct buf text = FZTA_BUF;
    fzta_workspace_text(&ws, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("{\n"
                                      "  \"folders\": [\n"
                                      "    {\n"
                                      "      \"name\": \"ws\",\n"
                                      "      \"path\": \"D:/workspace\"\n"
                                      "    },\n"
                                      "    {\n"
                                      "      \"path\": \"D:\\\\repos\\\\a\"\n"
                                      "    },\n"
                                      "    {\n"
                                      "      \"path\": \"D:/repos/b\"\n"
                                      "    }\n"
                                      "  ],\n"
                                      "  \"settings\": {\n"
                                      "    \"z\": 1,\n"
                                      "    \"a\": [\n"
                                      "      true,\n"
                                      "      null\n"
                                      "    ]\n"
                                      "  }\n"
                                      "}\n"));
    fzta_workspace_remove(&ws, STR("D:/repos/a"));
    EXPECT_EQ(ws.len, 2);
    EXPECT_STR_EQ(fzta_workspace_path(&ws, 1), STR("D:/repos/b"));
    fzta_workspace_remove(&ws, STR("D:/workspace"));
    EXPECT_EQ(ws.len, 2);
    fzta_workspace_anchor(&ws);
    EXPECT_EQ(ws.len, 1);
    fzta_workspace_drop(&ws);
    // A file with no folders gains them at its end.
    EXPECT_EQ(fzta_workspace_parse(STR("{\"settings\": {}}"), STR("w"), &ws, &err), status_ok);
    buf_clear(&text);
    fzta_workspace_text(&ws, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("{\n  \"settings\": {},\n  \"folders\": []\n}\n"));
    fzta_workspace_drop(&ws);
    buf_drop(&text);
}

TEST(workspace_files_it_cant_read_say_why) {
    struct fzta_workspace_file ws;
    struct fzta_cause err = {0};
    struct buf s = FZTA_BUF;
    EXPECT_EQ(fzta_workspace_parse(STR("[1]"), STR("w.code-workspace"), &ws, &err), status_failed);
    said_of(&err, &s);
    EXPECT_STR_EQ(buf_str(&s), STR("w.code-workspace is not a JSON object"));
    EXPECT_EQ(fzta_workspace_parse(STR("{\"folders\": [1]}"), STR("w"), &ws, &err), status_failed);
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "w's folders aren't a list of folders");
    EXPECT_EQ(fzta_workspace_parse(STR("{\"folders\": null}"), STR("w"), &ws, &err), status_failed);
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "w's folders aren't a list of folders");
    EXPECT_EQ(fzta_workspace_parse(STR("{"), STR("w"), &ws, &err), status_failed);
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "w isn't a workspace file this can read");
    buf_drop(&s);
}

TEST(workspace_profiles_are_found_by_name) {
    struct buf dir = FZTA_BUF;
    temp_folder("profiles", &dir);
    write_in(buf_str(&dir), "b.code-workspace", STR("{}"));
    write_in(buf_str(&dir), "sub/a.code-workspace", STR("{}"));
    write_in(buf_str(&dir), "c.txt", STR(""));
    struct fzta_keyeds p = {0};
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_workspace_profiles_in(buf_str(&dir), &p, &err), status_ok);
    EXPECT_EQ(p.len, 2);
    EXPECT_STR_EQ(buf_str(&p.items[0].key), STR("a"));
    EXPECT_STR_EQ(buf_str(&p.items[1].key), STR("b"));
    EXPECT_STR_EQ(platform_path_file_name(buf_str(&p.items[0].dir)), STR("a.code-workspace"));
    fzta_keyeds_drop(&p);
    struct buf missing = FZTA_BUF;
    platform_path_join(&missing, buf_str(&dir), STR("none"));
    EXPECT_EQ(fzta_workspace_profiles_in(buf_str(&missing), &p, &err), status_failed);
    struct buf s = FZTA_BUF;
    said_of(&err, &s);
    EXPECT_CONTAINS(buf_str(&s), "no workspace profiles in");
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&s);
    buf_drop(&missing);
    buf_drop(&dir);
}

TEST(json_pretty_writes_as_go_indent_did) {
    yyjson_doc *doc = json("{\"b\":[1,{\"y\":\"<&>\",\"x\":null}],\"a\":\"\\u2028\\t\\u0001\",\"c\":{},\"d\":[]}");
    struct buf out = FZTA_BUF;
    fzta_json_pretty(yyjson_doc_get_root(doc), STR(" "), true, true, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("{\n"
                                     " \"a\": \"\\u2028\\t\\u0001\",\n"
                                     " \"b\": [\n"
                                     "  1,\n"
                                     "  {\n"
                                     "   \"x\": null,\n"
                                     "   \"y\": \"\\u003c\\u0026\\u003e\"\n"
                                     "  }\n"
                                     " ],\n"
                                     " \"c\": {},\n"
                                     " \"d\": []\n"
                                     "}"));
    buf_clear(&out);
    fzta_json_pretty(nullptr, STR(" "), true, true, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("null"));
    yyjson_doc_free(doc);
    buf_drop(&out);
}

// ---- claude-search

TEST(query_escape_is_gos) {
    struct buf out = FZTA_BUF;
    fzta_query_escape(STR("a b/\xC3\xA9~-_."), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a+b%2F%C3%A9~-_."));
    buf_drop(&out);
}

static void rendered(const char *entry, struct buf *out) {
    buf_clear(out);
    yyjson_doc *doc = fzta_json_read_flags(str_from(entry), YYJSON_READ_NUMBER_AS_RAW, nullptr);
    fzta_render_entry(yyjson_doc_get_root(doc), out);
    yyjson_doc_free(doc);
}

TEST(render_entry_writes_a_turn_as_markdown) {
    struct buf out = FZTA_BUF;
    rendered("{\"type\":\"user\",\"timestamp\":\"T\",\"message\":{\"content\":\"  hi \"}}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR("<!-- T -->\n## Nelson\n\nhi"));
    rendered("{\"type\":\"assistant\",\"timestamp\":\"T\",\"message\":{\"content\":["
             "{\"type\":\"text\",\"text\":\"x\"},{\"type\":\"thinking\",\"thinking\":\" t \"},"
             "{\"type\":\"tool_use\",\"name\":\"Bash\",\"input\":{\"timeout\":1.50,\"command\":\"ls\"}},"
             "{\"type\":\"tool_result\",\"content\":\"l1\\nl2\\n\\n\"},{\"type\":\"text\",\"text\":\"  \"},7]}}",
             &out);
    EXPECT_STR_EQ(buf_str(&out), STR("<!-- T -->\n## Claude\n\nx\n\n### thinking\n\nt\n\n### tool: Bash\n\n{\n"
                                     " \"command\": \"ls\",\n \"timeout\": 1.50\n}\n\n### result\n\nl1\nl2"));
    rendered("{\"type\":\"summary\",\"message\":{\"content\":\"x\"}}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    rendered("{\"type\":\"user\",\"message\":{\"content\":\"   \"}}", &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    struct buf many = FZTA_BUF;
    buf_put(&many, STR("{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"content\":["));
    buf_put(&many, STR("{\"text\":\"l1"));
    for (int i = 2; i <= 45; i++) buf_format(&many, "\\nl%d", i);
    buf_put(&many, STR("\"}]}]}}"));
    buf_put_byte(&many, '\0');
    rendered(many.ptr, &out);
    EXPECT_CONTAINS(buf_str(&out), "\nl40\n... (5 more lines)");
    EXPECT(str_find(buf_str(&out), STR("l41")) == out.len);
    buf_drop(&many);
    buf_drop(&out);
}

TEST(entry_text_is_the_words_written) {
    yyjson_doc *doc = json("{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"a\"},"
                           "{\"type\":\"tool_use\",\"name\":\"x\"},{\"type\":\"text\",\"text\":\"b\"}]}}");
    struct buf out = FZTA_BUF;
    fzta_entry_text(yyjson_doc_get_root(doc), &out);
    EXPECT_STR_EQ(buf_str(&out), STR("a\nb"));
    yyjson_doc_free(doc);
    doc = json("{\"type\":\"system\",\"message\":{\"content\":\"a\"}}");
    buf_clear(&out);
    fzta_entry_text(yyjson_doc_get_root(doc), &out);
    EXPECT_STR_EQ(buf_str(&out), STR(""));
    yyjson_doc_free(doc);
    buf_drop(&out);
}

TEST(claude_code_reads_its_flags_back) {
    struct fzt_strings words = {0};
    fzta_claude_code_words(STR("abc"), true, &words);
    str session;
    bool chrome;
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_claude_code_args(&words, &session, &chrome, &err), status_ok);
    EXPECT_STR_EQ(session, STR("abc"));
    EXPECT_EQ(chrome, true);
    fzt_strings_drop(&words);
    EXPECT_EQ(fzta_claude_code_args(&words, &session, &chrome, &err), status_ok);
    EXPECT_EQ(session.len, 0);
    EXPECT_EQ(chrome, false);
    fzt_strings_push(&words, STR("--chrome"));
    fzt_strings_push(&words, STR("--chrome"));
    EXPECT_EQ(fzta_claude_code_args(&words, &session, &chrome, &err), status_failed);
    struct buf s = FZTA_BUF;
    said_of(&err, &s);
    EXPECT(str_find(buf_str(&s), STR("claude-code")) < s.len);
    buf_drop(&s);
    fzt_strings_drop(&words);
    fzt_strings_push(&words, STR("--resume"));
    EXPECT_EQ(fzta_claude_code_args(&words, &session, &chrome, &err), status_failed);
    fzta_cause_drop(&err);
    fzt_strings_drop(&words);
}
