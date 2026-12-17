// fzt-automate asks the world for what it needs in the world's own language (Go: world.go; the
// Rust's world.rs, tabdir.rs and handoff.rs's open_outside): typed requests to the sessions role
// over its connection, answered with typed values. It starts no program to ask and reads no
// variable for it: the sessions role finds the pane a request comes from by the caller's process.
#include <stdatomic.h>

#include <platform.h>

#include "fzta.h"

static struct platform_mutex connection_lock;
static atomic_int connection_lock_state; // 0 unmade, 1 being made, 2 made
static struct lang_world *connection;

static void lock_connection(void) {
    int unmade = 0;
    if (atomic_compare_exchange_strong(&connection_lock_state, &unmade, 1)) {
        platform_mutex_init(&connection_lock);
        atomic_store(&connection_lock_state, 2);
    }
    while (atomic_load(&connection_lock_state) != 2) {
    }
    platform_mutex_lock(&connection_lock);
}

void fzta_world_failed(struct fzta_cause *c, const struct lang_world_error *e) {
    fzta_detail(c, error_text(&e->text));
}

bool fzta_world_not_found(const struct lang_world_error *e) {
    return e->kind == lang_world_error_world && e->error_kind == lang_error_not_found;
}

// The World a helper thread was given by the thread that started it.
static thread_local struct lang_world *world_given;

struct lang_world *fzta_world_here(void) {
    struct lang_world *w = lang_world_current();
    return w != nullptr ? w : world_given;
}

void fzta_world_give(struct lang_world *w) {
    world_given = w;
}

STATUS enum status fzta_world(struct lang_world **out, struct lang_world_error *err) {
    // In the one process the app's thread has its World, through the core's door, and gives it to the threads it
    // starts: nothing dials.
    *out = fzta_world_here();
    if (*out != nullptr) return status_ok;
    lock_connection();
    if (connection == nullptr) {
        struct platform_caller_facts f;
        platform_caller_facts(alloc_heap(), &f);
        struct lang_caller_facts facts = {
            .tty = buf_str(&f.tty),
            .working_directory = buf_str(&f.working_directory),
            .parent_pids = {f.parent_pids.items, f.parent_pids.len},
            .pid = f.pid,
        };
        struct lang_mine mine = {0};
        if (lang_world_connect_caller(alloc_heap(), buf_str(&f.ix), &facts, &mine, err) == status_ok) {
            // Kept for the process's life: the sessions role carries an idle connection across
            // its own move, so nothing connects again.
            connection = mine.world;
            mine.world = nullptr;
            lang_mine_drop(&mine);
        }
        platform_caller_facts_drop(&f);
    }
    *out = connection;
    platform_mutex_unlock(&connection_lock);
    return *out != nullptr ? status_ok : status_failed;
}

STATUS enum status fzta_ask_world(struct lang_world **out, struct fzta_cause *err) {
    struct lang_world_error werr;
    if (fzta_world(out, &werr) == status_ok) return status_ok;
    fzta_world_failed(err, &werr);
    return status_failed;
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

static int64_t number(const struct lang_record *r, const struct lang_field_ref *f) {
    const struct lang_value *v = lookup(r, f);
    const int64_t *n = v != nullptr ? lang_value_get_number(v) : nullptr;
    return n != nullptr ? *n : 0;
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

// Asks the world for fields of target; the record is the caller's, freed with lang_free.
STATUS static enum status query(struct lang_target *target, struct lang_field_ref *fields, size_t count,
                                struct lang_record **out, struct lang_world_error *err) {
    struct lang_world *w = nullptr;
    if (fzta_world(&w, err) != status_ok) return status_failed;
    struct lang_query q = {.target = target, .fields = {fields, count}};
    return lang_world_query(w, &q, out, err);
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
    struct lang_field_ref fields[] = {known(lang_field_pane_id), known(lang_field_pane_pid), known(lang_field_tab_id)};
    struct lang_record *r = nullptr;
    struct lang_world_error werr;
    if (query(&target, fields, 3, &r, &werr) != status_ok) {
        if (fzta_world_not_found(&werr)) {
            fzta_not_in_pane(err);
        } else {
            fzta_world_failed(err, &werr);
            fzta_fail(err, STR("the world didn't say which pane this is"));
        }
        return status_failed;
    }
    enum status st = status_ok;
    if (!pane_of(r, &fields[0], &out->pane)) {
        fzta_not_in_pane(err);
        st = status_failed;
    } else {
        // In the world's process the pane runs this as an app, with no pid of its own: it's this
        // run's when the run was started in it. Outside, the pane's process is this one.
        out->own = lang_world_current() != nullptr ? fzta_own_pane(out->pane)
                                                   : number(r, &fields[1]) == (int64_t)platform_process_id();
        out->has_tab = tab_of(r, &fields[2], &out->tab);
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
    struct lang_world_error werr;
    if (query(&target, &name, 1, &r, &werr) != status_ok) {
        fzta_world_failed(err, &werr);
        return status_failed;
    }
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

void fzta_caller_option(str name, struct buf *out) {
    struct lang_caller caller = {0};
    struct lang_target target = {0};
    lang_target_set_caller(&target, &caller);
    struct lang_field_ref field = user(name);
    struct lang_record *r = nullptr;
    struct lang_world_error werr;
    if (query(&target, &field, 1, &r, &werr) != status_ok) return;
    buf_put(out, text(r, &field));
    lang_free(alloc_heap(), &lang_record_desc, r);
}

STATUS enum status fzta_tab_pane(str tab, uint32_t *pane, struct fzta_cause *err) {
    struct lang_tab_id tid = {0};
    if (!fzta_parse_tab(tab, &tid.id)) {
        fzta_detailf(err, "not a tab: \"%.*s\"", (int)tab.len, tab.ptr);
        return status_failed;
    }
    struct lang_target target = {0};
    lang_target_set_tab(&target, &tid);
    struct lang_field_ref id = known(lang_field_pane_id);
    struct lang_record *r = nullptr;
    struct lang_world_error werr;
    if (query(&target, &id, 1, &r, &werr) != status_ok) {
        fzta_world_failed(err, &werr);
        return status_failed;
    }
    enum status st = status_ok;
    if (!pane_of(r, &id, pane)) {
        fzta_detailf(err, "no pane for tab %.*s", (int)tab.len, tab.ptr);
        st = status_failed;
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

void fzta_tab_folder(str tab, struct buf *out) {
    uint32_t id = 0;
    if (!fzta_parse_tab(tab, &id)) return;
    struct lang_tab_id tid = {id};
    struct lang_target target = {0};
    lang_target_set_tab(&target, &tid);
    struct lang_field_ref fields[] = {user(STR("codex-cwd")), user(STR("claude-cwd")), known(lang_field_pane_path)};
    struct lang_record *r = nullptr;
    struct lang_world_error werr;
    if (query(&target, fields, 3, &r, &werr) != status_ok) return;
    str reports[3];
    for (size_t i = 0; i < 3; i++) reports[i] = text(r, &fields[i]);
    fzta_clean_tab_folder(reports, 3, out);
    lang_free(alloc_heap(), &lang_record_desc, r);
}

// --- Past the fence (handoff.rs) -----------------------------------------------------------------

STATUS enum status fzta_open_outside(str target, const str *args, size_t count, str dir, struct fzta_cause *err) {
    struct lang_world *w = nullptr;
    if (fzta_ask_world(&w, err) != status_ok) return status_failed;
    str *argv = ALLOC(alloc_heap(), str, count + 1);
    argv[0] = target;
    for (size_t i = 0; i < count; i++) argv[i + 1] = args[i];
    struct lang_program program = {.argv = {argv, count + 1}, .working_directory = dir};
    struct lang_outside_open open = {.program = &program};
    struct lang_world_error werr;
    enum status st = lang_world_outside_open(w, &open, &werr);
    if (st != status_ok) fzta_world_failed(err, &werr);
    ALLOC_DROP(alloc_heap(), argv, count + 1);
    return st;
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

STATUS enum status fzta_open_url(str target, struct fzta_cause *err) {
    struct buf url = FZTA_BUF;
    fzta_with_scheme(target, &url);
    enum status st = fzta_open_outside(buf_str(&url), nullptr, 0, STR(""), err);
    buf_drop(&url);
    return st;
}
