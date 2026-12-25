// fzt-automate's command line (Go: entry.go and typed_folder.go; the Rust's lib.rs and entry.rs):
// the menu in a terminal, its sync, the menu app (serve.c), its version, its
// help, and a built-in by name.
//
// A pick the one-shot menu runs here is a built-in, run in this process, or a program. The Rust
// ran a program attached to this terminal; here, in a pane of the world, it opens as a tab of its
// own right after this one, as the main menu's takeover does, and outside one it fails clearly: a
// program attached to this terminal waits on a door to it (ORD-166). With --run, in the pane the
// menu is the program of, the world restarts the pane as the pick, as the Rust did.
#include <buildinfo.h>
#include <language.h>
#include <platform/file.h>
#include <platform/system.h>
#include <platform/tty.h>

#include "fzta.h"

void fzta_print(str text) {
    struct error ignored;
    (void)platform_stdout_write(text, &ignored);
}

void fzta_eprint(str text) {
    struct error ignored;
    (void)platform_stderr_write(text, &ignored);
}

void fzta_config_dir(struct buf *out) {
    platform_fzt_config_dir(out);
}

str fzta_version(void) {
    str tag = buildinfo_tag();
    return tag.len == 0 ? STR("dev") : tag;
}

void fzta_command_name(str arg0, struct buf *out) {
    size_t start = 0;
    for (size_t i = 0; i < arg0.len; i++) {
        if (arg0.ptr[i] == '/' || arg0.ptr[i] == '\\') start = i + 1;
    }
    struct buf name = FZTA_BUF;
    buf_put(&name, str_slice(arg0, start, arg0.len - start));
    for (size_t i = 0; i < name.len; i++) {
        if (name.ptr[i] >= 'A' && name.ptr[i] <= 'Z') name.ptr[i] = (char)(name.ptr[i] - 'A' + 'a');
    }
    str n = buf_str(&name);
    if (str_ends_with(n, STR(".exe"))) n.len -= 4;
    buf_put(out, n);
    buf_drop(&name);
}

// A failure of name logged (fzta_log_line_failure), line what was run in cwd, and printed on standard
// error as the screen shows it.
static void report_named(str dir, str name, str line, str cwd, struct fzta_cause *c) {
    struct buf screen = FZTA_BUF;
    fzta_log_line_failure(dir, name, line, cwd, c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
}

static void report(str dir, str line, str cwd, struct fzta_cause *c) {
    report_named(dir, fzta_line_command(line), line, cwd, c);
}

static void current_dir(struct buf *out) {
    struct error ignored;
    if (platform_current_dir(out, &ignored) != status_ok) buf_clear(out);
}

// Waits for Enter when standard input is a terminal, so a message stays readable when the shell
// wrapper closes the window (Go: tui.PauseIfInteractive). The Rust asked whether standard error
// was a terminal; there is no such question here, and Enter comes on standard input.
static void pause_if_interactive(void) {
    if (!platform_tty_is_terminal()) return;
    fzta_eprint(STR("\nPress Enter to continue..."));
    for (;;) {
        char c[64];
        size_t got = 0;
        struct error why;
        if (platform_tty_read_stdin(c, sizeof c, &got, &why) != status_ok || got == 0) return;
        for (size_t i = 0; i < got; i++) {
            if (c[i] == '\n' || c[i] == '\r') return;
        }
    }
}

// --- One-shot picks (run_here) -------------------------------------------------------------------

void fzta_respawn_request_drop(struct fzta_respawn_request *r) {
    if (r->argv != nullptr) ALLOC_DROP(alloc_heap(), r->argv, r->argc);
    if (r->run != nullptr) lang_free(alloc_heap(), &lang_app_run_desc, r->run);
    fzt_strings_drop(&r->texts);
    *r = (struct fzta_respawn_request){0};
}

STATUS enum status fzta_respawn_pick_request(uint32_t pane, str dir, const struct fzta_step *s,
                                             struct fzta_respawn_request *out, struct fzta_cause *err) {
    *out = (struct fzta_respawn_request){0};
    struct fzt_strings argv = {0};
    if (fzta_takeover_program(s, &argv, err) != status_ok) {
        fzt_strings_drop(&argv);
        return status_failed;
    }
    out->run = fzta_takeover_run(s, &argv);
    // Every word kept first, so none moves once pointed to.
    for (size_t i = 0; i < argv.len; i++) fzt_strings_push(&out->texts, buf_str(&argv.items[i]));
    fzt_strings_push(&out->texts, dir);
    fzt_strings_drop(&argv);
    out->argc = out->texts.len - 1;
    out->argv = out->argc > 0 ? ALLOC(alloc_heap(), str, out->argc) : nullptr;
    for (size_t i = 0; i < out->argc; i++) out->argv[i] = buf_str(&out->texts.items[i]);
    out->program = (struct lang_program){
        .argv = {out->argv, out->argc},
        .working_directory = buf_str(&out->texts.items[out->argc]),
    };
    out->pane = pane;
    out->native = fzta_step_native(s);
    return status_ok;
}

// Whether a pane can run s: an app of ix's, and no other program (kb c-world-strangers-enforced).
STATUS static enum status pane_runs(const struct fzta_step *s, struct fzta_cause *err) {
    if (s->kind != fzta_step_program || s->role) return status_ok;
    str name = buf_str(&s->args.items[0]);
    if (lang_self_is_name(name)) return status_ok;
    struct buf path = FZTA_BUF;
    if (fzta_program_path(name, &path, err) == status_ok) {
        fzta_failf(err, "%.*s isn't an app of ix's: type it in the shell", (int)name.len, name.ptr);
    }
    buf_drop(&path);
    return status_failed;
}

STATUS enum status fzta_become(uint32_t pane, const struct fzta_step *s, struct fzta_cause *err) {
    struct buf dir = FZTA_BUF;
    current_dir(&dir);
    struct buf label = FZTA_BUF;
    fzta_step_label(s, &label);
    struct fzta_respawn_request req = {0};
    // Asked first: the world ends what the pane runs before it finds that it can't start the other.
    enum status st = pane_runs(s, err);
    if (st == status_ok) st = fzta_respawn_pick_request(pane, buf_str(&dir), s, &req, err);
    if (st == status_ok) st = fzta_respawn_here(&req, buf_str(&label), err);
    fzta_respawn_request_drop(&req);
    buf_drop(&label);
    buf_drop(&dir);
    return st;
}

static int become_pick(str line, uint32_t pane, const struct fzta_step *s) {
    struct fzta_cause err = {0};
    int code = fzta_become(pane, s, &err) == status_ok ? 0 : 1;
    if (code != 0) report(STR(""), line, STR(""), &err);
    fzta_cause_drop(&err);
    return code;
}

STATUS enum status fzta_respawn_here(struct fzta_respawn_request *req, str name, struct fzta_cause *err) {
    // Respawning the native pane this run is the program of asks this run to end: the pane is the new program's then,
    // as the shell's exec leaves its own (ORD-1050). The call returns all the same, with the pane started again.
    if ((req->run != nullptr ? fzta_core_respawn_run(req->pane, req->run, err)
                             : fzta_core_respawn(req->pane, &req->program, req->native, err)) == status_ok) {
        return status_ok;
    }
    struct buf said = FZTA_BUF;
    buf_format(&said, "the world couldn't start %.*s in this tab", (int)name.len, name.ptr);
    fzta_fail(err, buf_str(&said));
    buf_drop(&said);
    return status_failed;
}

STATUS enum status fzta_open_tab(struct fzta_tab_request *req, str name, struct fzta_cause *err) {
    if (fzta_core_open_tab(req, err) == status_ok) return status_ok;
    struct buf said = FZTA_BUF;
    buf_format(&said, "the world couldn't open %.*s", (int)name.len, name.ptr);
    fzta_fail(err, buf_str(&said));
    buf_drop(&said);
    return status_failed;
}

// Brings a system app's tab to client, the terminal this runs in.
static int open_app_here(str line, str client, const struct fzta_step *s) {
    struct fzta_cause err = {0};
    int code = 1;
    if (fzta_open_system_session(&err) == status_ok) {
        struct fzta_tab_request req;
        fzta_app_request(client, s, &req);
        if (fzta_open_tab(&req, buf_str(&s->app), &err) == status_ok) code = 0;
        fzta_tab_request_drop(&req);
    }
    if (code != 0) report(STR(""), line, STR(""), &err);
    fzta_cause_drop(&err);
    return code;
}

// A program picked in a shell opens as a tab right after this pane's, for the terminal showing it,
// in this process's folder; outside a pane of the world it fails clearly.
static int open_program_here(str line, struct fzta_step *s) {
    struct buf dir = FZTA_BUF;
    current_dir(&dir);
    struct fzta_cause err = {0};
    int code = 0;
    if (fzta_open_after_here(buf_str(&dir), s, lang_keep_failed, &err) != status_ok) {
        report(STR(""), line, buf_str(&dir), &err);
        code = 1;
    }
    fzta_cause_drop(&err);
    buf_drop(&dir);
    return code;
}

STATUS enum status fzta_open_after_here(str dir, struct fzta_step *s, enum lang_keep hold, struct fzta_cause *err) {
    struct buf label = FZTA_BUF;
    fzta_step_label(s, &label);
    struct fzta_caller caller;
    struct buf client = FZTA_BUF;
    struct buf tab = FZTA_BUF;
    enum status st = status_failed;
    if (fzta_caller_pane(&caller, err) != status_ok) {
        fzta_cause_drop(err);
        fzta_failf(err,
                   "%.*s runs attached to a terminal only in a pane of the world, as a tab after this one: outside "
                   "one it waits on a door to this terminal (ORD-166)",
                   (int)label.len, label.ptr);
    } else if (!caller.has_tab) {
        fzta_failf(err, "the world didn't say which tab this is");
    } else if (fzta_caller_client(&client, err) == status_ok && pane_runs(s, err) == status_ok) {
        buf_format(&tab, "@%u", (unsigned)caller.tab);
        buf_clear(&s->dir);
        buf_put(&s->dir, dir);
        struct fzta_tab_request req;
        if (fzta_takeover_request(buf_str(&tab), buf_str(&client), s, &req, err) == status_ok) {
            if (s->app.len == 0) req.program.keep = hold;
            st = fzta_open_tab(&req, buf_str(&label), err);
        }
        fzta_tab_request_drop(&req);
    }
    buf_drop(&tab);
    buf_drop(&client);
    buf_drop(&label);
    return st;
}

STATUS enum status fzta_start_here(str dir, struct fzta_step *s, enum lang_keep hold, struct fzta_cause *err) {
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok || !caller.own) {
        fzta_cause_drop(err);
        return fzta_open_after_here(dir, s, hold, err);
    }
    struct buf label = FZTA_BUF;
    fzta_step_label(s, &label);
    struct fzta_respawn_request req = {0};
    enum status st = fzta_respawn_pick_request(caller.pane, dir, s, &req, err);
    if (st == status_ok) {
        req.program.keep = hold;
        st = fzta_respawn_here(&req, buf_str(&label), err);
    }
    fzta_respawn_request_drop(&req);
    buf_drop(&label);
    return st;
}

bool fzta_run_here(str line, bool run_all, int *code) {
    struct fzta_step s;
    struct fzta_cause err = {0};
    if (fzta_resolve(line, &s, &err) != status_ok) {
        fzta_fail(&err, STR("it can't run"));
        report(STR(""), line, STR(""), &err);
        fzta_cause_drop(&err);
        *code = 1;
        return true;
    }
    struct buf client = FZTA_BUF;
    struct fzta_caller caller = {0};
    bool app_here = s.app.len > 0 && fzta_caller_client(&client, &err) == status_ok;
    fzta_cause_drop(&err);
    bool become = !app_here && run_all && fzta_caller_pane(&caller, &err) == status_ok && caller.own;
    if (app_here) {
        *code = open_app_here(line, buf_str(&client), &s);
    } else if (become) {
        *code = become_pick(line, caller.pane, &s);
    } else if (s.kind == fzta_step_builtin) {
        str *args = fzta_strs_of(&s.args);
        *code = fzta_run_subcommand(s.b, args, s.args.len);
        fzta_strs_free(args, s.args.len);
    } else {
        *code = open_program_here(line, &s);
    }
    fzta_cause_drop(&err);
    buf_drop(&client);
    fzta_step_drop(&s);
    return true;
}

void fzta_pick_line(const struct fzt_terminal_pick *pick, struct buf *out) {
    if (pick->has_item) {
        const struct fzt_item *item = &pick->item;
        if (str_eq(buf_str(&pick->kind), STR("input")) && item->input.len > 0) {
            (void)fzta_classify(item, buf_str(&pick->text), true, out);
            return;
        }
        if (str_eq(buf_str(&pick->kind), STR("select")) && item->has_action) {
            buf_put(out, buf_str(&item->action_target));
            return;
        }
    }
    buf_put(out, buf_str(&pick->output));
}

// The pick was made in this run's tab.
static void picked_here(struct fzta_picked *picked) {
    struct fzta_caller caller;
    struct fzta_cause ignored = {0};
    if (fzta_caller_pane(&caller, &ignored) == status_ok && caller.has_tab) {
        buf_format(&picked->tab, "@%u", (unsigned)caller.tab);
    }
    fzta_cause_drop(&ignored);
}

// Runs a picked row's line as fzta_run_here, and tells the pick, which is taken.
static bool run_picked(struct fzta_picked *picked, str line, bool run_all, int *code) {
    bool here = fzta_run_here(line, run_all, code);
    fzta_log_pick(picked, !here ? STR("") : *code == 0 ? STR("worked") : *code == 130 ? STR("stopped") : STR("failed"),
                  nullptr);
    return here;
}

int fzta_run_folder(str command) {
    struct fzta_folders f;
    fzta_folders_init(&f);
    fzta_folders_add(&f, STR(""), command);
    struct fzt_items items = {0};
    f.provider.load_children(f.provider.self, STR(""), &items);
    for (size_t i = 0; i < items.len; i++) items.items[i].parent_idx = -1;
    int code = 0;
    if (items.len == 0) {
        struct buf line = FZTA_BUF;
        buf_format(&line, "%.*s: nothing to list\n", (int)command.len, command.ptr);
        fzta_eprint(buf_str(&line));
        buf_drop(&line);
        fzt_items_drop(&items);
        fzta_folders_drop(&f);
        return 1;
    }
    struct fzt_config cfg = {.border = true, .hide_palette = true, .provider = &f.provider};
    fzt_set(&cfg.title, command);
    struct fzt_terminal_pick pick = {0};
    struct error why;
    if (fzt_terminal_run(&items, &cfg, buildinfo_version(), &pick, &why) != status_ok) {
        struct fzta_cause err = {0};
        fzta_detail(&err, error_text(&why));
        struct buf said = FZTA_BUF;
        buf_format(&said, "%.*s: the picker couldn't draw in this terminal", (int)command.len, command.ptr);
        fzta_fail(&err, buf_str(&said));
        buf_drop(&said);
        report(STR(""), command, STR(""), &err);
        fzta_cause_drop(&err);
        code = 1;
    } else if (str_eq(buf_str(&pick.kind), STR("select")) && pick.has_item && pick.item.has_action) {
        struct fzta_picked picked = fzta_picked_row(&pick.item, false);
        buf_put(&picked.row, fzta_line_command(command));
        picked_here(&picked);
        if (!run_picked(&picked, buf_str(&pick.item.action_target), true, &code)) code = 0;
    } else {
        code = 130;
    }
    fzt_terminal_pick_drop(&pick);
    fzta_folders_drop(&f);
    return code;
}

// --- The menu ------------------------------------------------------------------------------------

// A sync the person asked for, and how it went: the ask's own, as it may be left.
struct asked_sync {
    struct buf dir;
    struct buf said;
};

static void asked_sync_run(void *self) {
    struct asked_sync *s = self;
    struct fzta_cause c = {0};
    size_t count = 0;
    int64_t version = 0;
    if (fzta_sync_menu(buf_str(&s->dir), &count, &version, &c) != status_ok) {
        fzta_sync_said(&c, buf_str(&s->dir), &s->said);
    } else {
        buf_format(&s->said, "synced %zu entries \xE2\x80\x94 reopen to see menu", count);
    }
    fzta_cause_drop(&c);
}

static void asked_sync_drop(void *self) {
    struct asked_sync *s = self;
    buf_drop(&s->dir);
    buf_drop(&s->said);
    ALLOC_DROP(alloc_heap(), s, 1);
}

static void terminal_sync(str cfg_dir) {
    struct asked_sync *s = ALLOC(alloc_heap(), struct asked_sync, 1);
    *s = (struct asked_sync){.dir = FZTA_BUF, .said = FZTA_BUF};
    buf_put(&s->dir, cfg_dir);
    if (!fzta_waited(STR("syncing the menu"), s, asked_sync_run, asked_sync_drop)) {
        fzta_eprint(STR(FZTA_WAIT_LEFT "\n"));
        return;
    }
    buf_put_byte(&s->said, '\n');
    fzta_eprint(buf_str(&s->said));
    asked_sync_drop(s);
}

// The menu in a tab of its own.
static int tab_menu(const struct fzta_menu_options *o, str cfg_dir, const struct fzta_caller *own) {
    struct buf out = FZTA_BUF;
    struct buf errout = FZTA_BUF;
    fzta_reach_begin();
    int code = fzta_main_menu(o, cfg_dir, STR(""), nullptr, own, &out, &errout);
    fzta_reach_end();
    if (errout.len > 0) fzta_eprint(buf_str(&errout));
    buf_drop(&errout);
    buf_drop(&out);
    return code;
}

// The menu in the terminal this runs in: its pick printed for the at wrapper, or run here.
static int terminal_menu(const struct fzta_menu_options *o, str cfg_dir) {
    struct fzta_caller caller = {0};
    struct fzta_cause outside = {0};
    const bool own = o->run_all && fzta_caller_pane(&caller, &outside) == status_ok && caller.own;
    fzta_cause_drop(&outside);
    if (own) return tab_menu(o, cfg_dir, &caller);
    struct fzta_folders folders;
    fzta_folders_init(&folders);
    struct buf cache = FZTA_BUF;
    platform_path_join(&cache, cfg_dir, STR(FZTA_MENU_CACHE_FILE));
    struct fzt_items items = {0};
    struct fzt_strings no_rows = {0};
    struct fzta_cause err = {0};
    struct fzt_terminal_pick pick = {0};
    struct buf line = FZTA_BUF;
    int code = 0;
    if (fzta_load_menu(buf_str(&cache), o->header, &no_rows, &folders, &items, &err) != status_ok) {
        report(cfg_dir, STR("menu"), STR(""), &err);
        fzt_items_drop(&items);
        code = 1;
        goto done;
    }
    struct fzt_config cfg;
    fzta_menu_config(o, cfg_dir, &folders, &cfg);
    struct error why;
    if (fzt_terminal_run(&items, &cfg, buildinfo_version(), &pick, &why) != status_ok) {
        fzta_detail(&err, error_text(&why));
        fzta_fail(&err, STR("the menu couldn't draw in this terminal"));
        report(cfg_dir, STR("menu"), STR(""), &err);
        code = 1;
        goto done;
    }
    str kind = buf_str(&pick.kind);
    str output = buf_str(&pick.output);
    if (str_eq(kind, STR("cancel"))) {
        code = fzta_closed_code(o);
        goto done;
    }
    struct fzta_picked picked =
        pick.has_item ? fzta_picked_row(&pick.item, str_eq(kind, STR("input"))) : fzta_picked_command(output);
    picked_here(&picked);
    if (str_eq(kind, STR("command")) && str_eq(output, STR("delete"))) {
        if (!run_picked(&picked, STR(FZTA_MENU_DELETE), true, &code)) code = 1;
        goto done;
    }
    if (str_eq(kind, STR("command")) && str_eq(output, STR("sync"))) {
        fzta_log_pick(&picked, STR(""), nullptr);
        terminal_sync(cfg_dir);
        pause_if_interactive();
        code = fzta_closed_code(o);
        goto done;
    }
    if (str_eq(kind, STR("command")) && str_eq(output, STR("unloaded"))) {
        fzta_log_pick(&picked, STR("worked"), nullptr);
        fzta_eprint(STR("menu cache cleared\n"));
        pause_if_interactive();
        code = fzta_closed_code(o);
        goto done;
    }
    fzta_pick_line(&pick, &line);
    bool is_url = pick.has_item && pick.item.has_action && str_eq(buf_str(&pick.item.action_kind), STR("url"));
    if (o->run_all && is_url) {
        if (fzta_open_url(buf_str(&line), &err) != status_ok) {
            str name = fzta_item_name(&pick.item);
            struct buf said = FZTA_BUF;
            buf_format(&said, "%.*s didn't open", (int)name.len, name.ptr);
            fzta_fail(&err, buf_str(&said));
            buf_drop(&said);
            report_named(cfg_dir, name, buf_str(&line), STR(""), &err);
            code = 1;
        }
        fzta_log_pick(&picked, code == 0 ? STR("worked") : STR("failed"), nullptr);
        goto done;
    }
    if (!is_url && line.len > 0) {
        if (run_picked(&picked, buf_str(&line), o->run_all, &code)) goto done;
    } else {
        fzta_log_pick(&picked, STR(""), nullptr); // for the shell to open
    }
    buf_put_byte(&line, '\n');
    fzta_print(buf_str(&line));
done:
    buf_drop(&line);
    fzt_terminal_pick_drop(&pick);
    fzta_cause_drop(&err);
    buf_drop(&cache);
    fzta_folders_drop(&folders);
    return code;
}

static int menu_here(const struct fzta_menu_options *o);

int fzta_entry_run(const str *args, size_t count) {
    if (count > 0) {
        const struct fzta_builtin *b = fzta_builtin_find(args[0]);
        if (b != nullptr) return fzta_run_subcommand(b, &args[1], count - 1);
        if (str_eq(args[0], STR("--help")) || str_eq(args[0], STR("-h"))) {
            struct buf text = FZTA_BUF;
            buf_put(&text, STR("fzt-automate: the at menu. Its built-in commands:\n\n"));
            fzta_builtin_list(&text);
            fzta_print(buf_str(&text));
            buf_drop(&text);
            return 0;
        }
    }
    struct fzta_menu_options o = fzta_parse_menu_args(args, count);
    if (o.version) {
        struct buf line = FZTA_BUF;
        buf_format(&line, "%.*s\n", (int)fzta_version().len, fzta_version().ptr);
        fzta_print(buf_str(&line));
        buf_drop(&line);
        return 0;
    }
    return menu_here(&o);
}

// The menu o says in this terminal, or its sync, in its folder, made if it isn't there.
static int menu_here(const struct fzta_menu_options *o) {
    struct buf cfg = FZTA_BUF;
    fzta_config_dir(&cfg);
    struct error why;
    if (platform_dir_create_all(buf_str(&cfg), &why) != status_ok) {
        struct fzta_cause c = {0};
        fzta_detail(&c, error_text(&why));
        fzta_failf(&c, "the at menu couldn't make its folder %.*s", (int)cfg.len, cfg.ptr);
        struct buf screen = FZTA_BUF;
        fzta_on_screen(&c, &screen);
        buf_put_byte(&screen, '\n');
        fzta_eprint(buf_str(&screen));
        buf_drop(&screen);
        fzta_cause_drop(&c);
        buf_drop(&cfg);
        return 1;
    }
    int code = 0;
    if (o->sync_only) {
        struct fzta_cause c = {0};
        size_t n = 0;
        int64_t version = 0;
        struct buf text = FZTA_BUF;
        if (fzta_sync_menu(buf_str(&cfg), &n, &version, &c) != status_ok) {
            // A menu that was never brought is no failure of the sync: it is said once, until ix has one.
            if (!c.no_menu) {
                fzta_log_failure(buf_str(&cfg), STR("menu sync"), STR(""), &c, &text);
                if (!fzta_has_failure(&c)) { // "something failed": said as the log has it, for ix's journal, where no menu is open
                    struct buf whole = FZTA_BUF;
                    fzta_cause_text(&c, &whole);
                    buf_clear(&text);
                    fzta_masked(buf_str(&whole), (size_t)16 * 1024, &text);
                    buf_drop(&whole);
                }
                code = 1;
            } else {
                fzta_sync_said(&c, buf_str(&cfg), &text);
                if (!fzta_no_menu_said()) {
                    fzta_log_warn(buf_str(&cfg), STR("the menu waits: ix has none yet"), STR("shown"), buf_str(&text));
                    fzta_no_menu_say(true);
                }
            }
            buf_put_byte(&text, '\n');
            fzta_eprint(buf_str(&text));
        } else {
            if (fzta_no_menu_said()) fzta_no_menu_say(false);
            buf_format(&text, "synced the menu: %zu entries\n", n);
            fzta_print(buf_str(&text));
        }
        buf_drop(&text);
        fzta_cause_drop(&c);
    } else {
        code = terminal_menu(o, buf_str(&cfg));
    }
    buf_drop(&cfg);
    return code;
}

int fzta_run(const str *args, size_t count) {
    return fzta_entry_run(args, count);
}

int fzta_run_in(const struct fzta_start *start, const str *args, size_t count) {
    fzta_start_set(start);
    int code = fzta_entry_run(args, count);
    fzta_start_set(&(struct fzta_start){0});
    return code;
}

int fzta_run_as_in(const struct fzta_start *start, str name, const str *args, size_t count) {
    fzta_start_set(start);
    int code = fzta_run_as(name, args, count);
    fzta_start_set(&(struct fzta_start){0});
    return code;
}

int fzta_run_as(str name, const str *args, size_t count) {
    struct buf command = FZTA_BUF;
    fzta_command_name(name, &command);
    const struct fzta_builtin *b = fzta_builtin_bare(buf_str(&command));
    buf_drop(&command);
    if (b != nullptr) return fzta_run_subcommand(b, args, count);
    struct buf line = FZTA_BUF;
    buf_format(&line, "fzt-automate: %.*s is not one of its commands\n", (int)name.len, name.ptr);
    fzta_eprint(buf_str(&line));
    buf_drop(&line);
    return 2;
}

int fzta_main_argv(const str *argv, size_t count) {
    if (count > 0) {
        struct buf command = FZTA_BUF;
        fzta_command_name(argv[0], &command);
        const struct fzta_builtin *b = fzta_builtin_bare(buf_str(&command));
        buf_drop(&command);
        if (b != nullptr) return fzta_run_subcommand(b, &argv[1], count - 1);
        return fzta_entry_run(&argv[1], count - 1);
    }
    return fzta_entry_run(argv, 0);
}

// --- Typed (kb ix-names-concepts-not-words) --------------------------------------------------------

// A run fzt-automate's start makes: its menu in its tab, or launch-claude or work-on-app as ix's own code
// opens them, with the values its run holds; no words.
static int typed_run(const struct lang_app_run *run) {
    const struct lang_fzt_automate_menu *menu = lang_app_run_get_fzt_automate_menu(run);
    if (menu != nullptr && menu->main) {
        fzta_eprint(STR("the main menu is drawn by the at menu's app, beside the tab it is for (Ctrl+B)\n"));
        return 2;
    }
    if (menu != nullptr) {
        struct buf tab = FZTA_BUF;
        struct fzta_menu_options o = fzta_menu_options_of(menu, &tab);
        int code = menu_here(&o);
        buf_drop(&tab);
        return code;
    }
    if (lang_app_run_get_fzt_automate_launch_claude(run) != nullptr) {
        return fzta_run_typed("launch-claude", fzta_launch_claude_typed, lang_app_run_get_fzt_automate_launch_claude(run));
    }
    if (lang_app_run_get_fzt_automate_work_on_app(run) != nullptr) {
        return fzta_run_typed("work-on-app", fzta_work_on_app_typed, lang_app_run_get_fzt_automate_work_on_app(run));
    }
    fzta_eprint(STR("fzt-automate: started typed as another app's run\n"));
    return 2;
}

int fzta_typed_in(const struct fzta_start *start, const struct lang_app_run *run) {
    fzta_start_set(start);
    int code = typed_run(run);
    fzta_start_set(&(struct fzta_start){0});
    return code;
}

struct lang_app_run *fzta_carry(struct allocator *a, const str *args, size_t count, str cwd) {
    (void)cwd;
    struct lang_app_run made = {0};
    struct lang_fzt_automate_menu menu = {.run_all = true};
    struct lang_fzt_automate_launch_claude claude = {0};
    struct lang_fzt_automate_work_on_app work = {0};
    str first = count > 0 ? args[0] : STR("");
    if (count == 1 && str_eq(first, STR("--run"))) {
        lang_app_run_set_fzt_automate_menu(&made, &menu);
    } else if (count <= 2 && str_eq(first, STR("launch-claude"))) {
        claude.folder = count == 2 ? args[1] : STR("");
        lang_app_run_set_fzt_automate_launch_claude(&made, &claude);
    } else if ((count == 2 || count == 3) && str_eq(first, STR("work-on-app")) &&
               str_eq(args[1], STR("claude")) &&
               (count == 2 || fzta_parse_tab(args[2], &work.tab))) {
        work.agent = lang_fzt_automate_agent_claude;
        work.has_tab = count == 3;
        lang_app_run_set_fzt_automate_work_on_app(&made, &work);
    } else {
        // Anything else of the menu's (Nelson's rows, the menu in a shell) stays words.
        return nullptr;
    }
    return lang_copy(a, &lang_app_run_desc, &made);
}

