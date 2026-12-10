// A built-in is an at command fzt-automate runs itself, with no process (Go: builtins.go). A menu
// entry names one as the first word of its action ("lights off 30", "folder:windows"); the same
// name is a subcommand (`fzt-automate lights off 30`).
//
// The table is whole; each built-in's body comes with the port's later chunks (ORD-412), and until
// then running one says it isn't ported yet.
#include <platform.h>

#include "fzta.h"

// In name order, as the Rust's BTreeMap kept them.
static const struct fzta_builtin all[] = {
    {"claude-search", "[words]", "search every past Claude session and open the one picked in VS Code", .terminal = true,
     .runs = true},
    {"explore", "", "pick a folder, then open it in Explorer", .terminal = true, .runs = true},
    {"fnlock", "", "turn Fn lock on for the Logitech K400+ keyboards", .runs = true},
    {"focus", "<window>", "switch to a window the windows folder listed", .runs = true},
    {"gitprune", "", "delete every local branch but main and the one checked out, in the tab's repo", .runs = true},
    {"gitrepo", "", "open the tab's repo on GitHub", .runs = true},
    {"hubitat-device", "create <name> [type] [auto-off seconds] | update <id> <auto-off seconds>",
     "create or change a Hubitat virtual device, through the LocalDeviceCreatorAPI app", .runs = true},
    {"installed-app", "<name> <appid>",
     "switch to an app from Windows' installed-apps list, or open it (the programs folder's rows)", .runs = true},
    {"launch", "<name> <program> [arguments...]", "switch to a program's window, or start it: a tool:, a path or a link",
     .runs = true},
    {"launch-claude", "[start-folder]",
     "pick a repo from Forgejo (or a folder), then start the Claude app state.json names there in this tab",
     .terminal = true, .runs = true},
    {"launch-codex", "[start-folder]", "pick a repo from Forgejo (or a folder), then start Codex in this tab",
     .terminal = true, .runs = true},
    {"launch-opencode", "[start-folder]",
     "pick a repo from Forgejo (or a folder), then start OpenCode with the Anthropic API key in this tab",
     .terminal = true, .runs = true},
#ifdef _WIN32
    {"lights", "on | off [30|60|120] | night [warm|red|amber|blue] [minutes]",
     "the living room lights: motion-controlled, held off for a while, or night mode", .runs = true},
#endif
    {"ollama-running", "", "folder: the ollama models running now; picking one stops it", .lists = true},
    {"programs", "", "folder: every program in Windows' installed-apps list", .lists = true},
    {"reboot", "", "folder: restarting this PC, one pick inside it so no search can start it", .lists = true},
    {"restart-fzt-picker", "", "restart fzt-picker, the file-dialog injector, on its current release", .runs = true},
    {"resume-claude", "[<session id> [--chrome]]",
     "pick a past Claude session on this PC by its name, or name one, then resume it in this tab", .terminal = true,
     .runs = true},
    {"resume-codex", "", "find and resume a past Codex session, across all folders", .terminal = true, .runs = true},
    {"show", "<program> [arguments]", "run a program in its own tab and keep its output there until Enter",
     .terminal = true, .runs = true, .prefixed = true},
    {"windows", "", "folder: every open window, on every virtual desktop, most recent first, named by its program",
     .lists = true, .searched = true},
    {"work-on-app", "claude|codex", "start an agent in the repo of the app running in the tab you came from",
     .terminal = true, .runs = true},
    {"workspace", "load|inject|clone <profile> | remove <path> | reset", "change the workspace's repos", .runs = true},
    {"workspaces", "", "folder: the workspace and every profile, each opened in VS Code", .lists = true},
    {"ws-entries", "", "folder: the workspace's repos, picking one removes it", .lists = true},
    {"ws-profiles", "load|inject|clone", "folder: the workspace profiles, picking one loads, adds or replaces its repos",
     .lists = true},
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
    return b != nullptr && !b->prefixed ? b : nullptr;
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

int fzta_run_subcommand(const struct fzta_builtin *b, const str *args, size_t count) {
    (void)args;
    (void)count;
    struct buf dir = FZTA_BUF;
    struct error why;
    if (platform_current_dir(&dir, &why) != status_ok) buf_clear(&dir);
    struct fzta_cause c = {0};
    fzta_fail(&c, STR("it isn't ported to C yet (ORD-412)"));
    fzta_said_or(&c, b->lists ? STR("it couldn't list anything") : STR("it failed"));
    fzta_fail(&c, str_from(b->name));
    struct buf screen = FZTA_BUF;
    fzta_log_failure(STR(""), str_from(b->name), buf_str(&dir), &c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
    fzta_cause_drop(&c);
    buf_drop(&dir);
    return 1;
}
