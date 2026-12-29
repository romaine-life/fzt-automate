// A built-in is an at command fzt-automate runs itself, with no process (Go: builtins.go). A menu
// entry names one as the first word of its action ("lights off 30", "folder:windows"); the same
// name is a subcommand (`fzt-automate lights off 30`).
//
// The table is whole; a built-in whose body isn't ported yet says so when run or listed (ORD-412).
#include <platform/file.h>
#include <platform/tty.h>

#include "fzta.h"

// In name order, as the Rust's BTreeMap kept them.
static const struct fzta_builtin all[] = {
    {"ambience-background", "", "turn each tab's ambience effect behind it on or off", .runs = true,
     .run = fzta_ambience_background},
    {"claude", "[--resume [<session id> | <words>]]", "start Claude in this folder, or resume a past session",
     .terminal = true, .runs = true, .run = fzta_claude},
    {"claude-search", "[words]", "search every past Claude session and open the one picked in the PC's editor",
     .terminal = true, .runs = true, .run = fzta_claude_search},
#ifdef _WIN32
    {"explore", "", "pick a folder, then open it in Explorer", .terminal = true, .runs = true, .run = fzta_explore},
#else
    {"explore", "", "open this folder in the PC's file manager", .runs = true, .run = fzta_explore},
#endif
    {"fnlock", "", "turn Fn lock on for the Logitech K400+ keyboards", .runs = true, .run = fzta_fn_lock},
    {"focus", "<window>", "switch to a window the windows folder listed", .runs = true, .run = fzta_focus},
    {"fzt-files", "[rename|move|copy|delete <path> | new-folder [<folder>]]",
     "open, rename, move, copy or delete a file or folder, or make a folder: each step is asked for", .terminal = true,
     .runs = true, .run = fzta_files},
    {"gitprune", "",
     "delete the local branches whose commits are also on a remote as of the last fetch, in main or in the branch checked out, in the tab's repo",
     .runs = true, .run = fzta_git_prune},
    {"gitrepo", "", "open the tab's repo where it is kept: on Forgejo while that leads, or GitHub", .runs = true, .run = fzta_git_repo},
    {"installed-app", "<name> <appid>",
     "switch to an app from Windows' installed-apps list, or open it (the programs folder's rows)", .runs = true,
     .run = fzta_installed_app},
    {"launch", "<name> <program> [arguments...]",
     "switch to a program's window, or start it: a tool:, a path or a link", .runs = true, .run = fzta_launch},
    {"launch-claude", "[start-folder]",
     "pick one of ix's repos (or a folder), then start Claude there in this tab",
     .terminal = true, .runs = true, .run = fzta_launch_claude},
    {"lights", "on | off [30|60|120] | night [warm|red|amber|blue] [minutes]",
     "the living room lights: motion-controlled, held off for a while, or night mode", .runs = true,
     .run = fzta_lights},
    {FZTA_MENU_DELETE, "", "pick an entry of the menu and delete it, from every PC; its older versions stay in git",
     .terminal = true, .runs = true, .run = fzta_menu_delete},
    {"music", "toggle | next | previous",
     "pause the music that plays, the house's own or this PC's Spotify, or let it go on; or change its song",
     .runs = true, .run = fzta_music},
    {"ollama-running", "", "folder: the ollama models running now; picking one stops it", .lists = true,
     .rows = fzta_ollama_rows},
    {"programs", "", "folder: every program in Windows' installed-apps list", .lists = true, .rows = fzta_program_rows},
    {"reboot", "", "folder: restarting this PC, one pick inside it so no search can start it", .lists = true,
     .rows = fzta_reboot_rows},
    {"restart-fzt-picker", "", "restart fzt-picker, the file-dialog injector, on its current release", .runs = true,
     .run = fzta_restart_fzt_picker},
    {"resume-claude", "[<session id> | <words>]",
     "pick a past Claude session of any PC from a list, searched for the words, or name one; it goes on in this tab",
     .terminal = true, .runs = true, .run = fzta_resume_claude},
    {"strip-do", "<what> <session> <of what> [<which>]", "what a row of the strip-folder does", .runs = true,
     .closes = true, .run = fzta_strip_do},
    {"strip-folder", "[<part> [<which>]]",
     "folder: the strip of the Claude conversation in this tab: its PRs, work packages and follow-ups", .lists = true,
     .rows = fzta_strip_rows},
    {"windows", "", "folder: every open window, on every virtual desktop, most recent first, named by its program",
     .lists = true, .searched = true, .rows = fzta_window_rows},
    {"work-on-app", "claude [<tab>]", "start Claude in the repo of the app running in the tab you came from",
     .terminal = true, .runs = true, .origin = true, .run = fzta_work_on_app},
    {"workspace", "remove <path> | reset", "change the workspace's repos", .runs = true,
     .run = fzta_workspace},
    {"workspaces", "", "folder: the workspace, opened in VS Code", .lists = true,
     .rows = fzta_workspace_rows},
    {"ws-entries", "", "folder: the workspace's repos, picking one removes it", .lists = true,
     .rows = fzta_ws_entry_rows},
};

enum : size_t { BUILTIN_COUNT = sizeof all / sizeof all[0] };

const struct fzta_builtin *fzta_builtin_find(str name) {
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        if (str_eq(str_from(all[i].name), name)) return &all[i];
    }
    return nullptr;
}

const struct fzta_builtin *fzta_builtin_bare(str name) {
    const struct fzta_builtin *b = fzta_builtin_find(name);
    return b;
}

void fzta_builtin_list(struct buf *out) {
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        struct buf head = FZTA_BUF;
        buf_format(&head, "%s %s", all[i].name, all[i].usage);
        str h = buf_str(&head);
        while (h.len > 0 && h.ptr[h.len - 1] == ' ') h.len--;
        // Rust's {:<40} pads by characters; every head here is ASCII.
        buf_format(out, "  %-40.*s %s\n", (int)h.len, h.ptr, all[i].about);
        buf_drop(&head);
    }
}

void fzta_rows_drop(struct fzta_rows *rows) {
    for (size_t i = 0; i < rows->len; i++) {
        buf_drop(&rows->items[i].name);
        buf_drop(&rows->items[i].description);
        buf_drop(&rows->items[i].action);
    }
    FZT_LIST_DROP(rows);
}

void fzta_rows_push(struct fzta_rows *rows, str name, str description, str action) {
    struct fzta_row *r = FZT_PUSH(rows);
    *r = (struct fzta_row){FZTA_BUF, FZTA_BUF, FZTA_BUF};
    buf_put(&r->name, name);
    buf_put(&r->description, description);
    buf_put(&r->action, action);
}

STATUS enum status fzta_usage_error(struct fzta_cause *err, const char *name) {
    const struct fzta_builtin *b = fzta_builtin_find(str_from(name));
    fzta_failf(err, "usage: %s %s", name, b != nullptr ? b->usage : "");
    return status_failed;
}

STATUS enum status fzta_builtin_run(const struct fzta_builtin *b, const struct fzta_ctx *ctx,
                                    const struct fzta_writer *out, const struct fzt_strings *args, struct buf *said,
                                    struct fzta_cause *err) {
    return b->run(ctx, out, args, said, err);
}

STATUS enum status fzta_builtin_rows(const struct fzta_builtin *b, const struct fzta_ctx *ctx,
                                     const struct fzt_strings *args, struct fzta_rows *out, struct fzta_cause *err) {
    return b->rows(ctx, args, out, err);
}

static void write_stdout(void *self, str bytes) {
    (void)self;
    fzta_print(bytes);
}

// A built-in's failure, logged, and said on standard error.
static int failed(const struct fzta_builtin *b, str dir, struct fzta_cause *c, str otherwise) {
    fzta_said_or(c, otherwise);
    fzta_fail(c, str_from(b->name));
    struct buf screen = FZTA_BUF;
    fzta_log_failure(STR(""), str_from(b->name), dir, c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
    return 1;
}

// A built-in's sentence as it ends: printed, and on the window too from a pane of its own, which goes with the run.
static void say_ended(const char *name, struct buf *said) {
    if (said->len == 0) return;
    struct buf client = FZTA_BUF;
    struct fzta_cause no_window = {0};
    if (fzta_is_pane_app() && fzta_caller_client(&client, &no_window) == status_ok) {
        fzta_tell_ended(buf_str(&client), str_from(name), buf_str(said));
    }
    fzta_cause_drop(&no_window);
    buf_drop(&client);
    buf_put_byte(said, '\n');
    fzta_print(buf_str(said));
}

int fzta_run_subcommand(const struct fzta_builtin *b, const str *args, size_t count) {
    struct buf dir = FZTA_BUF;
    struct error why;
    if (platform_current_dir(&dir, &why) != status_ok) buf_clear(&dir);
    struct fzta_ctx ctx = {.dir = buf_str(&dir)};
    struct fzt_strings list = {0};
    for (size_t i = 0; i < count; i++) fzt_strings_push(&list, args[i]);
    struct fzta_cause c = {0};
    int code = 1;
    if (b->lists) {
        if (platform_tty_stdout_is_terminal()) {
            struct buf command = FZTA_BUF;
            buf_put(&command, str_from(b->name));
            for (size_t i = 0; i < count; i++) {
                buf_put_byte(&command, ' ');
                buf_put(&command, args[i]);
            }
            code = fzta_run_folder(fzt_trim_space(buf_str(&command)));
            buf_drop(&command);
        } else {
            struct fzta_rows rows = {0};
            if (fzta_builtin_rows(b, &ctx, &list, &rows, &c) != status_ok) {
                code = failed(b, buf_str(&dir), &c, STR("it couldn't list anything"));
            } else {
                struct buf text = FZTA_BUF;
                for (size_t i = 0; i < rows.len; i++) {
                    buf_format(&text, "%.*s\t%.*s\t%.*s\n", (int)rows.items[i].name.len, rows.items[i].name.ptr,
                               (int)rows.items[i].description.len, rows.items[i].description.ptr,
                               (int)rows.items[i].action.len, rows.items[i].action.ptr);
                }
                fzta_print(buf_str(&text));
                buf_drop(&text);
                code = 0;
            }
            fzta_rows_drop(&rows);
        }
    } else if (b->runs) {
        struct fzta_writer out = {.write = write_stdout};
        struct buf said = FZTA_BUF;
        if (fzta_builtin_run(b, &ctx, &out, &list, &said, &c) != status_ok) {
            code = failed(b, buf_str(&dir), &c, STR("it failed"));
        } else {
            say_ended(b->name, &said);
            code = 0;
        }
        buf_drop(&said);
    }
    fzta_cause_drop(&c);
    fzt_strings_drop(&list);
    buf_drop(&dir);
    return code;
}

int fzta_run_typed(const char *name, fzta_typed_fn body, const void *values) {
    const struct fzta_builtin *b = fzta_builtin_find(str_from(name));
    struct buf dir = FZTA_BUF;
    struct error why;
    if (platform_current_dir(&dir, &why) != status_ok) buf_clear(&dir);
    struct fzta_ctx ctx = {.dir = buf_str(&dir)};
    struct fzta_writer out = {.write = write_stdout};
    struct buf said = FZTA_BUF;
    struct fzta_cause c = {0};
    int code = 0;
    enum status st = body(&ctx, &out, values, &said, &c);
    if (st != status_ok) {
        code = b != nullptr ? failed(b, buf_str(&dir), &c, STR("it failed")) : 1;
    } else {
        say_ended(name, &said);
    }
    buf_drop(&said);
    fzta_cause_drop(&c);
    buf_drop(&dir);
    return code;
}
