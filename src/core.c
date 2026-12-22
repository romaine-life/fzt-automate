// fzt-automate calls the core (kb ix-is-functions-commands-only-in-the-shell): what it once asked the sessions role
// for in typed requests, which ran as queued commands, is a function run on the core's thread through the line its
// run was given (sessions_core_run), waited for. Each call's arguments and results are in a struct on the asking
// thread's stack; the core's side reads them and writes its results there, made from the asker's heap, as an answer
// was. Nothing is printed, and a failure comes back as its reason.
#include <sessions/command.h>
#include <sessions/commands.h>
#include <sessions/core.h>
#include <sessions/door.h>
#include <sessions/options.h>
#include <sessions/pane.h>
#include <sessions/session.h>
#include <sessions/status.h>
#include <sessions/tab.h>

#include "fzta.h"

#define CORE_NOT_IN_IX "not in ix: only an app of ix can ask its core"
#define CORE_RUN_ENDED "ix is ending or starting again, so its core can't be asked"

// Runs call on the core's thread for this thread, false (with why in err) outside ix.
STATUS static enum status core_run(void (*call)(struct sessions_core *core, void *data), void *data,
                                   struct fzta_cause *err) {
    if (!fzta_reach_enter()) {
        if (err != nullptr) fzta_fail(err, STR(CORE_RUN_ENDED));
        return status_failed;
    }
    bool ran = sessions_core_run(call, data);
    fzta_reach_leave();
    if (ran) return status_ok;
    if (err != nullptr) fzta_fail(err, STR(CORE_NOT_IN_IX));
    return status_failed;
}

// --- A record of fields

struct record_call {
    const struct lang_target *target;
    const struct lang_field_ref *fields;
    size_t count;
    bool has_caller;
    uint32_t caller; // the run's pane, for a caller target
    struct allocator *a; // the asker's heap
    struct lang_record *out;
    bool not_found;
};

static void record_on_core(struct sessions_core *core, void *data) {
    struct record_call *c = data;
    struct sessions_found at = {0};
    // fzt-automate asks of two: the pane its run was made for, and a tab by its number.
    if (c->target->target_case == lang_target_is_caller && c->has_caller) {
        sessions_find_from_pane(core, c->caller, &at);
    } else if (c->target->target_case == lang_target_is_tab) {
        sessions_find_from_tab(core, lang_target_get_tab(c->target)->id, &at);
    }
    if (!at.has_session) {
        c->not_found = true;
        return;
    }
    uint32_t client = 0;
    bool has_client = sessions_find_best_client(core, &at.session, &client);
    struct sessions_format_context ctx = {.has_client = has_client,
                                          .client = client,
                                          .has_session = at.has_session,
                                          .session = at.session,
                                          .has_tab = at.has_tab,
                                          .tab = at.tab,
                                          .has_pane = at.has_pane,
                                          .pane = at.pane};
    struct lang_field_ref_list fields = {(struct lang_field_ref *)c->fields, c->count};
    struct lang_record *r = sessions_commands_record(core, &ctx, &fields);
    c->out = lang_copy(c->a, &lang_record_desc, r);
    lang_free(core->a, &lang_record_desc, r);
}

enum status fzta_core_record(const struct lang_target *target, const struct lang_field_ref *fields, size_t count,
                             struct lang_record **out, struct fzta_cause *err) {
    *out = nullptr;
    struct record_call c = {.target = target, .fields = fields, .count = count, .a = alloc_heap()};
    // The caller is the pane this run's World was made for: its own, or the shell's pane that started it.
    if (!fzta_reach_enter()) {
        fzta_fail(err, STR(CORE_RUN_ENDED));
        return status_failed;
    }
    const struct lang_world *w = fzta_world_here();
    const struct lang_app_caller *caller = w != nullptr ? lang_world_app_caller(w) : nullptr;
    if (caller != nullptr && caller->has_pane) {
        c.has_caller = true;
        c.caller = caller->pane;
    }
    fzta_reach_leave();
    if (core_run(record_on_core, &c, err) != status_ok) return status_failed;
    if (c.not_found) {
        if (target->target_case == lang_target_is_caller) {
            fzta_not_in_pane(err);
        } else {
            fzta_fail(err, STR("no such tab"));
        }
        return status_failed;
    }
    *out = c.out;
    return status_ok;
}

// --- Options

struct option_call {
    str name;
    str value;
    bool unset;
    struct buf *out;
};

static void global_option_on_core(struct sessions_core *core, void *data) {
    struct option_call *c = data;
    buf_put(c->out, sessions_options_get_string(core, (struct sessions_place){SESSIONS_PLACE_GLOBAL_SESSION, 0}, c->name));
}

enum status fzta_core_global_option(str name, struct buf *out, struct fzta_cause *err) {
    struct option_call c = {.name = name, .out = out};
    return core_run(global_option_on_core, &c, err);
}

static void server_option_on_core(struct sessions_core *core, void *data) {
    struct option_call *c = data;
    struct sessions_place server = {SESSIONS_PLACE_SERVER, 0};
    if (c->unset) {
        struct error ignored;
        (void)sessions_options_remove_or_default(core, server, c->name, nullptr, &ignored);
    } else {
        sessions_options_set_string(core, server, c->name, false, c->value);
    }
}

void fzta_core_server_option(str name, str value, bool unset) {
    struct option_call c = {.name = name, .value = value, .unset = unset};
    (void)core_run(server_option_on_core, &c, nullptr);
}

// --- The status line

struct tell_call {
    str client;
    str text;
    uint32_t ms;
};

static void tell_on_core(struct sessions_core *core, void *data) {
    struct tell_call *c = data;
    uint32_t client;
    if (sessions_find_client_by_name(core, c->client, &client)) {
        sessions_status_message_set_for(core, &client, (int64_t)c->ms, false, false, false, c->text);
    }
}

void fzta_core_tell(str client, str text, uint32_t ms) {
    struct tell_call c = {.client = client, .text = text, .ms = ms};
    (void)core_run(tell_on_core, &c, nullptr);
}

// --- The system session

struct failing_call {
    struct buf why;
    bool failed;
};

static void system_session_on_core(struct sessions_core *core, void *data) {
    struct failing_call *c = data;
    struct error err;
    if (sessions_session_system(core, &err) != status_ok) {
        c->failed = true;
        buf_put(&c->why, error_text(&err));
    }
}

// The call's failure, said into err; true when it ran and didn't fail.
static bool failing_ran(struct failing_call *c, enum status ran, struct fzta_cause *err) {
    bool ok = ran == status_ok && !c->failed;
    if (ran == status_ok && c->failed) fzta_detail(err, buf_str(&c->why));
    buf_drop(&c->why);
    return ok;
}

enum status fzta_core_system_session(struct fzta_cause *err) {
    struct failing_call c = {.why = FZTA_BUF};
    enum status ran = core_run(system_session_on_core, &c, err);
    return failing_ran(&c, ran, err) ? status_ok : status_failed;
}

// --- A pane's processes

struct processes_call {
    uint32_t pane;
    struct allocator *a;
    struct lang_processes *out;
};

static void processes_on_core(struct sessions_core *core, void *data) {
    struct processes_call *c = data;
    struct lang_role_processes which = {.pane = c->pane, .has_pane = true, .running = true};
    sessions_outside_processes(core, c->a, &which, c->out);
}

enum status fzta_core_pane_processes(uint32_t pane, struct lang_processes **out, struct fzta_cause *err) {
    struct processes_call c = {.pane = pane, .a = alloc_heap(), .out = lang_new(alloc_heap(), &lang_processes_desc)};
    if (core_run(processes_on_core, &c, err) != status_ok) {
        lang_free(alloc_heap(), &lang_processes_desc, c.out);
        *out = nullptr;
        return status_failed;
    }
    *out = c.out;
    return status_ok;
}

// --- A pane started again

struct respawn_call {
    struct failing_call f;
    uint32_t pane;
    const struct lang_program *program;
    bool native;
};

static void respawn_on_core(struct sessions_core *core, void *data) {
    struct respawn_call *c = data;
    struct error err;
    if (sessions_pane_respawn(core, nullptr, c->pane, c->program, c->native, &err) != status_ok) {
        c->f.failed = true;
        buf_put(&c->f.why, error_text(&err));
    }
}

enum status fzta_core_respawn(uint32_t pane, const struct lang_program *program, bool native, struct fzta_cause *err) {
    struct respawn_call c = {.f = {.why = FZTA_BUF}, .pane = pane, .program = program, .native = native};
    enum status ran = core_run(respawn_on_core, &c, err);
    return failing_ran(&c.f, ran, err) ? status_ok : status_failed;
}

struct respawn_run_call {
    struct failing_call f;
    uint32_t pane;
    const struct lang_app_run *run;
};

static void respawn_run_on_core(struct sessions_core *core, void *data) {
    struct respawn_run_call *c = data;
    struct error err;
    if (sessions_pane_respawn_run(core, c->pane, c->run, &err) != status_ok) {
        c->f.failed = true;
        buf_put(&c->f.why, error_text(&err));
    }
}

enum status fzta_core_respawn_run(uint32_t pane, const struct lang_app_run *run, struct fzta_cause *err) {
    struct respawn_run_call c = {.f = {.why = FZTA_BUF}, .pane = pane, .run = run};
    enum status ran = core_run(respawn_run_on_core, &c, err);
    return failing_ran(&c.f, ran, err) ? status_ok : status_failed;
}

// --- A tab opened

struct tab_call {
    struct failing_call f;
    const struct fzta_tab_request *req;
};

static void tab_on_core(struct sessions_core *core, void *data) {
    struct tab_call *c = data;
    const struct fzta_tab_request *req = c->req;
    struct sessions_tab_open_how how = {
        .app = req->app,
        .program = &req->program,
        .run = req->run,
        .detached = true,
        .native = req->native,
    };
    struct error err;
    uint32_t idx = 0;
    if (req->beside) {
        struct sessions_found at;
        sessions_find_from_tab(core, req->tab, &at);
        if (!at.has_session || !at.has_tab_index) {
            c->f.failed = true;
            buf_format(&c->f.why, "no tab @%u", (unsigned)req->tab);
            return;
        }
        how.session = at.session;
        idx = at.tab_index;
        how.at = &idx;
        how.after = true;
    } else if (!sessions_session_find(core, req->session, &how.session)) {
        c->f.failed = true;
        buf_format(&c->f.why, "no session %.*s", (int)req->session.len, req->session.ptr);
        return;
    }
    struct lang_pairs options = {(struct lang_pair *)&req->option, 1};
    if (req->has_option) how.options = &options;
    uint32_t show = 0;
    if (req->show_to.len > 0 && sessions_find_client_by_name(core, req->show_to, &show)) how.show_to = &show;
    uint32_t tab;
    if (sessions_tab_open(core, &how, &tab, nullptr, &err) != status_ok) {
        c->f.failed = true;
        buf_put(&c->f.why, error_text(&err));
    }
}

enum status fzta_core_open_tab(const struct fzta_tab_request *req, struct fzta_cause *err) {
    struct tab_call c = {.f = {.why = FZTA_BUF}, .req = req};
    enum status ran = core_run(tab_on_core, &c, err);
    return failing_ran(&c.f, ran, err) ? status_ok : status_failed;
}
