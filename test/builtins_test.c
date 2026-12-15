// The built-ins' tests (the Rust's builtin_misc, builtin_net and builtin_desktop tests, and what
// the port adds): requests and rows built from arguments and answers, and what waits on a door.
// Nothing here starts a program or reaches a service.
#include "../src/fzta.h"

#include <test_harness.h>
#include <platform.h>

static void strings_of(struct fzt_strings *out, const char *const *words, size_t n) {
    for (size_t i = 0; i < n; i++) fzt_strings_push(out, str_from(words[i]));
}

static void said_of(struct fzta_cause *err, struct buf *out) {
    buf_clear(out);
    fzta_cause_text(err, out);
    fzta_cause_drop(err);
}

// ---- builtin_net.rs

// lights is a built-in on Windows only, so its usage is there to say.
#ifdef _WIN32
TEST(lights_requests_follow_their_arguments) {
    struct fzta_cause err = {0};
    struct buf body = FZTA_BUF;
    int64_t minutes = -1;
    struct fzt_strings args = {0};
    const char *on[] = {"on"};
    strings_of(&args, on, 1);
    EXPECT_EQ(fzta_lights_request(&args, &body, &minutes, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body), STR("{\"mode\":\"on\"}"));
    EXPECT_EQ(minutes, 0);
    fzt_strings_drop(&args);
    buf_clear(&body);
    const char *off[] = {"off", "60"};
    strings_of(&args, off, 2);
    EXPECT_EQ(fzta_lights_request(&args, &body, &minutes, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body), STR("{\"mode\":\"off\",\"minutes\":60}"));
    EXPECT_EQ(minutes, 60);
    fzt_strings_drop(&args);
    buf_clear(&body);
    const char *night[] = {"night", "red", "45"};
    strings_of(&args, night, 3);
    EXPECT_EQ(fzta_lights_request(&args, &body, &minutes, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body), STR("{\"mode\":\"night\",\"color\":\"red\",\"minutes\":45}"));
    fzt_strings_drop(&args);
    buf_clear(&body);
    const char *dim[] = {"night"};
    strings_of(&args, dim, 1);
    EXPECT_EQ(fzta_lights_request(&args, &body, &minutes, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body), STR("{\"mode\":\"night\",\"color\":\"warm\",\"minutes\":120}"));
    fzt_strings_drop(&args);
    buf_drop(&body);
}

TEST(lights_refuses_what_its_usage_doesnt_allow) {
    const char *bad[][3] = {{"off", "45"}, {"on", "1"}, {"night", "green"}, {"night", "0"}, {"dim"}};
    const size_t lens[] = {2, 2, 2, 2, 1};
    struct buf text = FZTA_BUF;
    for (size_t i = 0; i < 5; i++) {
        struct fzta_cause err = {0};
        struct fzt_strings args = {0};
        strings_of(&args, bad[i], lens[i]);
        struct buf body = FZTA_BUF;
        int64_t minutes = 0;
        EXPECT_EQ(fzta_lights_request(&args, &body, &minutes, &err), status_failed);
        said_of(&err, &text);
        EXPECT_CONTAINS(buf_str(&text), "usage: lights on | off");
        buf_drop(&body);
        fzt_strings_drop(&args);
    }
    buf_drop(&text);
}
#endif

TEST(a_clock_time_is_gos_kitchen_format) {
    struct buf out = FZTA_BUF;
    fzta_clock_text(0, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("12:00 AM"));
    buf_clear(&out);
    fzta_clock_text(1700000000, -8 * 3600, &out); // 14:13 in UTC-8
    EXPECT_STR_EQ(buf_str(&out), STR("2:13 PM"));
    buf_clear(&out);
    fzta_clock_text(43200 + 5 * 60, 0, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("12:05 PM"));
    buf_drop(&out);
}

TEST(hubitat_payloads_follow_their_arguments) {
    struct fzta_cause err = {0};
    struct buf body = FZTA_BUF;
    const char *op = "";
    struct fzt_strings args = {0};
    const char *create[] = {"create", "Porch", "Virtual Switch", "90"};
    strings_of(&args, create, 4);
    EXPECT_EQ(fzta_hubitat_payload(&args, &body, &op, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body),
                  STR("{\"deviceName\":\"Porch\",\"deviceType\":\"Virtual Switch\",\"autoOffSeconds\":90}"));
    EXPECT_CSTR_EQ(op, "createDevice");
    fzt_strings_drop(&args);
    buf_clear(&body);
    const char *update[] = {"update", "12 30"};
    strings_of(&args, update, 2);
    EXPECT_EQ(fzta_hubitat_payload(&args, &body, &op, &err), status_ok);
    EXPECT_STR_EQ(buf_str(&body), STR("{\"deviceId\":12,\"autoOffSeconds\":30}"));
    EXPECT_CSTR_EQ(op, "updateDevice");
    fzt_strings_drop(&args);
    buf_clear(&body);
    const char *bad[] = {"update", "12", "0"};
    strings_of(&args, bad, 3);
    EXPECT_EQ(fzta_hubitat_payload(&args, &body, &op, &err), status_failed);
    struct buf text = FZTA_BUF;
    said_of(&err, &text);
    EXPECT_CONTAINS(buf_str(&text), "usage: hubitat-device create");
    buf_drop(&text);
    fzt_strings_drop(&args);
    buf_drop(&body);
}

TEST(json_values_print_as_go_printed_them) {
    const char *json = "{\"a\":null,\"b\":\"x\",\"c\":true,\"d\":42,\"e\":4.5,\"f\":[1,2]}";
    yyjson_read_err why;
    yyjson_doc *doc = fzta_json_read(str_from(json), &why);
    yyjson_val *root = yyjson_doc_get_root(doc);
    const char *keys[] = {"a", "b", "c", "d", "e", "f", "missing"};
    const char *want[] = {"<nil>", "x", "true", "42", "4.5", "[1,2]", "<nil>"};
    for (size_t i = 0; i < 7; i++) {
        struct buf out = FZTA_BUF;
        fzta_go_v(yyjson_obj_get(root, keys[i]), &out);
        EXPECT_STR_EQ(buf_str(&out), str_from(want[i]));
        buf_drop(&out);
    }
    yyjson_doc_free(doc);
    struct buf q = FZTA_BUF;
    fzta_go_quote(STR("a \"b\"\n"), &q);
    EXPECT_STR_EQ(buf_str(&q), STR("\"a \\\"b\\\"\\n\""));
    buf_drop(&q);
    int64_t n = 0;
    EXPECT_EQ(fzta_atoi(STR("+12"), &n), true);
    EXPECT_EQ(n, 12);
    EXPECT_EQ(fzta_atoi(STR("1 2"), &n), false);
    EXPECT_EQ(fzta_atoi(STR(""), &n), false);
}

// ---- builtin_misc.rs

TEST(a_remote_is_its_page_in_a_browser) {
    const char *cases[][2] = {
        {"git@github.com:owner/repo.git", "https://github.com/owner/repo"},
        {"ssh://git@forgejo.romaine.life/ix/fzt.git", "https://forgejo.romaine.life/ix/fzt"},
        {"https://forgejo.romaine.life/ix/fzt.git", "https://forgejo.romaine.life/ix/fzt"},
        {"github.com/owner/repo", "https://github.com/owner/repo"},
        {"a/b@host:path", "https://a/b@host:path"},
    };
    for (size_t i = 0; i < 5; i++) {
        struct buf out = FZTA_BUF;
        fzta_web_url(str_from(cases[i][0]), &out);
        EXPECT_STR_EQ(buf_str(&out), str_from(cases[i][1]));
        buf_drop(&out);
    }
}

TEST(ollama_ps_rows_stop_each_model) {
    struct fzta_rows rows = {0};
    fzta_ollama_rows_of(STR("NAME        ID   SIZE\nllama3:8b   abc  4 GB\nqwen 2      def  1 GB\n"), &rows);
    EXPECT_EQ(rows.len, 2U);
    EXPECT_STR_EQ(buf_str(&rows.items[0].name), STR("llama3:8b"));
    EXPECT_STR_EQ(buf_str(&rows.items[0].description), STR("stop it"));
    EXPECT_STR_EQ(buf_str(&rows.items[0].action), STR("ollama stop llama3:8b"));
    EXPECT_STR_EQ(buf_str(&rows.items[1].name), STR("qwen"));
    fzta_rows_drop(&rows);
    fzta_ollama_rows_of(STR("NAME   ID\n"), &rows);
    EXPECT_EQ(rows.len, 1U);
    EXPECT_STR_EQ(buf_str(&rows.items[0].name), STR("no models running"));
    EXPECT_EQ(rows.items[0].action.len, 0U);
    fzta_rows_drop(&rows);
}

TEST(reboot_is_one_row_that_restarts_now) {
    const struct fzta_builtin *b = fzta_builtin_find(STR("reboot"));
    struct fzta_rows rows = {0};
    struct fzta_cause err = {0};
    struct fzt_strings args = {0};
    EXPECT_EQ(fzta_builtin_rows(b, &(struct fzta_ctx){0}, &args, &rows, &err), status_ok);
    EXPECT_EQ(rows.len, 1U);
    EXPECT_STR_EQ(buf_str(&rows.items[0].name), STR("restart now"));
    EXPECT_STR_EQ(buf_str(&rows.items[0].action), STR("shutdown /r /t 0"));
    EXPECT_CONTAINS(buf_str(&rows.items[0].description), "; your tabs come back when you sign in");
    fzta_rows_drop(&rows);
    fzt_strings_push(&args, STR("now"));
    EXPECT_EQ(fzta_builtin_rows(b, &(struct fzta_ctx){0}, &args, &rows, &err), status_failed);
    struct buf text = FZTA_BUF;
    said_of(&err, &text);
    // The Rust said the usage after a space, empty or not.
    EXPECT_STR_EQ(buf_str(&text), STR("usage: reboot "));
    buf_drop(&text);
    fzt_strings_drop(&args);
    fzta_rows_drop(&rows);
}

TEST(git_needs_the_tabs_folder) {
    struct buf text = FZTA_BUF;
    struct buf said = FZTA_BUF;
    struct fzt_strings args = {0};
    const char *names[] = {"gitprune", "gitrepo"};
    for (size_t i = 0; i < 2; i++) {
        struct fzta_cause err = {0};
        EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(str_from(names[i])), &(struct fzta_ctx){0}, nullptr, &args,
                                   &said, &err),
                  status_failed);
        said_of(&err, &text);
        EXPECT_STR_EQ(buf_str(&text), STR("the tab you're on hasn't said which folder it's in"));
    }
    buf_drop(&said);
    buf_drop(&text);
}

// ---- What waits on a door (ORD-166)

TEST(what_waits_on_a_door_says_so) {
    const char *runs[] = {"fnlock", "restart-fzt-picker", "explore"};
    struct buf text = FZTA_BUF;
    struct buf said = FZTA_BUF;
    struct fzt_strings args = {0};
    for (size_t i = 0; i < 3; i++) {
        struct fzta_cause err = {0};
        EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(str_from(runs[i])), &(struct fzta_ctx){0}, nullptr, &args,
                                   &said, &err),
                  status_failed);
        said_of(&err, &text);
        EXPECT_CONTAINS(buf_str(&text), "ORD-166");
    }
    fzt_strings_drop(&args);
    buf_drop(&said);
    buf_drop(&text);
}

// ---- builtin_desktop.rs

// focus checks its row's window before asking the desktop: a handle no window has is gone, on
// Windows (no such window) and elsewhere (no desktop doors) alike.
TEST(focus_says_a_window_has_closed) {
    struct buf text = FZTA_BUF;
    struct buf said = FZTA_BUF;
    struct fzt_strings args = {0};
    fzt_strings_push(&args, STR("123"));
    struct fzta_cause err = {0};
    EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(STR("focus")), &(struct fzta_ctx){0}, nullptr, &args, &said, &err),
              status_failed);
    said_of(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("that window has closed since the list was made"));
    fzt_strings_drop(&args);
    args = (struct fzt_strings){0};
    fzt_strings_push(&args, STR("abc"));
    EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(STR("focus")), &(struct fzta_ctx){0}, nullptr, &args, &said, &err),
              status_failed);
    said_of(&err, &text);
    EXPECT_STR_EQ(buf_str(&text), STR("that row doesn't name a window: \"abc\" is not a window handle"));
    fzt_strings_drop(&args);
    buf_drop(&said);
    buf_drop(&text);
}

#ifndef _WIN32
// The desktop's folders are Windows' alone, as the Rust's were.
TEST(the_desktop_folders_are_windows_only) {
    struct buf text = FZTA_BUF;
    struct fzt_strings args = {0};
    const char *lists[] = {"windows", "programs"};
    for (size_t i = 0; i < 2; i++) {
        struct fzta_cause err = {0};
        struct fzta_rows rows = {0};
        EXPECT_EQ(fzta_builtin_rows(fzta_builtin_find(str_from(lists[i])), &(struct fzta_ctx){0}, &args, &rows, &err),
                  status_failed);
        said_of(&err, &text);
        EXPECT_STR_EQ(buf_str(&text), STR("this works on Windows only"));
        fzta_rows_drop(&rows);
    }
    buf_drop(&text);
}
#endif

TEST(short_program_names) {
    const char *paths[] = {"C:/Program Files/Google/Chrome/Application/chrome.exe",
                           "C:/Program Files/obs-studio/bin/64bit/obs64.exe",
                           "C:/Program Files/WindowsApps/WindowsTerminal.exe",
                           "D:/tools/foo-x64.exe",
                           "D:/tools/Foo_x32.EXE",
                           "D:/tools/x264.exe",
                           "D:/tools/7z64.exe",
                           "D:/tools/app_64",
                           "D:/tools/name.with.dots.exe",
                           ""};
    const char *want[] = {"chrome", "obs", "windowsterminal", "foo", "foo", "x264", "7z", "app", "name.with.dots", ""};
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        struct buf out = FZTA_BUF;
        fzta_short_program_name(str_from(paths[i]), &out);
        EXPECT_STR_EQ(buf_str(&out), str_from(want[i]));
        buf_drop(&out);
    }
}

TEST(window_rows_are_named_by_program_and_numbered) {
    struct fzta_windows ws = {0};
    fzta_windows_push(&ws, 100, 7, STR("Inbox - Chrome"), STR("C:/x/chrome.exe"), STR(""));
    fzta_windows_push(&ws, 200, 7, STR("News - Chrome"), STR("C:/x/chrome.exe"), STR(""));
    fzta_windows_push(&ws, 300, 42, STR("Admin\tTool"), STR(""), STR(""));
    struct fzta_rows rows = {0};
    fzta_window_rows_of(&ws, &rows);
    EXPECT_EQ(rows.len, 3U);
    const char *names[] = {"chrome", "chrome (2)", "Admin Tool"};
    const char *descriptions[] = {"Inbox - Chrome", "News - Chrome", "pid 42"};
    const char *actions[] = {"focus 100", "focus 200", "focus 300"};
    for (size_t i = 0; i < 3 && i < rows.len; i++) {
        EXPECT_STR_EQ(buf_str(&rows.items[i].name), str_from(names[i]));
        EXPECT_STR_EQ(buf_str(&rows.items[i].description), str_from(descriptions[i]));
        EXPECT_STR_EQ(buf_str(&rows.items[i].action), str_from(actions[i]));
    }
    fzta_rows_drop(&rows);
    fzta_windows_drop(&ws);
}

TEST(start_menu_entries_that_are_programs) {
    EXPECT(fzta_is_program(STR("Notepad"), STR("Microsoft.WindowsNotepad_8wekyb3d8bbwe!App")));
    EXPECT(
        fzta_is_program(STR("OBS Studio"), STR("{6D809377-6AF0-444B-8957-A3773F02200E}\\obs-studio\\bin\\obs64.exe")));
    EXPECT(!fzta_is_program(STR("Site"), STR("https://example.com/")));
    EXPECT(!fzta_is_program(STR("Readme"), STR("C:\\Tools\\readme.txt")));
    EXPECT(!fzta_is_program(STR("Uninstall Thing"), STR("Thing.App")));
    EXPECT(!fzta_is_program(STR("Thing remover"), STR("C:\\Tools\\unins000.exe")));
    struct fzt_strings names = {0};
    struct fzt_strings ids = {0};
    fzt_strings_push(&names, STR("Notepad"));
    fzt_strings_push(&ids, STR("Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"));
    fzt_strings_push(&names, STR("Uninstall Notepad"));
    fzt_strings_push(&ids, STR("x"));
    fzt_strings_push(&names, STR("Notepad"));
    fzt_strings_push(&ids, STR("C:\\Windows\\notepad.exe"));
    struct fzta_rows rows = {0};
    fzta_program_rows_of(&names, &ids, &rows);
    EXPECT_EQ(rows.len, 2U);
    if (rows.len == 2) {
        EXPECT_STR_EQ(buf_str(&rows.items[0].name), STR("Notepad"));
        EXPECT_STR_EQ(buf_str(&rows.items[0].action),
                      STR("installed-app Notepad Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"));
        EXPECT_STR_EQ(buf_str(&rows.items[1].name), STR("Notepad (2)"));
        EXPECT_EQ(rows.items[1].description.len, 0U);
    }
    fzta_rows_drop(&rows);
    fzt_strings_drop(&ids);
    fzt_strings_drop(&names);
}

static bool describe_as_editor(str path, struct buf *out) {
    if (str_ends_with(path, STR("code.exe"))) {
        buf_put(out, STR("Visual Studio Code"));
        return true;
    }
    return false;
}

TEST(a_programs_window_is_found_by_path_title_or_description) {
    struct fzta_windows ws = {0};
    fzta_windows_push(&ws, 1, 1, STR("Spotify Premium"), STR("C:/Users/n/Spotify/Spotify.exe"), STR(""));
    fzta_windows_push(&ws, 2, 2, STR("main.c - repo"), STR("C:/Users/n/VS Code/code.exe"), STR(""));
    fzta_windows_push(&ws, 3, 3, STR("Steam"), STR(""), STR(""));
    str by_path[] = {STR("relative/spotify.exe"), STR("C:/users/n/spotify/SPOTIFY.EXE")};
#ifndef _WIN32
    // Elsewhere a path starts at /.
    by_path[1] = STR("/users/n/spotify/SPOTIFY.EXE");
    ws.items[0].program.len = 0;
    buf_put(&ws.items[0].program, STR("/Users/n/Spotify/Spotify.exe"));
#endif
    const struct fzta_window *w = fzta_window_for(&ws, STR("Spotify"), by_path, 2, describe_as_editor);
    EXPECT(w != nullptr && w->handle == 1);
    w = fzta_window_for(&ws, STR("Visual Studio Code"), nullptr, 0, describe_as_editor);
    EXPECT(w != nullptr && w->handle == 2);
    w = fzta_window_for(&ws, STR("Steam"), nullptr, 0, describe_as_editor);
    EXPECT(w != nullptr && w->handle == 3);
    EXPECT(fzta_window_for(&ws, STR("Discord"), nullptr, 0, describe_as_editor) == nullptr);
    fzta_windows_drop(&ws);
}

TEST(window_ids_parse_as_go_does) {
    const char *good[] = {"123", "0x1F", "0o17", "0b101", "017", "1_000", "+5"};
    const uint64_t want[] = {123, 31, 15, 5, 15, 1000, 5};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        struct fzta_cause err = {0};
        uint64_t h = 0;
        EXPECT_EQ(fzta_parse_window_id(str_from(good[i]), &h, &err), status_ok);
        EXPECT_EQ(h, want[i]);
        fzta_cause_drop(&err);
    }
    const char *bad[] = {"0", "", "abc", "_1", "1_", "1__0", "0x", "09", "18446744073709551616"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        struct fzta_cause err = {0};
        uint64_t h = 0;
        EXPECT_EQ(fzta_parse_window_id(str_from(bad[i]), &h, &err), status_failed);
        fzta_cause_drop(&err);
    }
    struct buf id = FZTA_BUF;
    fzta_window_id(18446744073709551615ULL, &id);
    EXPECT_STR_EQ(buf_str(&id), STR("18446744073709551615"));
    buf_drop(&id);
}

TEST(desktop_usage_is_checked_first) {
    struct buf text = FZTA_BUF;
    struct buf said = FZTA_BUF;
    struct fzt_strings args = {0};
    const char *names[] = {"focus", "launch", "installed-app", "show"};
    const char *want[] = {"usage: focus <window>", "usage: launch <name> <program> [arguments...]",
                          "usage: installed-app <name> <appid>", "usage: show <program> [arguments]"};
    for (size_t i = 0; i < 4; i++) {
        struct fzta_cause err = {0};
        EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(str_from(names[i])), &(struct fzta_ctx){0}, nullptr, &args,
                                   &said, &err),
                  status_failed);
        said_of(&err, &text);
        EXPECT_STR_EQ(buf_str(&text), str_from(want[i]));
    }
    buf_drop(&said);
    buf_drop(&text);
}
