// fzt-automate's command line (Go: entry.go and typed_folder.go; the Rust's lib.rs and entry.rs):
// the menu in a terminal, its sync, the popup, the resident (--serve, serve.c), its version, its
// help, and a built-in by name.
//
// A pick the one-shot menu runs here is a built-in, run in this process, or a program. The Rust
// ran a program attached to this terminal; here, in a pane of the world, it opens as a tab of its
// own right after this one, as the popup's takeover does, and outside one it fails clearly: a
// program attached to this terminal waits on a door to it (ORD-166). With --run, in the pane the
// menu is the program of, the world restarts the pane as the pick, as the Rust did.
#include <buildinfo.h>
#include <language.h>
#include <platform.h>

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

// A failure logged in dir's log as the failure of name, run in cwd, and printed on standard error
// as the screen shows it.
static void report(str dir, str name, str cwd, struct fzta_cause *c) {
    struct buf screen = FZTA_BUF;
    fzta_log_failure(dir, name, cwd, c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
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
    out->pane.id = pane;
    lang_target_set_pane(&out->target, &out->pane);
    out->respawn = (struct lang_pane_respawn){.target = &out->target, .program = &out->program, .kill = true};
    lang_request_set_pane_respawn(&out->request, &out->respawn);
    out->batch.requests = (struct lang_request_list){&out->request, 1};
    return status_ok;
}

// Has the world restart the --run tab's pane as the pick.
static int become_pick(str line, uint32_t pane, const struct fzta_step *s) {
    struct buf dir = FZTA_BUF;
    current_dir(&dir);
    struct buf label = FZTA_BUF;
    fzta_step_label(s, &label);
    struct fzta_cause err = {0};
    int code = 1;
    struct buf path = FZTA_BUF;
    struct fzta_respawn_request req = {0};
    if ((s->kind == fzta_step_program && !s->role &&
         fzta_program_path(buf_str(&s->args.items[0]), &path, &err) != status_ok) ||
        fzta_respawn_pick_request(pane, buf_str(&dir), s, &req, &err) != status_ok ||
        fzta_respawn_here(&req, buf_str(&label), &err) != status_ok) {
        report(STR(""), line, buf_str(&dir), &err);
    } else {
        code = 0;
    }
    fzta_respawn_request_drop(&req);
    buf_drop(&path);
    fzta_cause_drop(&err);
    buf_drop(&label);
    buf_drop(&dir);
    return code;
}

STATUS enum status fzta_respawn_here(struct fzta_respawn_request *req, str name, struct fzta_cause *err) {
    struct lang_world *w = nullptr;
    struct lang_answers *answers = nullptr;
    struct lang_world_error werr;
    enum status st = fzta_ask_world(&w, err);
    if (st == status_ok) {
        st = lang_world_batch(w, &req->batch, &answers, &werr);
        if (st != status_ok) fzta_world_failed(err, &werr);
    }
    if (st == status_ok) {
        // A request the world refuses is answered in its place in the batch.
        for (size_t i = 0; st == status_ok && i < answers->answers.len; i++) {
            const struct lang_error *e = lang_answer_get_error(&answers->answers.items[i]);
            if (e != nullptr) {
                fzta_detailf(err, "%d: %.*s", (int)e->kind, (int)e->message.len, e->message.ptr);
                st = status_failed;
            }
        }
        lang_free(alloc_heap(), &lang_answers_desc, answers);
    }
    if (st != status_ok) {
        struct buf said = FZTA_BUF;
        buf_format(&said, "the world couldn't start %.*s in this tab", (int)name.len, name.ptr);
        fzta_fail(err, buf_str(&said));
        buf_drop(&said);
    }
    return st;
}

STATUS enum status fzta_open_tab(struct fzta_tab_request *req, str name, struct fzta_cause *err) {
    struct lang_world *w = nullptr;
    enum status st = fzta_ask_world(&w, err);
    if (st == status_ok) {
        struct lang_tab_new_answer *answer = nullptr;
        struct lang_world_error werr;
        st = lang_world_tab_new(w, &req->req, &answer, &werr);
        if (st == status_ok) {
            lang_free(alloc_heap(), &lang_tab_new_answer_desc, answer);
        } else {
            fzta_world_failed(err, &werr);
        }
    }
    if (st != status_ok) {
        struct buf said = FZTA_BUF;
        buf_format(&said, "the world couldn't open %.*s", (int)name.len, name.ptr);
        fzta_fail(err, buf_str(&said));
        buf_drop(&said);
    }
    return st;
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
    struct buf path = FZTA_BUF;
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
    } else if (fzta_caller_client(&client, err) == status_ok &&
               (s->kind != fzta_step_program || s->role ||
                fzta_program_path(buf_str(&s->args.items[0]), &path, err) == status_ok)) {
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
    buf_drop(&path);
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
        if (!fzta_run_here(buf_str(&pick.item.action_target), true, &code)) code = 0;
    } else {
        code = 130;
    }
    fzt_terminal_pick_drop(&pick);
    fzta_folders_drop(&f);
    return code;
}

// --- The menu ------------------------------------------------------------------------------------

// All of standard input: the palette's rows for --popup.
static void read_stdin(struct buf *out) {
    for (;;) {
        char chunk[4096];
        size_t got = 0;
        struct error why;
        if (platform_tty_read_stdin(chunk, sizeof chunk, &got, &why) != status_ok || got == 0) return;
        buf_put(out, (str){chunk, got});
    }
}

// The menu in the terminal this runs in: its pick printed for the at wrapper, or run here.
static int terminal_menu(const struct fzta_menu_options *o, str cfg_dir) {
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
    if (str_eq(kind, STR("command")) && (str_eq(output, STR("unloaded")) || str_eq(output, STR("synced")))) {
        fzta_eprint(str_eq(output, STR("unloaded")) ? STR("menu cache cleared\n")
                                                     : STR("synced \xE2\x80\x94 reopen to see menu\n"));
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
            report(cfg_dir, buf_str(&line), STR(""), &err);
            code = 1;
        }
        goto done;
    }
    if (!is_url && line.len > 0 && fzta_run_here(buf_str(&line), o->run_all, &code)) goto done;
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

int fzta_entry_run(const str *args, size_t count) {
    if (count > 0) {
        if (str_eq(args[0], STR(FZTA_SERVE_ARG))) return fzta_serve_main(&args[1], count - 1);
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
    if (o.sync_only) {
        struct fzta_cause c = {0};
        size_t n = 0;
        int64_t version = 0;
        struct buf text = FZTA_BUF;
        if (fzta_sync_menu(buf_str(&cfg), &n, &version, &c) != status_ok) {
            fzta_fail(&c, STR("the menu didn't sync"));
            fzta_log_failure(buf_str(&cfg), STR("menu sync"), STR(""), &c, &text);
            buf_put_byte(&text, '\n');
            fzta_eprint(buf_str(&text));
            code = 1;
        } else {
            buf_format(&text, "synced the menu: %zu entries\n", n);
            fzta_print(buf_str(&text));
        }
        buf_drop(&text);
        fzta_cause_drop(&c);
    } else if (o.popup) {
        struct buf rows = FZTA_BUF;
        struct buf out = FZTA_BUF;
        struct buf errout = FZTA_BUF;
        read_stdin(&rows);
        code = fzta_popup_main(&o, buf_str(&cfg), buf_str(&rows), nullptr, &out, &errout, false);
        fzta_print(buf_str(&out));
        fzta_eprint(buf_str(&errout));
        buf_drop(&errout);
        buf_drop(&out);
        buf_drop(&rows);
    } else {
        code = terminal_menu(&o, buf_str(&cfg));
    }
    buf_drop(&cfg);
    return code;
}

// The role's own file, to start itself by (lib.rs's as_role): checked once at the start, as the
// Rust kept it for the menu's takeovers.
static bool as_role(void) {
    struct buf exe = FZTA_BUF;
    struct buf file = FZTA_BUF;
    struct error why;
    enum status st = platform_current_exe(&exe, &why);
    if (st == status_ok) st = lang_self_command(STR(FZTA_ROLE), buf_str(&exe), &file, &why);
    buf_drop(&file);
    buf_drop(&exe);
    if (st == status_ok) return true;
    struct fzta_cause c = {0};
    fzta_detailf(&c, "starting " FZTA_ROLE ": %.*s", (int)error_text(&why).len, error_text(&why).ptr);
    fzta_fail(&c, STR("fzt-automate can't find this build's ix to start itself by"));
    report(STR(""), STR(FZTA_ROLE), STR(""), &c);
    fzta_cause_drop(&c);
    return false;
}

int fzta_run(const str *args, size_t count) {
    if (!as_role()) return 1;
    return fzta_entry_run(args, count);
}

int fzta_run_as(str name, const str *args, size_t count) {
    if (!as_role()) return 1;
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
