// (The file keeps its name, which ix/checks' list of outsider sites has.)
// The main menu (--main): drawn in a tab of its own beside the one it was opened from, for that tab (--tab), by the
// sessions role's palette open (kb ix-menu-is-a-tab-beside; Go: popup.go; the Rust's popup.rs). It stays until it is
// closed or left. A quick pick runs in the background with its result in the panel above the search box; a takeover
// opens as a new tab right after that tab, where he then is, so the menu closes; a row from the palette folder goes
// back to the sessions role, which runs it on that tab once the menu has closed.
//
// In a tab of its own (Ctrl+T) it is the same menu, but for the pick: the tab becomes it, and goes once a quick one worked.
//
// A quick pick still running as the menu closes goes on, and how it ended is said on the window (main_menu_tell):
// leaving the tab says nothing about the pick. Only Escape, in the menu, stops one.
//
// A quick pick's program is an outsider, started through the outsider door at fzta_quick_start
// and its output read (kb c-world-outside-doors; c-checker lists the site). A role's output is
// never read (kb c-world-strangers-enforced (2)), so a quick pick of a role fails clearly
// (ORD-166); a takeover of one is the world's to start, and works. The Rust also ran an at command
// not yet moved off PowerShell, and told what it started the tab's folder through the environment;
// both went with the shell (ORD-412).
#include <stdatomic.h>

#include <buildinfo.h>
#include <platform/core.h>
#include <platform/file.h>
#include <platform/process.h>
#include <platform/reactor.h>
#include <platform/thread.h>
#include <retry.h>

#include "fzta.h"

// --- Picks ---------------------------------------------------------------------------------------

enum fzta_pick_kind fzta_classify(const struct fzt_item *item, str text, bool has_input, struct buf *line) {
    if (item->has_action && str_eq(buf_str(&item->action_kind), STR("url"))) {
        buf_put(line, buf_str(&item->action_target));
        return fzta_pick_url;
    }
    str l = STR("");
    if (item->has_action && item->action_target.len > 0) {
        l = buf_str(&item->action_target);
    } else if (!item->has_action && !item->has_children && item->fields.len > 0 && item->path.len > 0) {
        // A leaf of the menu's file with no action or url runs by its name. A row a folder made with none only says
        // something ("no other window is open").
        l = buf_str(&item->fields.items[0]);
    }
    if (l.len == 0 || str_starts_with(l, STR(FZTA_FOLDER_PREFIX))) return fzta_pick_none;
    buf_put(line, l);
    if (has_input) {
        buf_put(line, STR(" '"));
        for (size_t i = 0; i < text.len; i++) {
            if (text.ptr[i] == '\'') buf_put_byte(line, '\'');
            buf_put_byte(line, text.ptr[i]);
        }
        buf_put_byte(line, '\'');
    }
    return fzta_pick_command;
}

bool fzta_is_takeover(const struct fzta_step *s, const struct fzt_item *item) {
    if (s->app.len > 0) return true;
    if (s->kind == fzta_step_builtin) return s->b != nullptr && s->b->terminal;
    return !item->quick;
}

bool fzta_step_native(const struct fzta_step *s) {
    return s->kind == fzta_step_builtin || s->role;
}

str fzta_item_name(const struct fzt_item *item) {
    return item->fields.len > 0 ? buf_str(&item->fields.items[0]) : STR("command");
}

str fzta_kept_name(const struct fzt_item *item, str line) {
    // The menu's file gives its items their path; a row load_children made has none.
    return item->path.len > 0 ? fzta_item_name(item) : fzta_line_command(line);
}

// --- The world's requests -------------------------------------------------------------------------

STATUS enum status fzta_takeover_program(const struct fzta_step *s, struct fzt_strings *out, struct fzta_cause *err) {
    if (s->kind != fzta_step_builtin) {
        for (size_t i = 0; i < s->args.len; i++) fzt_strings_push(out, buf_str(&s->args.items[i]));
        return status_ok;
    }
    // fzt-automate itself, typed, with the builtin and its words: the pane runs the app, never a
    // file or a command line (kb ix-names-concepts-not-words).
    (void)err;
    fzt_strings_push(out, STR(FZTA_ROLE));
    fzt_strings_push(out, s->b != nullptr ? str_from(s->b->name) : STR(""));
    for (size_t i = 0; i < s->args.len; i++) fzt_strings_push(out, buf_str(&s->args.items[i]));
    return status_ok;
}

struct lang_app_run *fzta_takeover_run(const struct fzta_step *s, const struct fzt_strings *argv) {
    if (s->kind != fzta_step_builtin || argv->len < 2) return nullptr;
    // Read by the one reading of these words, which a pane of a build before is brought back by too (fzta_carry).
    str *words = fzta_strs_of(argv);
    struct lang_app_run *run = fzta_carry(alloc_heap(), &words[1], argv->len - 1, STR(""));
    fzta_strs_free(words, argv->len);
    return run;
}

// A word kept with the request it is part of; each text is its own allocation, so pushing more
// never moves one already pointed to.
static str keep(struct fzt_strings *texts, str s) {
    fzt_strings_push(texts, s);
    return buf_str(&texts->items[texts->len - 1]);
}

// The program's words, kept in texts and pointed to by argv.
static void point_argv(struct fzt_strings *texts, const struct fzt_strings *words, str **argv, size_t *argc) {
    *argc = words->len;
    *argv = words->len > 0 ? ALLOC(alloc_heap(), str, words->len) : nullptr;
    for (size_t i = 0; i < words->len; i++) (*argv)[i] = keep(texts, buf_str(&words->items[i]));
}

void fzta_tab_request_drop(struct fzta_tab_request *r) {
    if (r->argv != nullptr) ALLOC_DROP(alloc_heap(), r->argv, r->argc);
    if (r->own != nullptr) lang_free(alloc_heap(), &lang_app_run_desc, r->own);
    fzt_strings_drop(&r->texts);
    *r = (struct fzta_tab_request){0};
}

void fzta_app_request(str client, const struct fzta_step *s, struct fzta_tab_request *out) {
    *out = (struct fzta_tab_request){0};
    out->session = STR(FZTA_SYSTEM_SESSION);
    out->app = keep(&out->texts, buf_str(&s->app));
    out->native = fzta_step_native(s);
    out->show_to = keep(&out->texts, client);
    point_argv(&out->texts, &s->args, &out->argv, &out->argc);
    out->program = (struct lang_program){.argv = {out->argv, out->argc}, .keep = lang_keep_relaunch};
}

STATUS enum status fzta_takeover_request(str tab, str client, const struct fzta_step *s, struct fzta_tab_request *out,
                                         struct fzta_cause *err) {
    *out = (struct fzta_tab_request){0};
    if (tab.len == 0 || client.len == 0) {
        fzta_failf(err, "the world didn't say which tab the menu is over");
        return status_failed;
    }
    if (s->app.len > 0) {
        fzta_app_request(client, s, out);
        return status_ok;
    }
    if (!fzta_parse_tab(tab, &out->tab)) {
        fzta_detailf(err, "not a tab: \"%.*s\"", (int)tab.len, tab.ptr);
        return status_failed;
    }
    struct fzt_strings argv = {0};
    if (fzta_takeover_program(s, &argv, err) != status_ok) {
        fzt_strings_drop(&argv);
        return status_failed;
    }
    out->beside = true;
    out->native = fzta_step_native(s);
    out->show_to = keep(&out->texts, client);
    // The tab the menu is over, as a word: what a built-in started from it reads (work-on-app's origin), with no
    // record of the world's between them.
    if (s->kind == fzta_step_builtin && s->b != nullptr && s->b->origin) fzt_strings_push(&argv, tab);
    out->own = fzta_takeover_run(s, &argv);
    out->run = out->own;
    if (out->own == nullptr) point_argv(&out->texts, &argv, &out->argv, &out->argc);
    fzt_strings_drop(&argv);
    // It leaves no shell for a person to type at: a tab that runs no program runs the world's
    // shell (ORD-109), and one whose command fails keeps its output, dead.
    out->program = (struct lang_program){
        .argv = {out->argv, out->argc},
        .working_directory = keep(&out->texts, buf_str(&s->dir)),
        .keep = lang_keep_failed,
    };
    return status_ok;
}

STATUS enum status fzta_open_system_session(struct fzta_cause *err) {
    if (fzta_core_system_session(err) == status_ok) return status_ok;
    fzta_fail(err, STR("there's no " FZTA_SYSTEM_SESSION " session, and the world couldn't make one"));
    return status_failed;
}

// --- The done mark -------------------------------------------------------------------------------
//
// Keeps @at-menu-done, the at server's record of the terminal whose at menu rests on a success, in
// step with the menu's panel; its requests go out in order on one thread, and only a change
// reaches them.

struct mark_job {
    bool set;      // a value for the option; false is a signal
    bool ok;       // the client's name, else unset
    struct buf *client;
    struct fzta_reach reach; // the menu's, which the thread calls the core by
    struct platform_queue *signal; // the signal's: a byte once every earlier request was asked
};

static struct platform_queue *mark_requests;
static atomic_int mark_requests_state; // 0 none, 1 being made, 2 made

static void send_mark(struct buf *client, bool ok) {
    fzta_core_server_option(STR(FZTA_DONE_OPTION), ok ? buf_str(client) : STR(""), !ok);
}

static void mark_thread(void *arg) {
    struct platform_queue *q = arg;
    struct mark_job j;
    while (platform_queue_recv(q, &j)) {
        if (j.set) {
            fzta_reach_give(j.reach);
            send_mark(j.client, j.ok);
            fzta_reach_let_go(&j.reach);
            buf_drop(j.client);
            ALLOC_DROP(alloc_heap(), j.client, 1);
        } else {
            uint8_t sent = 1;
            (void)platform_queue_send(j.signal, &sent);
            platform_queue_unref(j.signal);
        }
    }
}

// Runs j on the one thread that sends every menu's marks, in order.
static void queue_mark(struct mark_job j) {
    int none = 0;
    if (atomic_compare_exchange_strong(&mark_requests_state, &none, 1)) {
        struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct mark_job));
        struct platform_thread *t = nullptr;
        struct error why;
        if (platform_thread_start(mark_thread, q, 0, "at-menu-marks", &t, &why) == status_ok) {
            platform_thread_detach(t);
            mark_requests = q;
        } else {
            platform_queue_unref(q);
        }
        atomic_store(&mark_requests_state, 2);
    }
    while (atomic_load(&mark_requests_state) != 2) {
    }
    if (mark_requests != nullptr && platform_queue_send(mark_requests, &j)) return;
    if (j.set) {
        fzta_reach_let_go(&j.reach);
        buf_drop(j.client);
        ALLOC_DROP(alloc_heap(), j.client, 1);
    } else {
        uint8_t sent = 1;
        (void)platform_queue_send(j.signal, &sent);
        platform_queue_unref(j.signal);
    }
}

struct done_mark {
    struct buf client;
    struct platform_mutex lock;
    bool last;
};

static void mark_ask(struct done_mark *d, bool ok) {
    struct buf *client = ALLOC(alloc_heap(), struct buf, 1);
    *client = FZTA_BUF;
    buf_put(client, buf_str(&d->client));
    queue_mark((struct mark_job){.set = true, .ok = ok, .client = client, .reach = fzta_reach_here()});
}

static struct done_mark *done_mark_new(str client) {
    struct done_mark *d = ALLOC(alloc_heap(), struct done_mark, 1);
    *d = (struct done_mark){.client = FZTA_BUF};
    buf_put(&d->client, client);
    platform_mutex_init(&d->lock);
    mark_ask(d, false);
    return d;
}

static void done_mark_free(struct done_mark *d) {
    buf_drop(&d->client);
    platform_mutex_finish(&d->lock);
    ALLOC_DROP(alloc_heap(), d, 1);
}

static void done_mark_set(struct done_mark *d, bool ok) {
    platform_mutex_lock(&d->lock);
    bool same = d->last == ok;
    d->last = ok;
    platform_mutex_unlock(&d->lock);
    if (!same) mark_ask(d, ok);
}

// Clears the mark as the menu closes; the queue hears a byte once the world has had every request
// asked before. The caller unrefs it.
static struct platform_queue *done_mark_close(struct done_mark *d) {
    mark_ask(d, false);
    struct platform_queue *signal = platform_queue_new(alloc_heap(), 1);
    queue_mark((struct mark_job){.signal = platform_queue_ref(signal)});
    return signal;
}

// --- The menu ------------------------------------------------------------------------------------

// The state the menu keeps between picks, shared with the threads its picks run on: freed when the
// last of them lets it go.
struct main_menu {
    atomic_int refs;
    struct buf cfg_dir;
    struct buf tab;
    struct buf client;
    // How it reads its menu again (:sync, :unload).
    struct buf cache_file;
    struct buf header;
    struct fzt_strings palette_rows;
    struct fzta_folders folders;
    // Guards overruns.
    struct platform_mutex lock;
    struct fzt_strings overruns;
    // Where a palette row's pick goes back to palette open (the menu's thread alone writes it).
    struct buf *out;
    struct done_mark *done;
    // The cache's text it was opened with, against which the sync's is held, and why the cache couldn't be read (as shown).
    struct buf loaded;
    struct buf unread;
    bool at_top;           // opened at its top level
    bool own;              // in a tab of its own, which becomes the pick, and is over no other
    uint32_t pane;         // that tab's
    bool gone;             // it did: what is drawn there now isn't the menu's
    atomic_bool touched;   // a key or a click came: what is on screen stays
    // It has closed: a pick that ends after has no panel to say so in.
    atomic_bool closed;
};

static struct main_menu *main_menu_ref(struct main_menu *m) {
    atomic_fetch_add(&m->refs, 1);
    return m;
}

static void main_menu_unref(struct main_menu *m) {
    if (atomic_fetch_sub(&m->refs, 1) != 1) return;
    buf_drop(&m->cfg_dir);
    buf_drop(&m->tab);
    buf_drop(&m->client);
    buf_drop(&m->cache_file);
    buf_drop(&m->header);
    buf_drop(&m->loaded);
    buf_drop(&m->unread);
    fzt_strings_drop(&m->palette_rows);
    fzta_folders_drop(&m->folders);
    fzt_strings_drop(&m->overruns);
    platform_mutex_finish(&m->lock);
    if (m->done != nullptr) done_mark_free(m->done);
    ALLOC_DROP(alloc_heap(), m, 1);
}

static void mark_done(struct main_menu *m, bool ok) {
    if (m->done != nullptr && !atomic_load(&m->closed)) done_mark_set(m->done, ok);
}

// How a pick ended that the menu didn't stay for, on the window it was opened in: its name, and the first line of
// what the panel would have shown.
static void main_menu_tell(const struct main_menu *m, str name, str text) {
    size_t end = str_find(text, STR("\n"));
    struct buf said = FZTA_BUF;
    str line = fzt_trim_space(str_slice(text, 0, end));
    bool named = str_find(line, name) < line.len;
    if (!named) buf_format(&said, "%.*s: ", (int)name.len, name.ptr);
    buf_put(&said, line);
    fzta_core_tell(buf_str(&m->client), buf_str(&said), 6000);
    buf_drop(&said);
}

static void config_file(const struct main_menu *m, str name, struct buf *out) {
    platform_path_join(out, buf_str(&m->cfg_dir), name);
}

static void save_last_output(struct main_menu *m, str line, str output) {
    struct buf body = FZTA_BUF;
    buf_put(&body, line);
    buf_put_byte(&body, '\n');
    date_format(&body, fzta_local_moment(date_of_ms(platform_unix_ms()).unix), DATE_RFC3339);
    buf_put(&body, STR("\n\n"));
    buf_put(&body, output);
    struct buf path = FZTA_BUF;
    config_file(m, STR(FZTA_LAST_OUTPUT_FILE), &path);
    struct error ignored;
    (void)platform_file_write(buf_str(&path), buf_str(&body), &ignored);
    buf_drop(&path);
    buf_drop(&body);
}

// Records whether an entry's last run printed past the panel; call with m->lock held.
static void mark_overrun(struct main_menu *m, str path, bool clipped) {
    if (fzt_strings_has(&m->overruns, path) == clipped) return;
    if (clipped) {
        fzt_strings_push(&m->overruns, path);
    } else {
        struct fzt_strings kept = {0};
        for (size_t i = 0; i < m->overruns.len; i++) {
            if (!str_eq(buf_str(&m->overruns.items[i]), path)) fzt_strings_push(&kept, buf_str(&m->overruns.items[i]));
        }
        fzt_strings_drop(&m->overruns);
        m->overruns = kept;
    }
    fzta_overruns_keep(buf_str(&m->cfg_dir), &m->overruns);
}

// A change to the menu's state, run on its thread.
struct panel_call {
    struct main_menu *m;
    bool set_panel;
    struct buf text;
    int32_t style;
    int8_t frozen; // -1 leaves it
    bool overruns; // the menu's overruns copied in
    struct buf path; // marked an overrun or not by the panel's clipping
    bool menu_version;
    int64_t version;
};

static void panel_run(void *ctx, struct fzt_state *s) {
    struct panel_call *c = ctx;
    if (c->set_panel) fzt_set_panel(s, buf_str(&c->text), c->style);
    if (c->menu_version) s->menu_version = c->version;
    if (c->path.len > 0 || c->overruns) {
        platform_mutex_lock(&c->m->lock);
        if (c->path.len > 0) mark_overrun(c->m, buf_str(&c->path), s->panel.clipped);
        if (c->overruns) fzt_strings_copy(&s->overruns, &c->m->overruns);
        platform_mutex_unlock(&c->m->lock);
    }
    if (c->frozen >= 0) s->frozen = c->frozen != 0;
}

static void panel_drop(void *ctx) {
    struct panel_call *c = ctx;
    buf_drop(&c->text);
    buf_drop(&c->path);
    main_menu_unref(c->m);
    ALLOC_DROP(alloc_heap(), c, 1);
}

static struct panel_call *panel_call(struct main_menu *m) {
    struct panel_call *c = ALLOC(alloc_heap(), struct panel_call, 1);
    *c = (struct panel_call){.m = main_menu_ref(m), .text = FZTA_BUF, .path = FZTA_BUF, .frozen = -1};
    return c;
}

static void update(const struct fzt_live *live, struct panel_call *c) {
    fzt_live_update(live, (struct fzt_live_call){.run = panel_run, .drop = panel_drop, .ctx = c});
}

static void show_panel(struct main_menu *m, const struct fzt_live *live, str text, int32_t style) {
    struct panel_call *c = panel_call(m);
    c->set_panel = true;
    buf_put(&c->text, text);
    c->style = style;
    update(live, c);
    mark_done(m, style == FZT_PANEL_OK);
}

// A failure logged under name and shown in the panel.
static void show_failure(struct main_menu *m, const struct fzt_live *live, str kept, str name, str dir,
                         struct fzta_cause *c) {
    struct buf text = FZTA_BUF;
    fzta_log_line_failure(buf_str(&m->cfg_dir), kept, name, dir, c, &text);
    show_panel(m, live, buf_str(&text), FZT_PANEL_FAILED);
    buf_drop(&text);
}

// --- Jobs ----------------------------------------------------------------------------------------
//
// A quick pick or a takeover's request runs with the menu frozen and the panel showing it running;
// Escape stops it. A thread waits for it to end, then shows its result.

enum job_kind : uint8_t { job_builtin, job_program, job_tab };

// The byte Escape sends a built-in's queue; its end sends 1.
#define JOB_LEFT 2

enum job_end : uint8_t {
    job_ok,
    job_exited, // a program that ran and exited unsuccessfully (Go: *exec.ExitError)
    job_failed,
};

struct job {
    atomic_int refs;
    enum job_kind kind;
    struct main_menu *m;
    struct fzt_live live;
    struct buf name;
    struct buf kept; // what the kept log calls it (fzta_kept_name)
    struct fzta_picked picked; // told by whoever sees its end
    struct buf line;
    struct buf dir;
    struct buf path;
    // Where its end is said: a byte (job_builtin), or the program's output and exit.
    struct platform_queue *q;
    atomic_bool stopped;
    // job_tab: its thread's end, told on ready; Escape stops the wait for it.
    atomic_bool tab_done;
    struct retry_ready *tab_ready;
    struct retry_stop *tab_stop;
    // job_builtin and job_tab: 0 while it runs, 1 once it ended, 2 once the menu stopped waiting for it (its thread then
    // says its end); and what a built-in runs.
    atomic_int left;
    const struct fzta_builtin *b;
    struct fzt_strings args;
    // What it printed, and a built-in's sentence; written before its end is said.
    struct buf out;
    struct buf said;
    enum job_end end;
    struct fzta_cause err;
    // job_program
    uint32_t pid;
    struct platform_job pjob;
    atomic_bool exited;
    // job_tab: where its tab opens, and the request, given to the thread that asks it.
    struct buf where;
    struct fzta_tab_request *req;
    bool app;
    struct fzta_reach reach; // the menu's, which its threads call the core by
};

// picked is taken.
static struct job *job_new(struct main_menu *m, enum job_kind kind, const struct fzt_live *live, str kept, str name,
                           struct fzta_picked picked) {
    struct job *j = ALLOC(alloc_heap(), struct job, 1);
    *j = (struct job){
        .kind = kind,
        .m = main_menu_ref(m),
        .name = FZTA_BUF,
        .kept = FZTA_BUF,
        .picked = picked,
        .line = FZTA_BUF,
        .dir = FZTA_BUF,
        .path = FZTA_BUF,
        .out = FZTA_BUF,
        .said = FZTA_BUF,
        .where = FZTA_BUF,
        .reach = fzta_reach_here(),
    };
    atomic_store(&j->refs, 1);
    fzt_live_clone(live, &j->live);
    buf_put(&j->name, name);
    buf_put(&j->kept, kept);
    return j;
}

static struct job *job_ref(struct job *j) {
    atomic_fetch_add(&j->refs, 1);
    return j;
}

static void job_unref(struct job *j) {
    if (atomic_fetch_sub(&j->refs, 1) != 1) return;
    fzt_live_drop(&j->live);
    buf_drop(&j->name);
    buf_drop(&j->kept);
    buf_drop(&j->line);
    buf_drop(&j->dir);
    buf_drop(&j->path);
    if (j->q != nullptr) platform_queue_unref(j->q);
    if (j->tab_ready != nullptr) retry_ready_free(j->tab_ready);
    if (j->tab_stop != nullptr) retry_stop_free(j->tab_stop);
    fzt_strings_drop(&j->args);
    buf_drop(&j->out);
    buf_drop(&j->said);
    fzta_cause_drop(&j->err);
    buf_drop(&j->where);
    if (j->req != nullptr) {
        fzta_tab_request_drop(j->req);
        ALLOC_DROP(alloc_heap(), j->req, 1);
    }
    main_menu_unref(j->m);
    fzta_reach_let_go(&j->reach);
    ALLOC_DROP(alloc_heap(), j, 1);
}

// --- Starting a job

static void writer_put(void *self, str bytes) {
    buf_put(self, bytes);
}

static void main_menu_tell(const struct main_menu *m, str name, str text);

static void builtin_thread(void *arg) {
    struct job *j = arg;
    fzta_reach_give(j->reach);
    struct fzta_ctx ctx = {.dir = buf_str(&j->dir), .tab = buf_str(&j->m->tab), .client = buf_str(&j->m->client)};
    struct fzta_writer w = {.self = &j->out, .write = writer_put};
    if (fzta_builtin_run(j->b, &ctx, &w, &j->args, &j->said, &j->err) != status_ok) j->end = job_failed;
    int running = 0;
    if (atomic_compare_exchange_strong(&j->left, &running, 1)) {
        uint8_t done = 1;
        (void)platform_queue_send(j->q, &done);
    } else {
        // The menu stopped waiting for it (Escape): its end is said on the window.
        struct buf text = FZTA_BUF;
        if (j->end != job_ok) {
            fzta_log_line_failure(buf_str(&j->m->cfg_dir), buf_str(&j->kept), buf_str(&j->name), buf_str(&j->dir), &j->err,
                                  &text);
        } else {
            buf_put(&text, j->said.len > 0 ? buf_str(&j->said) : STR("done"));
        }
        main_menu_tell(j->m, buf_str(&j->name), buf_str(&text));
        buf_drop(&text);
    }
    job_unref(j);
}

// A built-in runs here, on a thread of its own, and returns its sentence; nothing stops it, but Escape stops the wait.
STATUS static enum status start_builtin(struct job *j, struct fzta_cause *err) {
    j->q = platform_queue_new(alloc_heap(), 1);
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(builtin_thread, job_ref(j), 0, "at-menu-builtin", &t, &why) != status_ok) {
        job_unref(j);
        fzta_detail(err, error_text(&why));
        return status_failed;
    }
    platform_thread_detach(t);
    return status_ok;
}

// Starts a quick pick's program, an outsider, its output and errors coming to j's queue: the
// outsider door's site for a quick pick (c-checker's outsider_sites).
STATUS static enum status fzta_quick_start(struct job *j, str program, const str *args, size_t count,
                                           struct error *err) {
    j->q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_started started = {0};
    struct platform_spawn spawn = {
        .run = platform_run_outsider,
        .outsider = program,
        .args = args,
        .arg_count = count,
        .cwd = buf_str(&j->dir),
        .hidden = true,
    };
    if (platform_process_start(1, &spawn, j->q, &started, err) != status_ok) return status_failed;
    if (started.input != nullptr) {
        platform_child_input_close(started.input);
        platform_child_input_free(started.input);
    }
    j->pid = started.pid;
    j->pjob = started.job;
    return status_ok;
}

STATUS static enum status start_program(struct job *j, const struct fzta_step *s, struct fzta_cause *err) {
    struct buf label = FZTA_BUF;
    fzta_step_label(s, &label);
    enum status st = status_failed;
    if (s->role) {
        fzta_failf(err,
                   "%.*s runs in a tab of its own, not in the menu: take \"quick\" off its entry",
                   (int)label.len, label.ptr);
    } else {
        struct buf path = FZTA_BUF;
        if (fzta_program_path(buf_str(&s->args.items[0]), &path, err) == status_ok) {
            str *args = fzta_strs_of(&s->args);
            struct error why;
            st = fzta_quick_start(j, buf_str(&path), &args[1], s->args.len - 1, &why);
            if (st != status_ok) fzta_detail(err, error_text(&why));
            fzta_strs_free(args, s->args.len);
        }
        buf_drop(&path);
    }
    buf_drop(&label);
    return st;
}

// What a tab that didn't open says.
static void tab_failed(struct job *j) {
    struct buf said = FZTA_BUF;
    buf_format(&said, "the world couldn't open %.*s", (int)j->name.len, j->name.ptr);
    fzta_fail(&j->err, buf_str(&said));
    buf_drop(&said);
}

static void tab_thread(void *arg) {
    struct job *j = arg;
    fzta_reach_give(j->reach);
    if (fzta_core_open_tab(j->req, &j->err) != status_ok) j->end = job_failed;
    int running = 0;
    if (atomic_compare_exchange_strong(&j->left, &running, 1)) {
        atomic_store(&j->tab_done, true);
        retry_ready_tell(j->tab_ready);
    } else if (j->end != job_ok) {
        // The menu stopped waiting for it (Escape), and no tab comes: that is said on the window.
        struct buf text = FZTA_BUF;
        tab_failed(j);
        fzta_log_line_failure(buf_str(&j->m->cfg_dir), buf_str(&j->kept), buf_str(&j->name), buf_str(&j->dir), &j->err,
                              &text);
        main_menu_tell(j->m, buf_str(&j->name), buf_str(&text));
        buf_drop(&text);
    }
    job_unref(j);
}

// Opens the tab, by a call on a thread of its own; the client switches to it once its pane has drawn. Stopping only
// stops waiting.
STATUS static enum status start_tab(struct job *j, struct fzta_cause *err) {
    if (j->app && fzta_open_system_session(err) != status_ok) return status_failed;
    j->tab_ready = retry_ready_new();
    j->tab_stop = retry_stop_new();
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(tab_thread, job_ref(j), 0, "at-menu-tab", &t, &why) != status_ok) {
        job_unref(j);
        fzta_detail(err, error_text(&why));
        return status_failed;
    }
    platform_thread_detach(t);
    return status_ok;
}

// --- Waiting for a job

static void wait_program(struct job *j) {
    bool ended = false;
    bool exited = false;
    struct platform_exit_status exit = {platform_exit_code, 0};
    while (!(ended && exited)) {
        struct platform_input in;
        if (!platform_queue_recv(j->q, &in)) break;
        if (in.kind == platform_input_job_output) {
            const struct platform_bytes *b = platform_input_bytes(&in);
            if (b->len > 0) buf_put(&j->out, (str){(const char *)b->ptr, b->len});
            ended = ended || b->end;
        } else if (in.kind == platform_input_exited && platform_input_exited_pid(&in) == j->pid) {
            exit = platform_input_exit_status(&in);
            exited = true;
            atomic_store(&j->exited, true);
        }
        platform_input_free(&in);
    }
    if (!exited) {
        fzta_detail(&j->err, STR("the program's end was never heard"));
        j->end = job_failed;
    } else if (!(exit.kind == platform_exit_code && exit.code == 0)) {
        fzta_exited(&j->err, &exit);
        j->end = job_exited;
    }
}

static bool tab_done(void *context) {
    struct job *j = context;
    return atomic_load(&j->tab_done);
}

static void wait_job(struct job *j) {
    uint8_t done;
    int running = 0;
    if (j->kind == job_program) {
        wait_program(j);
    } else if (j->kind == job_builtin) {
        // Until it ends, or Escape stops the wait (it goes on).
        if (platform_queue_recv(j->q, &done) && done == JOB_LEFT) (void)atomic_compare_exchange_strong(&j->left, &running, 2);
    } else {
        // Until its thread ends, or Escape stops the wait (the tab still opens).
        struct error why;
        if (retry_ready_wait(j->tab_ready, STR("the tab"), retry_no_limit, j->tab_stop, tab_done, j, &why) !=
            status_ok) {
            (void)atomic_compare_exchange_strong(&j->left, &running, 2);
        }
    }
}

// A quick pick's panel text and style, or its failure in failure (its text then logged).
static int32_t quick_result(struct job *j, bool stopped, struct buf *text, struct fzta_cause *failure) {
    str written = fzt_trim_space(buf_str(&j->out));
    struct buf both = FZTA_BUF;
    buf_put(&both, written);
    buf_put_byte(&both, '\n');
    buf_put(&both, buf_str(&j->said));
    str full = fzt_trim_space(buf_str(&both));
    str name = buf_str(&j->name);
    str line = buf_str(&j->line);
    int32_t style = FZT_PANEL_FAILED;
    if (stopped && j->kind == job_program) {
        save_last_output(j->m, line, full);
        buf_format(text, "stopped %.*s", (int)name.len, name.ptr);
    } else if (j->end != job_ok && j->kind == job_builtin) {
        *failure = j->err;
        j->err = (struct fzta_cause){0};
        struct buf otherwise = FZTA_BUF;
        buf_format(&otherwise, "%.*s failed", (int)name.len, name.ptr);
        fzta_said_or(failure, buf_str(&otherwise));
        buf_drop(&otherwise);
        struct buf saved = FZTA_BUF;
        buf_put(&saved, written);
        buf_put_byte(&saved, '\n');
        fzta_cause_text(failure, &saved);
        save_last_output(j->m, line, fzt_trim_space(buf_str(&saved)));
        buf_drop(&saved);
        if (written.len > 0) {
            struct buf shown = FZTA_BUF;
            buf_put(&shown, written);
            buf_put_byte(&shown, '\n');
            fzta_on_screen(failure, &shown);
            fzta_told(failure, buf_str(&shown));
            buf_drop(&shown);
        }
    } else if (j->end == job_exited) {
        save_last_output(j->m, line, full);
        *failure = j->err;
        j->err = (struct fzta_cause){0};
        if (full.len == 0) {
            struct buf said = FZTA_BUF;
            buf_format(&said, "%.*s failed without saying why", (int)name.len, name.ptr);
            fzta_fail(failure, buf_str(&said));
            buf_drop(&said);
        } else {
            fzta_told(failure, full);
        }
    } else if (j->end == job_failed) {
        save_last_output(j->m, line, full);
        *failure = j->err;
        j->err = (struct fzta_cause){0};
        struct buf said = FZTA_BUF;
        buf_format(&said, "%.*s failed", (int)name.len, name.ptr);
        fzta_fail(failure, buf_str(&said));
        buf_drop(&said);
    } else {
        save_last_output(j->m, line, full);
        style = FZT_PANEL_OK;
        if (full.len == 0) {
            buf_format(text, "%.*s done", (int)name.len, name.ptr);
        } else {
            buf_put(text, full);
        }
    }
    buf_drop(&both);
    return style;
}

static int32_t tab_result(struct job *j, bool stopped, struct buf *text, struct fzta_cause *failure) {
    str name = buf_str(&j->name);
    if (stopped) {
        buf_format(text, "stopped waiting for %.*s; its tab is %.*s", (int)name.len, name.ptr, (int)j->where.len,
                   j->where.ptr);
        return FZT_PANEL_FAILED;
    }
    if (j->end != job_ok) {
        tab_failed(j);
        *failure = j->err;
        j->err = (struct fzta_cause){0};
        return FZT_PANEL_FAILED;
    }
    buf_format(text, "opened %.*s", (int)name.len, name.ptr);
    return FZT_PANEL_OK;
}

static void waiter_thread(void *arg) {
    struct job *j = arg;
    fzta_reach_give(j->reach);
    wait_job(j);
    fzt_live_on_abort(&j->live, (struct fzt_live_hook){0});
    // A tab's end that came first counts, whatever Escape stopped; what one left behind holds is its thread's still.
    const bool left = atomic_load(&j->left) == 2;
    bool stopped = j->kind == job_tab ? left : atomic_load(&j->stopped);
    bool failed_before = j->kind == job_tab && !left && j->end != job_ok;
    struct panel_call *c = panel_call(j->m);
    struct fzta_cause failure = {0};
    if (left && j->kind == job_builtin) {
        buf_format(&c->text, "stopped waiting for %.*s: it goes on", (int)j->name.len, j->name.ptr);
        // From a tab of its own only while that is there.
        if (!j->m->own) buf_put(&c->text, STR(", and its end is said on the window"));
        c->style = FZT_PANEL_FAILED;
    } else {
        c->style = j->kind == job_tab ? tab_result(j, stopped, &c->text, &failure)
                                      : quick_result(j, stopped, &c->text, &failure);
    }
    if (!fzta_cause_empty(&failure)) {
        buf_clear(&c->text);
        fzta_log_line_failure(buf_str(&j->m->cfg_dir), buf_str(&j->kept), buf_str(&j->name), buf_str(&j->dir), &failure,
                              &c->text);
    }
    int32_t style = c->style;
    // A takeover's new tab says for itself that it opened.
    if (atomic_load(&j->m->closed) && !(j->kind == job_tab && style == FZT_PANEL_OK)) {
        main_menu_tell(j->m, buf_str(&j->name), buf_str(&c->text));
    }
    c->set_panel = true;
    buf_put(&c->path, buf_str(&j->path));
    c->overruns = true;
    c->frozen = 0;
    update(&j->live, c);
    mark_done(j->m, style == FZT_PANEL_OK);
    // A takeover's menu closes once the world has switched to its tab; one whose built-in's work is in the tab under it,
    // or that has a tab of its own, once that is done.
    if (j->kind == job_tab && !failed_before && !stopped) fzt_live_close(&j->live);
    bool closes = j->m->own || (j->kind == job_builtin && j->b->closes);
    if (j->kind != job_tab && closes && style == FZT_PANEL_OK) fzt_live_close(&j->live);
    str ended = left                         ? STR("still running")
                : style == FZT_PANEL_OK      ? STR("worked")
                : fzta_cause_empty(&failure) ? STR("stopped")
                                             : STR("failed");
    fzta_log_pick(&j->picked, ended, &failure);
    fzta_cause_drop(&failure);
    job_unref(j);
}

static void abort_run(void *ctx) {
    struct job *j = ctx;
    atomic_store(&j->stopped, true);
    if (j->tab_stop != nullptr) retry_stop_now(j->tab_stop);
    if (j->kind == job_program && !atomic_load(&j->exited)) platform_job_kill(j->pjob);
    uint8_t left = JOB_LEFT;
    if (j->kind == job_builtin) (void)platform_queue_send(j->q, &left);
}

static void abort_drop(void *ctx) {
    job_unref(ctx);
}

// Runs j with the menu frozen: started by kind, its failure to start shown; else waited for on a
// thread, Escape stopping it. j is taken.
static void run_frozen(struct job *j, const struct fzta_step *s, str running) {
    struct main_menu *m = j->m;
    struct panel_call *c = panel_call(m);
    c->frozen = 1;
    c->set_panel = true;
    buf_put(&c->text, running);
    c->style = FZT_PANEL_RUNNING;
    update(&j->live, c);
    mark_done(m, false);
    struct fzta_cause err = {0};
    enum status st = j->kind == job_builtin   ? start_builtin(j, &err)
                     : j->kind == job_program ? start_program(j, s, &err)
                                              : start_tab(j, &err);
    if (st != status_ok) {
        struct buf said = FZTA_BUF;
        buf_format(&said, "%.*s didn't start", (int)j->name.len, j->name.ptr);
        fzta_fail(&err, buf_str(&said));
        buf_drop(&said);
        struct panel_call *f = panel_call(m);
        fzta_log_line_failure(buf_str(&m->cfg_dir), buf_str(&j->kept), buf_str(&j->name), buf_str(&j->dir), &err,
                              &f->text);
        f->set_panel = true;
        f->style = FZT_PANEL_FAILED;
        f->frozen = 0;
        update(&j->live, f);
        mark_done(m, false);
        fzta_log_pick(&j->picked, STR("failed"), &err);
        fzta_cause_drop(&err);
        job_unref(j);
        return;
    }
    fzt_live_on_abort(&j->live, (struct fzt_live_hook){.run = abort_run, .drop = abort_drop, .ctx = job_ref(j)});
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(waiter_thread, j, 0, "at-menu-wait", &t, &why) == status_ok) {
        platform_thread_detach(t);
        return;
    }
    // No thread to wait on: the job runs on unwatched, and the menu thaws with why.
    fzt_live_on_abort(&j->live, (struct fzt_live_hook){0});
    fzta_detail(&err, error_text(&why));
    fzta_failf(&err, "the menu couldn't wait for %.*s", (int)j->name.len, j->name.ptr);
    struct panel_call *f = panel_call(m);
    fzta_log_line_failure(buf_str(&m->cfg_dir), buf_str(&j->kept), buf_str(&j->name), buf_str(&j->dir), &err, &f->text);
    f->set_panel = true;
    f->style = FZT_PANEL_FAILED;
    f->frozen = 0;
    update(&j->live, f);
    fzta_log_pick(&j->picked, STR("still running"), nullptr);
    fzta_cause_drop(&err);
    job_unref(j);
}

// Runs a quick pick in the background, the menu frozen until it ends. Escape stops a program; a
// built-in runs here and returns its sentence. picked is taken.
static void run_quick(struct main_menu *m, const struct fzt_live *live, const struct fzt_item *item, str kept,
                      str name, str line, struct fzta_step *s, struct fzta_picked picked) {
    struct job *j = job_new(m, s->kind == fzta_step_builtin ? job_builtin : job_program, live, kept, name, picked);
    buf_put(&j->line, line);
    buf_put(&j->dir, buf_str(&s->dir));
    buf_put(&j->path, buf_str(&item->path));
    j->b = s->b;
    for (size_t i = 0; i < s->args.len; i++) fzt_strings_push(&j->args, buf_str(&s->args.items[i]));
    struct buf running = FZTA_BUF;
    buf_format(&running, "running %.*s\xE2\x80\xA6", (int)name.len, name.ptr);
    run_frozen(j, s, buf_str(&running));
    buf_drop(&running);
}

// Opens the pick as a new tab right after the one the menu is for; the menu closes once the
// world has switched to it. picked is taken.
static void run_takeover(struct main_menu *m, const struct fzt_live *live, str kept, str name, struct fzta_step *s,
                         struct fzta_picked picked) {
    struct fzta_tab_request *req = ALLOC(alloc_heap(), struct fzta_tab_request, 1);
    struct fzta_cause err = {0};
    if (fzta_takeover_request(buf_str(&m->tab), buf_str(&m->client), s, req, &err) != status_ok) {
        fzta_tab_request_drop(req);
        ALLOC_DROP(alloc_heap(), req, 1);
        struct buf said = FZTA_BUF;
        buf_format(&said, "%.*s can't open", (int)name.len, name.ptr);
        fzta_fail(&err, buf_str(&said));
        buf_drop(&said);
        show_failure(m, live, kept, name, buf_str(&s->dir), &err);
        fzta_log_pick(&picked, STR("failed"), nullptr);
        fzta_cause_drop(&err);
        return;
    }
    struct job *j = job_new(m, job_tab, live, kept, name, picked);
    buf_put(&j->dir, buf_str(&s->dir));
    j->req = req;
    j->app = s->app.len > 0;
    if (j->app) {
        buf_put(&j->where, STR("in " FZTA_SYSTEM_SESSION));
    } else {
        buf_put(&j->where, STR("after yours"));
    }
    struct buf starting = FZTA_BUF;
    buf_format(&starting, "starting %.*s\xE2\x80\xA6", (int)name.len, name.ptr);
    run_frozen(j, s, buf_str(&starting));
    buf_drop(&starting);
}

// Where a pick runs: in the folder of the tab the menu is over, which runs `runs`; in a tab of its own, in the run's.
static void pick_folder(const struct main_menu *m, struct buf *dir, struct buf *runs) {
    buf_clear(dir);
    struct error ignored;
    if (!m->own) {
        fzta_tab_folder(buf_str(&m->tab), dir, runs);
    } else if (platform_current_dir(dir, &ignored) != status_ok) {
        buf_clear(dir);
    }
}

// The pick made in the menu's own tab: the tab becomes it, and the menu has ended with that. picked is taken.
static void run_own(struct main_menu *m, const struct fzt_live *live, str kept, str name, const struct fzta_step *s,
                    struct fzta_picked picked) {
    struct fzta_cause err = {0};
    m->gone = fzta_become(m->pane, s, &err) == status_ok;
    if (m->gone) {
        fzt_live_close(live);
    } else {
        show_failure(m, live, kept, name, STR(""), &err);
    }
    fzta_log_pick(&picked, m->gone ? STR("worked") : STR("failed"), nullptr);
    fzta_cause_drop(&err);
}

// The work-on-app rows say what they open the agent for: the app of the tab the menu is over.
static void name_work_rows(const struct main_menu *m, struct fzt_items *items) {
    if (m->own) return;
    struct buf app = FZTA_BUF;
    fzta_tab_name(buf_str(&m->tab), &app);
    fzta_name_work_rows(items, buf_str(&app));
    buf_drop(&app);
}

// The palette's delete: menu-delete in a tab beside the one the menu is over.
static void open_menu_delete(struct main_menu *m, const struct fzt_live *live, struct fzta_picked picked) {
    str name = STR(FZTA_MENU_DELETE);
    struct fzta_step s;
    struct fzta_cause err = {0};
    if (fzta_resolve(name, &s, &err) != status_ok) {
        fzta_fail(&err, STR(FZTA_MENU_DELETE " can't run"));
        show_failure(m, live, name, name, STR(""), &err);
        fzta_log_pick(&picked, STR("failed"), nullptr);
        fzta_cause_drop(&err);
        return;
    }
    pick_folder(m, &s.dir, &picked.runs);
    if (m->own) {
        run_own(m, live, name, name, &s, picked);
    } else {
        run_takeover(m, live, name, name, &s, picked);
    }
    fzta_step_drop(&s);
}

// The menu read again from its cache and put on screen (the menu's thread).
static bool reload_menu(struct main_menu *m, const struct fzt_live *live) {
    struct fzt_items items = {0};
    struct fzta_cause err = {0};
    if (fzta_load_menu(buf_str(&m->cache_file), buf_str(&m->header), &m->palette_rows, &m->folders, &items, &err) !=
        status_ok) {
        fzta_fail(&err, STR("the menu didn't reload"));
        show_failure(m, live, STR("menu reload"), STR("menu reload"), STR(""), &err);
        fzta_cause_drop(&err);
        fzt_items_drop(&items);
        return false;
    }
    name_work_rows(m, &items);
    fzt_live_reload(live, &items);
    struct panel_call *c = panel_call(m);
    c->menu_version = true;
    c->version = fzta_read_menu_version(buf_str(&m->cfg_dir));
    update(live, c);
    return true;
}

// --- The sync as it opens
//
// The menu shows its cache at once, and a thread of its own brings that up to ix's records. What came of it is on the
// menu: another menu takes the old one's place while no key was pressed, and a copy says it is one, and from when. On a
// PC with no cache yet (a new one, or after the palette's unload) the menu's own rows come in as soon as ix gives them,
// wherever it is open and whatever is typed, which finds its rows among them.

struct sync_end {
    struct main_menu *m;
    struct fzt_live live;
    struct fzta_reach reach; // the menu's, which the thread calls the core by
    struct buf said;         // why it is only a copy
    bool changed;
    bool quiet; // no failure: ix has no menu yet
    bool asked; // by the palette's sync, whose end is shown on the panel
    struct fzta_picked picked; // and told in ix.log
    size_t entries;
};

static void sync_end_drop(void *ctx) {
    struct sync_end *e = ctx;
    fzt_live_drop(&e->live);
    buf_drop(&e->said);
    if (e->asked) fzta_picked_drop(&e->picked);
    main_menu_unref(e->m);
    fzta_reach_let_go(&e->reach);
    ALLOC_DROP(alloc_heap(), e, 1);
}

static void sync_noted(void *ctx, struct fzt_state *s) {
    (void)ctx;
    fzt_set_notice(s, STR("the menu changed: this is the new one"), 1);
}

static void sync_shown(void *ctx, struct fzt_state *s) {
    struct sync_end *e = ctx;
    struct main_menu *m = e->m;
    if (e->asked) {
        if (e->said.len > 0) {
            show_panel(m, &e->live, buf_str(&e->said), FZT_PANEL_FAILED);
        } else if (atomic_load(&m->touched)) {
            // He went on typing: the rows under his keys stay.
            show_panel(m, &e->live, STR("menu synced: open it again for the new one"), FZT_PANEL_OK);
        } else if (reload_menu(m, &e->live)) {
            struct buf said = FZTA_BUF;
            buf_format(&said, "menu synced: %zu entries", e->entries);
            show_panel(m, &e->live, buf_str(&said), FZT_PANEL_OK);
            buf_drop(&said);
        }
        return;
    }
    const bool first = m->loaded.len == 0;
    // Opened inside a folder (the open windows, tmux), what he came for isn't the menu's own.
    if (!m->at_top && !first) return;
    if (e->said.len > 0) {
        fzt_set_title(s, buf_str(&e->said), e->quiet ? 3 : 2);
    } else if (e->changed && !first && atomic_load(&m->touched)) {
        fzt_set_title(s, STR("the menu changed: open it again for the new one"), 3);
    } else if (e->changed && reload_menu(m, &e->live) && !first) {
        fzt_live_update(&e->live, (struct fzt_live_call){.run = sync_noted});
    }
}

static void sync_thread(void *arg) {
    struct sync_end *e = arg;
    struct main_menu *m = e->m;
    fzta_reach_give(e->reach);
    struct fzta_cause c = {0};
    size_t count = 0;
    int64_t version = 0;
    if (fzta_sync_menu(buf_str(&m->cfg_dir), &count, &version, &c) != status_ok) {
        e->quiet = c.no_menu;
        fzta_sync_said(&c, buf_str(&m->cfg_dir), &e->said);
        if (!e->quiet) {
            struct buf whole = FZTA_BUF;
            struct buf full = FZTA_BUF;
            fzta_cause_text(&c, &whole);
            fzta_masked(buf_str(&whole), (size_t)64 * 1024, &full);
            fzta_log_warn(buf_str(&m->cfg_dir), STR("menu sync on open failed"), STR("error"), buf_str(&full));
            buf_drop(&full);
            buf_drop(&whole);
        }
    } else {
        struct buf now = FZTA_BUF;
        struct error ignored;
        e->changed = platform_file_read(buf_str(&m->cache_file), &now, &ignored) == status_ok &&
                     !str_eq(buf_str(&now), buf_str(&m->loaded));
        buf_drop(&now);
    }
    e->entries = count;
    if (e->asked) fzta_log_pick(&e->picked, e->said.len > 0 ? STR("failed") : STR("worked"), nullptr);
    fzta_cause_drop(&c);
    struct fzt_live live;
    fzt_live_clone(&e->live, &live);
    fzt_live_update(&live, (struct fzt_live_call){.run = sync_shown, .drop = sync_end_drop, .ctx = e});
    fzt_live_drop(&live);
}

// picked: the palette's sync, taken; nullptr as the menu opens.
static void start_sync(struct main_menu *m, const struct fzt_live *live, struct fzta_picked *picked) {
    struct sync_end *e = ALLOC(alloc_heap(), struct sync_end, 1);
    // It asks nothing of the core: a tab of its own, which goes as its run ends, isn't held for it.
    struct fzta_reach reach = m->own ? (struct fzta_reach){0} : fzta_reach_here();
    *e = (struct sync_end){.m = main_menu_ref(m), .reach = reach, .said = FZTA_BUF};
    if (picked != nullptr) {
        e->asked = true;
        e->picked = *picked;
    }
    fzt_live_clone(live, &e->live);
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(sync_thread, e, 0, "at-menu-sync", &t, &why) != status_ok) {
        if (e->asked) fzta_log_pick(&e->picked, STR("failed"), nullptr);
        sync_end_drop(e);
        return;
    }
    platform_thread_detach(t);
}

// The `:` palette results that end a one-shot menu.
static void on_command(struct main_menu *m, str action, const struct fzt_live *live) {
    struct fzta_picked picked = fzta_picked_command(action);
    buf_put(&picked.tab, buf_str(&m->tab));
    if (str_eq(action, STR("delete"))) {
        open_menu_delete(m, live, picked);
        return;
    }
    if (str_eq(action, STR("sync"))) {
        // On a thread of its own: Escape closes the menu while home is slow to answer.
        show_panel(m, live, STR("syncing the menu"), FZT_PANEL_RUNNING);
        // What he typed so far was for this; a key after it is not.
        atomic_store(&m->touched, false);
        start_sync(m, live, &picked);
        return;
    }
    if (!str_eq(action, STR("unloaded"))) {
        fzta_picked_drop(&picked);
        return;
    }
    bool reloaded = reload_menu(m, live);
    if (reloaded) show_panel(m, live, STR("menu cache cleared"), FZT_PANEL_OK);
    fzta_log_pick(&picked, reloaded ? STR("worked") : STR("failed"), nullptr);
}

static void main_menu_on_pick(void *self, struct fzt_terminal_pick *p, struct fzt_live *live) {
    struct main_menu *m = self;
    str kind = buf_str(&p->kind);
    if (str_eq(kind, STR("cancel"))) {
        fzt_live_close(live);
        return;
    }
    if (str_eq(kind, STR("command"))) {
        on_command(m, buf_str(&p->output), live);
        return;
    }
    bool input = str_eq(kind, STR("input"));
    if ((!input && !str_eq(kind, STR("select"))) || !p->has_item) return;
    const struct fzt_item *item = &p->item;
    if (item->has_action && str_eq(buf_str(&item->action_kind), STR(FZTA_PALETTE_ACTION))) {
        fzta_palette_pick(item, buf_str(&p->text), input, m->out);
        buf_put_byte(m->out, '\n');
        fzt_live_close(live);
        return;
    }
    struct buf line = FZTA_BUF;
    enum fzta_pick_kind pk = fzta_classify(item, buf_str(&p->text), input, &line);
    str name = fzta_item_name(item);
    str kept = fzta_kept_name(item, buf_str(&line));
    struct fzta_picked picked = fzta_picked_row(item, input);
    buf_put(&picked.tab, buf_str(&m->tab));
    struct fzta_cause err = {0};
    if (pk == fzta_pick_url) {
        bool opened = fzta_open_url(buf_str(&line), &err) == status_ok;
        if (!opened) {
            struct buf said = FZTA_BUF;
            buf_format(&said, "%.*s didn't open", (int)name.len, name.ptr);
            fzta_fail(&err, buf_str(&said));
            buf_drop(&said);
            show_failure(m, live, kept, name, STR(""), &err);
        } else if (m->own) {
            fzt_live_close(live);
        } else {
            struct buf said = FZTA_BUF;
            buf_format(&said, "opened %.*s", (int)name.len, name.ptr);
            show_panel(m, live, buf_str(&said), FZT_PANEL_OK);
            buf_drop(&said);
        }
        fzta_log_pick(&picked, opened ? STR("worked") : STR("failed"), nullptr);
    } else if (pk == fzta_pick_command) {
        struct fzta_step s;
        if (fzta_resolve(buf_str(&line), &s, &err) != status_ok) {
            struct buf said = FZTA_BUF;
            buf_format(&said, "%.*s can't run", (int)name.len, name.ptr);
            fzta_fail(&err, buf_str(&said));
            buf_drop(&said);
            show_failure(m, live, kept, name, STR(""), &err);
            fzta_log_pick(&picked, STR("failed"), nullptr);
        } else {
            bool takeover = fzta_is_takeover(&s, item);
            pick_folder(m, &s.dir, &picked.runs);
            if (m->own && takeover && (s.app.len == 0 || m->client.len == 0)) {
                run_own(m, live, kept, name, &s, picked);
            } else if (takeover) {
                run_takeover(m, live, kept, name, &s, picked);
            } else {
                run_quick(m, live, item, kept, name, buf_str(&line), &s, picked);
            }
            fzta_step_drop(&s);
        }
    } else {
        fzta_picked_drop(&picked);
    }
    fzta_cause_drop(&err);
    buf_drop(&line);
}

static void input_run(void *ctx) {
    atomic_store(&((struct main_menu *)ctx)->touched, true);
    mark_done(ctx, false);
}

static void input_drop(void *ctx) {
    main_menu_unref(ctx);
}

static void main_menu_setup(void *self, struct fzt_live *live) {
    struct main_menu *m = self;
    fzt_live_on_input(live, (struct fzt_live_hook){.run = input_run, .drop = input_drop, .ctx = main_menu_ref(m)});
    struct panel_call *c = panel_call(m);
    c->overruns = true;
    update(live, c);
    if (m->unread.len > 0) show_panel(m, live, buf_str(&m->unread), FZT_PANEL_FAILED);
    start_sync(m, live, nullptr);
}

// --- Running it ----------------------------------------------------------------------------------

// Writes a failure of the menu to errout, as the screen shows it.
static void menu_failed(str cfg_dir, struct fzta_cause *c, struct buf *errout) {
    struct buf text = FZTA_BUF;
    fzta_log_failure(cfg_dir, STR("menu"), STR(""), c, &text);
    buf_put(errout, buf_str(&text));
    buf_put_byte(errout, '\n');
    buf_drop(&text);
}

int fzta_main_menu(const struct fzta_menu_options *o, str cfg_dir, str rows, struct fzt_served *screen,
                   const struct fzta_caller *own, struct buf *out, struct buf *errout) {
    struct main_menu *m = ALLOC(alloc_heap(), struct main_menu, 1);
    *m = (struct main_menu){
        .cfg_dir = FZTA_BUF,
        .tab = FZTA_BUF,
        .client = FZTA_BUF,
        .cache_file = FZTA_BUF,
        .header = FZTA_BUF,
        .loaded = FZTA_BUF,
        .unread = FZTA_BUF,
        .at_top = o->open.len == 0,
        .own = own != nullptr,
        .pane = own != nullptr ? own->pane : 0,
        .out = out,
    };
    atomic_store(&m->refs, 1);
    platform_mutex_init(&m->lock);
    fzta_folders_init(&m->folders);
    buf_put(&m->folders.tab, o->tab);
    buf_put(&m->cfg_dir, cfg_dir);
    if (own != nullptr) {
        buf_format(&m->tab, "@%u", (unsigned)own->tab);
    } else {
        buf_put(&m->tab, o->tab);
    }
    buf_put(&m->client, o->client);
    buf_put(&m->header, o->header);
    platform_path_join(&m->cache_file, cfg_dir, STR(FZTA_MENU_CACHE_FILE));
    struct fzta_cause err = {0};
    if (m->own && fzta_caller_client(&m->client, &err) != status_ok) fzta_cause_drop(&err); // no window shows the tab now
    if (fzta_read_palette_rows(rows, &m->palette_rows, &err) != status_ok) {
        fzta_fail(&err, STR("the menu couldn't read the palette's rows"));
        menu_failed(cfg_dir, &err, errout);
        fzta_cause_drop(&err);
        fzt_served_drop(screen);
        main_menu_unref(m);
        return 1;
    }
    struct fzt_items items = {0};
    struct error ignored;
    (void)platform_file_read(buf_str(&m->cache_file), &m->loaded, &ignored); // none is an empty one
    if (fzta_load_menu(buf_str(&m->cache_file), o->header, &m->palette_rows, &m->folders, &items, &err) != status_ok) {
        // It opens all the same, with what isn't the menu's own, and says why: the sync writes the cache anew.
        fzta_log_failure(cfg_dir, STR("menu"), STR(""), &err, &m->unread);
        fzta_cause_drop(&err);
        fzt_items_drop(&items);
        items = (struct fzt_items){0};
        if (fzta_load_menu(STR(""), o->header, &m->palette_rows, &m->folders, &items, &err) != status_ok) {
            fault("a menu with no cache didn't load");
        }
    }
    name_work_rows(m, &items);
    struct fzt_config cfg;
    fzta_menu_config(o, cfg_dir, &m->folders, &cfg);
    struct fzt_strings start = {0};
    fzta_start_folder(o->open, &start);
    fzta_folders_open(&m->folders, &start, &cfg.start_folder);
    fzt_strings_drop(&start);
    cfg.show_panel = !m->own; // there it comes with the first that is said on it
    cfg.frontend = &fzta_main_menu_frontend;
    struct error why;
    fzta_overruns_read(cfg_dir, &m->overruns);
    if (o->client.len > 0) m->done = done_mark_new(o->client);
    struct fzt_terminal_app app = {.self = m, .setup = main_menu_setup, .on_pick = main_menu_on_pick};
    enum status st = m->own ? fzt_terminal_run_loop(&items, &cfg, buildinfo_version(), &app, &why)
                            : fzt_terminal_run_loop_on(screen, &items, &cfg, buildinfo_version(), &app, &why);
    atomic_store(&m->closed, true);
    if (m->done != nullptr) platform_queue_unref(done_mark_close(m->done));
    int code = 0;
    if (st != status_ok && !m->gone) {
        fzta_detail(&err, error_text(&why));
        fzta_fail(&err, STR("the menu couldn't draw"));
        menu_failed(cfg_dir, &err, errout);
        fzta_cause_drop(&err);
        code = 1;
    }
    main_menu_unref(m);
    return code;
}
