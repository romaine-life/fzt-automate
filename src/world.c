// fzt-automate reaches the world it runs in (Go: world.go; the Rust's world.rs, tabdir.rs and handoff.rs's
// open_outside): what the core knows of a pane or tab, read by a call on the core's thread (core.c); nothing dials and
// nothing is asked in a request (kb ix-is-functions-commands-only-in-the-shell). It reads no variable for it: the core
// knows the pane a run was made for.
#include <platform/dbus.h>
#include <platform/thread.h>
#include <retry.h>
#include <sessions/commands.h>
#include <sessions/door.h>

#include "fzta.h"

void fzta_world_failed(struct fzta_cause *c, const struct lang_world_error *e) {
    fzta_detail(c, error_text(&e->text));
}

// The threads that reach by one run of the app's: how many reaches are held, and how many calls are being made.
struct fzta_reaching {
    struct platform_mutex lock;
    struct retry_ready *fewer; // told as one is let go, or a call has been made
    size_t held;                // the run's own among them
    size_t calls;
    bool ended;
};

// The run this thread is the run thread of (fzta_reach_begin), and what a helper thread was given by the thread that
// started it.
static thread_local struct fzta_reaching *reach_own;
static thread_local struct fzta_reach reach_given;

static struct fzta_reaching *reach_run(void) {
    return reach_own != nullptr ? reach_own : reach_given.run;
}

static void reaching_let_go(struct fzta_reaching *r) {
    platform_mutex_lock(&r->lock);
    bool last = --r->held == 0;
    // Told under the lock: the last to let go frees it.
    retry_ready_tell(r->fewer);
    platform_mutex_unlock(&r->lock);
    if (!last) return;
    retry_ready_free(r->fewer);
    platform_mutex_finish(&r->lock);
    ALLOC_DROP(alloc_heap(), r, 1);
}

void fzta_reach_begin(void) {
    struct fzta_reaching *r = ALLOC(alloc_heap(), struct fzta_reaching, 1);
    *r = (struct fzta_reaching){.held = 1};
    platform_mutex_init(&r->lock);
    r->fewer = retry_ready_new();
    reach_own = r;
}

static bool reach_only_own(void *context) {
    struct fzta_reaching *r = context;
    platform_mutex_lock(&r->lock);
    bool only = r->held == 1;
    platform_mutex_unlock(&r->lock);
    return only;
}

static bool reach_no_calls(void *context) {
    struct fzta_reaching *r = context;
    platform_mutex_lock(&r->lock);
    bool none = r->calls == 0;
    platform_mutex_unlock(&r->lock);
    return none;
}

void fzta_reach_end(void) {
    struct fzta_reaching *r = reach_own;
    reach_own = nullptr;
    struct error ignored;
    (void)retry_ready_wait(r->fewer, STR("the menu's threads"), FZTA_REACH_END_MS, nullptr, reach_only_own, r, &ignored);
    platform_mutex_lock(&r->lock);
    r->ended = true;
    platform_mutex_unlock(&r->lock);
    // A call being made ends by itself: the core makes it, or has ended and says so.
    struct retry_stop *never = retry_stop_new();
    (void)retry_ready_wait(r->fewer, STR("the menu's last calls"), retry_no_limit, never, reach_no_calls, r, &ignored);
    retry_stop_free(never);
    reaching_let_go(r);
}

bool fzta_reach_enter(void) {
    struct fzta_reaching *r = reach_run();
    if (r == nullptr) return true;
    platform_mutex_lock(&r->lock);
    bool on = !r->ended;
    if (on) r->calls++;
    platform_mutex_unlock(&r->lock);
    return on;
}

void fzta_reach_leave(void) {
    struct fzta_reaching *r = reach_run();
    if (r == nullptr) return;
    platform_mutex_lock(&r->lock);
    r->calls--;
    retry_ready_tell(r->fewer);
    platform_mutex_unlock(&r->lock);
}

struct lang_world *fzta_world_here(void) {
    struct lang_world *w = lang_world_current();
    return w != nullptr ? w : reach_given.world;
}

struct fzta_reach fzta_reach_here(void) {
    struct sessions_door_line *line = sessions_core_line_current();
    struct fzta_reaching *run = reach_run();
    if (run != nullptr) {
        platform_mutex_lock(&run->lock);
        run->held++;
        platform_mutex_unlock(&run->lock);
    }
    return (struct fzta_reach){
        .world = fzta_world_here(), .line = line != nullptr ? line : reach_given.line, .run = run};
}

void fzta_reach_give(struct fzta_reach r) {
    reach_given = r;
    sessions_core_line_set_current(r.line);
}

void fzta_reach_let_go(struct fzta_reach *r) {
    if (r->run != nullptr) reaching_let_go(r->run);
    r->run = nullptr;
}

// --- Records -------------------------------------------------------------------------------------

static struct lang_field_ref known(enum lang_field f) {
    struct lang_field_ref r = {0};
    lang_field_ref_set_known(&r, f);
    return r;
}

static struct lang_field_ref user(str name) {
    struct lang_field_ref r = {0};
    lang_field_ref_set_user_option(&r, name);
    return r;
}

static const struct lang_value *lookup(const struct lang_record *r, const struct lang_field_ref *f) {
    for (size_t i = 0; i < r->values.len; i++) {
        const struct lang_field_value *v = &r->values.items[i];
        if (v->field != nullptr && lang_equal(&lang_field_ref_desc, v->field, f)) return v->value;
    }
    return nullptr;
}

static str text(const struct lang_record *r, const struct lang_field_ref *f) {
    const struct lang_value *v = lookup(r, f);
    const str *t = v != nullptr ? lang_value_get_text(v) : nullptr;
    return t != nullptr ? *t : STR("");
}

static bool pane_of(const struct lang_record *r, const struct lang_field_ref *f, uint32_t *id) {
    const struct lang_value *v = lookup(r, f);
    const struct lang_pane_id *p = v != nullptr ? lang_value_get_pane(v) : nullptr;
    if (p == nullptr) return false;
    *id = p->id;
    return true;
}

static bool tab_of(const struct lang_record *r, const struct lang_field_ref *f, uint32_t *id) {
    const struct lang_value *v = lookup(r, f);
    const struct lang_tab_id *t = v != nullptr ? lang_value_get_tab(v) : nullptr;
    if (t == nullptr) return false;
    *id = t->id;
    return true;
}

// The core's record of fields of target, the caller's, freed with lang_free.
STATUS static enum status query(struct lang_target *target, struct lang_field_ref *fields, size_t count,
                                struct lang_record **out, struct fzta_cause *err) {
    return fzta_core_record(target, fields, count, out, err);
}

bool fzta_parse_tab(str s, uint32_t *id) {
    if (s.len < 2 || s.ptr[0] != '@') return false;
    uint64_t n = 0;
    for (size_t i = 1; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        n = n * 10 + (uint64_t)(s.ptr[i] - '0');
        if (n > UINT32_MAX) return false;
    }
    *id = (uint32_t)n;
    return true;
}

// The native pane this thread's run is the program of (fzta_run_in). Each app's run is a thread of
// its own, so two runs in the one process each keep theirs.
static thread_local struct fzta_start run_start;

void fzta_start_set(const struct fzta_start *start) {
    run_start = *start;
}

bool fzta_own_pane(uint32_t pane) {
    return run_start.has_pane && run_start.pane == pane;
}

void fzta_not_in_pane(struct fzta_cause *c) {
    fzta_fail(c, STR(FZTA_NOT_IN_PANE));
}

STATUS enum status fzta_caller_pane(struct fzta_caller *out, struct fzta_cause *err) {
    *out = (struct fzta_caller){0};
    struct lang_caller caller = {0};
    struct lang_target target = {0};
    lang_target_set_caller(&target, &caller);
    struct lang_field_ref fields[] = {known(lang_field_pane_id), known(lang_field_tab_id)};
    struct lang_record *r = nullptr;
    if (query(&target, fields, 2, &r, err) != status_ok) return status_failed;
    enum status st = status_ok;
    if (!pane_of(r, &fields[0], &out->pane)) {
        fzta_not_in_pane(err);
        st = status_failed;
    } else {
        // The pane runs this as an app, with no pid of its own: it's this run's when the run was started in it.
        out->own = fzta_own_pane(out->pane);
        out->has_tab = tab_of(r, &fields[1], &out->tab);
    }
    lang_free(alloc_heap(), &lang_record_desc, r);
    return st;
}

STATUS enum status fzta_caller_client(struct buf *out, struct fzta_cause *err) {
    struct lang_caller caller = {0};
    struct lang_target target = {0};
    lang_target_set_caller(&target, &caller);
    struct lang_field_ref name = known(lang_field_client_name);
    struct lang_record *r = nullptr;
    if (query(&target, &name, 1, &r, err) != status_ok) return status_failed;
    str c = text(r, &name);
    enum status st = status_ok;
    if (c.len == 0) {
        fzta_failf(err, "the world didn't say which terminal this is");
        st = status_failed;
    } else {
        buf_put(out, c);
    }
    lang_free(alloc_heap(), &lang_record_desc, r);
    return st;
}

// --- The tab's folder (tabdir.rs) ---------------------------------------------------------------

void fzta_clean_tab_folder(const str *reports, size_t count, struct buf *out) {
    for (size_t i = 0; i < count; i++) {
        str p = fzt_trim_space(reports[i]);
        if (p.len == 0) continue;
        if (str_starts_with(p, STR("file://"))) {
            str rest = str_slice(p, 7, p.len - 7);
            size_t slash = str_find(rest, STR("/"));
            if (slash < rest.len) rest = str_slice(rest, slash, rest.len - slash); // drop the host
            if (rest.len > 2 && rest.ptr[0] == '/' && rest.ptr[2] == ':') {
                rest = str_slice(rest, 1, rest.len - 1); // /D:/repos
            }
            p = rest;
        }
        // Doubled slashes collapsed.
        struct buf t = FZTA_BUF;
        for (size_t k = 0; k < p.len; k++) {
            if (p.ptr[k] == '/' && t.len > 0 && t.ptr[t.len - 1] == '/') continue;
            buf_put_byte(&t, p.ptr[k]);
        }
        bool windows = fzt_is_windows();
        if (windows) {
            for (size_t k = 0; k < t.len; k++) {
                if (t.ptr[k] == '/') t.ptr[k] = '\\';
            }
        }
        fzt_path_clean(out, buf_str(&t), windows);
        buf_drop(&t);
        return;
    }
}

void fzta_tab_folder(str tab, struct buf *out, struct buf *runs) {
    uint32_t id = 0;
    if (!fzta_parse_tab(tab, &id)) return;
    struct lang_tab_id tid = {id};
    struct lang_target target = {0};
    lang_target_set_tab(&target, &tid);
    struct lang_field_ref fields[] = {user(STR("codex-cwd")), user(STR("claude-cwd")), known(lang_field_pane_path),
                                      known(lang_field_pane_current_command)};
    struct lang_record *r = nullptr;
    struct fzta_cause ignored = {0};
    enum status st = query(&target, fields, 4, &r, &ignored);
    fzta_cause_drop(&ignored);
    if (st != status_ok) return;
    buf_put(runs, text(r, &fields[3]));
    str reports[3];
    for (size_t i = 0; i < 3; i++) reports[i] = text(r, &fields[i]);
    fzta_clean_tab_folder(reports, 3, out);
    lang_free(alloc_heap(), &lang_record_desc, r);
}

void fzta_tab_name(str tab, struct buf *out) {
    uint32_t id = 0;
    if (!fzta_parse_tab(tab, &id)) return;
    struct lang_tab_id tid = {id};
    struct lang_target target = {0};
    lang_target_set_tab(&target, &tid);
    struct lang_field_ref name = known(lang_field_tab_name);
    struct lang_record *r = nullptr;
    struct fzta_cause ignored = {0};
    enum status st = query(&target, &name, 1, &r, &ignored);
    fzta_cause_drop(&ignored);
    if (st != status_ok) return;
    buf_put(out, text(r, &name));
    lang_free(alloc_heap(), &lang_record_desc, r);
}

// --- Past the fence (handoff.rs) -----------------------------------------------------------------

STATUS enum status fzta_open_outside(str target, const str *args, size_t count, str dir, struct fzta_cause *err) {
    // Handed to the OS from this thread, by the call outside open makes: the core has no part in it.
    struct error why;
    if (sessions_outside_open(target, args, count, dir, &why) == status_ok) return status_ok;
    fzta_detail(err, error_text(&why));
    return status_failed;
}

static bool scheme_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '.' ||
           c == '-';
}

void fzta_with_scheme(str target, struct buf *out) {
    // A letter, then scheme characters up to the first ':' after it.
    bool scheme = false;
    if (target.len > 0 && ((target.ptr[0] >= 'a' && target.ptr[0] <= 'z') || (target.ptr[0] >= 'A' && target.ptr[0] <= 'Z'))) {
        for (size_t i = 1; i < target.len; i++) {
            if (target.ptr[i] == ':') {
                scheme = true;
                break;
            }
            if (!scheme_char(target.ptr[i])) break;
        }
    }
    if (!scheme) buf_put(out, STR("https://"));
    buf_put(out, target);
}

// The bookmarks' links to Spotify's controls (`spotify-ctl:toggle`). Windows had a program registered for them; here Spotify itself
// is told over the session bus (MPRIS), and no other player is, whatever plays.
#define SPOTIFY_LINK STR("spotify-ctl:")

STATUS static enum status spotify_tell(str word, struct fzta_cause *err) {
    static const char *const controls[][2] = {
        {"toggle", "PlayPause"}, {"play", "Play"}, {"pause", "Pause"}, {"next", "Next"}, {"prev", "Previous"},
    };
    const char *member = nullptr;
    for (size_t i = 0; i < sizeof controls / sizeof controls[0]; i++) {
        if (str_eq(word, str_from(controls[i][0]))) member = controls[i][1];
    }
    if (member == nullptr) {
        fzta_detailf(err, "Spotify has no control named \"%.*s\"", (int)word.len, word.ptr);
        return status_failed;
    }
    struct platform_dbus_message call;
    platform_dbus_message_init(&call, platform_dbus_method_call, alloc_heap());
    buf_put(&call.destination, STR("org.mpris.MediaPlayer2.spotify"));
    buf_put(&call.path, STR("/org/mpris/MediaPlayer2"));
    buf_put(&call.iface, STR("org.mpris.MediaPlayer2.Player"));
    buf_put(&call.member, str_from(member));
    struct platform_dbus_message answer;
    struct error why;
    enum status st = platform_dbus_ask(STR(""), &call, 2000, &answer, nullptr, &why);
    platform_dbus_message_drop(&call);
    if (st == status_ok) {
        platform_dbus_message_drop(&answer);
    } else {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("Spotify doesn't answer: is it open on this PC?"));
    }
    return st;
}

STATUS enum status fzta_open_url(str target, struct fzta_cause *err) {
    if (str_starts_with(target, SPOTIFY_LINK)) {
        return spotify_tell(str_slice(target, SPOTIFY_LINK.len, target.len - SPOTIFY_LINK.len), err);
    }
    struct buf url = FZTA_BUF;
    fzta_with_scheme(target, &url);
    enum status st = fzta_open_outside(buf_str(&url), nullptr, 0, STR(""), err);
    buf_drop(&url);
    return st;
}
