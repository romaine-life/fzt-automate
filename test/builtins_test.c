// The built-ins' tests (the Rust's builtin_misc, builtin_net and builtin_desktop tests, and what
// the port adds): requests and rows built from arguments and answers, and what waits on a door.
// Nothing here starts a program or reaches a service.
#include "../src/fzta.h"

#include <ammon_test.h>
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
    const char *lists[] = {"windows", "programs"};
    for (size_t i = 0; i < 2; i++) {
        struct fzta_cause err = {0};
        struct fzta_rows rows = {0};
        EXPECT_EQ(fzta_builtin_rows(fzta_builtin_find(str_from(lists[i])), &(struct fzta_ctx){0}, &args, &rows, &err),
                  status_failed);
        said_of(&err, &text);
        EXPECT_CONTAINS(buf_str(&text), "wait on a door in ix/platform (ORD-166)");
        fzta_rows_drop(&rows);
    }
    struct fzta_cause err = {0};
    fzt_strings_push(&args, STR("123"));
    EXPECT_EQ(fzta_builtin_run(fzta_builtin_find(STR("focus")), &(struct fzta_ctx){0}, nullptr, &args, &said, &err),
              status_failed);
    said_of(&err, &text);
    EXPECT_CONTAINS(buf_str(&text), "a window is switched to");
    fzt_strings_drop(&args);
    buf_drop(&said);
    buf_drop(&text);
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
