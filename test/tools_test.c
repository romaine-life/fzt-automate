// A menu entry's tool:<name> is the installed package's program, which launch starts through the outsider door with a
// ! before it, and a name with none is refused in one line. The packages folder is a fake one in a folder of the
// test's own: ProgramFiles is this thread's, and the one package's program is a copy of this test, which, run as
// --fake-tool <file>, writes the file and ends. No program of the PC's is ever started.
#include "../src/fzta.h"
#include "check.h"

#include <string.h>

#define FAKE "fzta-fake-tool"

// This test run as the fake tool: it marks that it ran, with the words it was given.
static int as_fake_tool(const char *mark) {
    struct error why;
    return platform_file_write(str_from(mark), STR("ran"), &why) == status_ok ? 0 : 1;
}

#ifdef _WIN32
static bool said_has(const struct fzta_cause *c, const char *want) {
    struct buf text = FZTA_BUF;
    fzta_cause_text(c, &text);
    bool has = str_find(buf_str(&text), str_from(want)) < text.len;
    bool one_line = str_find(buf_str(&text), STR("\n")) == text.len;
    buf_drop(&text);
    return has && one_line;
}

// Waits for the outsider started from program to end, by the door's own records: its exit, at most 4 s.
static bool ended(str program, str mark) {
    struct platform_outsider_starts starts;
    platform_outsider_starts(alloc_heap(), &starts);
    uint32_t pid = 0;
    bool typed = false;
    for (size_t i = starts.len; i > 0 && pid == 0; i--) {
        if (!str_eq(buf_str(&starts.items[i - 1].program), program)) continue;
        pid = starts.items[i - 1].pid;
        // Its words as typed, each its own: the mark's path whole, never split by a shell.
        typed = str_find(buf_str(&starts.items[i - 1].line), mark) < starts.items[i - 1].line.len;
    }
    platform_outsider_starts_drop(&starts);
    CHECK(pid != 0);
    CHECK(typed);
    if (pid == 0) return false;
    struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct error why;
    // The watch takes a reference of its own; one that can't open the process finds it gone, ended already.
    bool done = platform_watch(pid, platform_queue_ref(q), &why) != status_ok;
    while (!done) {
        struct platform_input in;
        if (platform_queue_recv_ms(q, &in, 4000) != platform_recv_got) break;
        done = in.kind == platform_input_exited && platform_input_exited_pid(&in) == pid;
        platform_input_free(&in);
    }
    platform_queue_unref(q);
    return done;
}

static void launch_starts_an_installed_tool(str root) {
    struct buf current = FZTA_BUF;
    struct buf packages = FZTA_BUF;
    struct buf program = FZTA_BUF;
    struct buf self = FZTA_BUF;
    struct buf mark = FZTA_BUF;
    struct error why;
    platform_path_join(&packages, root, STR("packages"));
    platform_path_join(&current, buf_str(&packages), STR(FAKE "\\current"));
    platform_path_join(&program, buf_str(&current), STR(FAKE ".exe"));
    platform_path_join(&mark, root, STR("it ran.txt"));
    CHECK(platform_dir_create_all(buf_str(&current), &why) == status_ok);
    CHECK(platform_self_path(&self));
    CHECK(platform_file_copy(buf_str(&self), buf_str(&program), &why) == status_ok);

    // The tool's program and a file beside it, found in the fake packages folder alone.
    struct buf found = FZTA_BUF;
    struct fzta_cause err = {0};
    CHECK(fzta_tool_path(STR(FAKE), STR(""), &found, &err) == status_ok);
    CHECK(str_eq(buf_str(&found), buf_str(&program)));
    CHECK(fzta_tool_program(buf_str(&found)));
    buf_clear(&found);
    CHECK(fzta_tool_path(STR(FAKE), STR(FAKE ".exe"), &found, &err) == status_ok);
    CHECK(str_eq(buf_str(&found), buf_str(&program)));
    CHECK(fzta_cause_empty(&err));
    bool fake_only = str_starts_with(buf_str(&found), root) && fzta_tool_program(buf_str(&found));
    buf_drop(&found);

    // The menu's entry, as String Lab's is: launch starts it with its words typed, and says so with a !.
    struct buf line = FZTA_BUF;
    buf_put(&line, STR("launch 'fzt-automate test tool 5e1c' tool:" FAKE " --fake-tool "));
    fzta_quote_arg(buf_str(&mark), &line);
    struct fzta_step s;
    CHECK(fzta_resolve(buf_str(&line), &s, &err) == status_ok);
    CHECK(s.kind == fzta_step_builtin && s.args.len == 4);
    // Never a program of the PC's: only when the entry names the fake one.
    if (fake_only && s.kind == fzta_step_builtin && s.args.len == 4 &&
        str_eq(buf_str(&s.args.items[1]), buf_str(&program))) {
        struct fzta_ctx ctx = {STR("")};
        struct buf said = FZTA_BUF;
        enum status st = fzta_builtin_run(s.b, &ctx, nullptr, &s.args, &said, &err);
        CHECK(st == status_ok);
        CHECK(str_eq(buf_str(&said), STR("! started fzt-automate test tool 5e1c")));
        if (st == status_ok) {
            CHECK(ended(buf_str(&program), buf_str(&mark)));
            CHECK(platform_is_file(buf_str(&mark)));
        }
        buf_drop(&said);
    }
    fzta_step_drop(&s);
    fzta_cause_drop(&err);
    buf_drop(&line);
    buf_drop(&mark);
    buf_drop(&self);
    buf_drop(&program);
    buf_drop(&packages);
    buf_drop(&current);
}

static void a_missing_tool_is_refused_in_words(str root) {
    struct fzta_step s;
    struct fzta_cause err = {0};
    CHECK(fzta_resolve(STR("launch 'Nothing' tool:no-such-tool"), &s, &err) == status_failed);
    CHECK(said_has(&err, "tool:no-such-tool isn't installed here: there is no "));
    CHECK(said_has(&err, "no-such-tool.exe"));
    fzta_cause_drop(&err);
    // A word that would leave its package's folder names nothing.
    struct buf out = FZTA_BUF;
    CHECK(fzta_tool_path(STR(".."), STR(""), &out, &err) == status_failed);
    CHECK(said_has(&err, "names no installed tool"));
    fzta_cause_drop(&err);
    CHECK(fzta_tool_path(STR(FAKE), STR("..\\..\\x.exe"), &out, &err) == status_failed);
    fzta_cause_drop(&err);
    CHECK(out.len == 0);
    buf_drop(&out);
    // A program elsewhere is no installed tool's: launch hands it to the PC as before.
    struct buf other = FZTA_BUF;
    platform_path_join(&other, root, STR("x.exe"));
    CHECK(!fzta_tool_program(buf_str(&other)));
    buf_drop(&other);
}
#endif

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--fake-tool") == 0) return as_fake_tool(argv[2]);
#ifdef _WIN32
    struct buf root = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    platform_temp_dir(&root);
    buf_format(&leaf, "fzta-tools-%u", (unsigned)platform_process_id());
    struct buf dir = FZTA_BUF;
    platform_path_join(&dir, buf_str(&root), buf_str(&leaf));
    // The packages folder is this test's: ProgramFiles names its folder, for this thread.
    const struct platform_env_var env[] = {{STR("ProgramFiles"), buf_str(&dir)}};
    platform_thread_env_set(env, 1);
    struct buf seen = FZTA_BUF;
    CHECK(platform_env(platform_env_program_files, &seen) && str_eq(buf_str(&seen), buf_str(&dir)));
    if (str_eq(buf_str(&seen), buf_str(&dir))) {
        launch_starts_an_installed_tool(buf_str(&dir));
        a_missing_tool_is_refused_in_words(buf_str(&dir));
    }
    buf_drop(&seen);
    platform_thread_env_set(nullptr, 0);
    platform_jobs_finish();
    platform_outsider_starts_finish();
    struct error why;
    (void)platform_dir_remove_all(buf_str(&dir), &why);
    buf_drop(&dir);
    buf_drop(&leaf);
    buf_drop(&root);
#endif
    return check_end("tools_test");
}
