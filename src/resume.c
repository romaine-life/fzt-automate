// resume-claude, which `claude --resume` is too: a past Claude session picked from a list by its name, or named by its
// id, and gone on with in this tab.
//
// The list is home's, of every PC's sessions (ix/claude-call): where one was made doesn't matter, and it is accessible
// from anywhere at home (kb claude-sessions-on-cluster-deferred). While home can't be asked, as on the laptop away from
// it, it is of the sessions this PC has the transcripts of.
#include <claude_call.h>
#include <claude_call_elsewhere.h>
#include <claude_call_transcripts.h>
#include <claude_harness_records.h>
#include <retry.h>

#include "fzta.h"
#include "platform/core.h"

enum : uint64_t { RESUME_NAMES_WAIT_MS = 5000 }; // for the names claude-harness kept, which home tells as ix starts
enum : size_t { RESUME_NAME = 40 };              // characters of a name shown

// Asked for: the sessions to go on with, or the one with id. The ask's own, as it may be left.
struct resume_ask {
    struct buf id;
    struct fzta_claude_sessions sessions; // newest first; a name only for the list
    bool home;                            // they are home's, not this PC's
    struct buf why;                       // home couldn't be asked
};

static struct fzta_claude_session *resume_add(struct resume_ask *r, str id, str folder, int64_t last_ms) {
    struct fzta_claude_session *s = FZT_PUSH(&r->sessions);
    *s = (struct fzta_claude_session){FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, last_ms / 1000};
    buf_put(&s->id, id);
    buf_put(&s->folder, folder);
    return s;
}

static bool resume_listed(void *ctx, const struct claude_call_listed *l) {
    struct fzta_claude_session *s = resume_add(ctx, l->session, l->folder, l->last_ms);
    buf_put(&s->name, l->name);
    buf_put(&s->prompt, l->prompt);
    return true;
}

// What claude-harness names a session until it has a name of its own, and what the app before it did.
static bool resume_unnamed(str name) {
    return name.len == 0 || str_eq(name, STR("claude-harness")) || str_eq(name, STR("at-claude"));
}

// One without a name has the one claude-harness kept for it (in titles), else its first prompt's beginning.
static void resume_name(struct fzta_claude_session *s, str titles) {
    if (!resume_unnamed(buf_str(&s->name))) return;
    struct buf kept = FZTA_BUF;
    (void)claude_harness_read_saved_name(titles, buf_str(&s->id), &kept);
    const str name = fzta_trim(buf_str(&kept));
    buf_clear(&s->name);
    if (resume_unnamed(name)) {
        fzta_one_line(buf_str(&s->prompt), RESUME_NAME, &s->name);
    } else {
        buf_put(&s->name, name);
    }
    buf_drop(&kept);
}

// The folder claude-harness kept the names in before home had them, by which they are still asked for.
static void resume_titles(struct buf *out) {
    struct buf home = FZTA_BUF, local = FZTA_BUF, state = FZTA_BUF;
    (void)platform_env(fzt_is_windows() ? platform_env_userprofile : platform_env_home, &home);
    platform_path_join(&local, buf_str(&home), STR(".local"));
    platform_path_join(&state, buf_str(&local), STR("state"));
    platform_path_join(out, buf_str(&state), STR("claude-title"));
    buf_drop(&state);
    buf_drop(&local);
    buf_drop(&home);
}

static void resume_ask_all(struct resume_ask *r, str projects) {
    struct error why;
    struct buf titles = FZTA_BUF;
    resume_titles(&titles);
    r->home = claude_call_sessions_each(resume_listed, r, &why) == status_ok;
    if (r->home) {
        (void)claude_harness_saved_names_wait(buf_str(&titles), RESUME_NAMES_WAIT_MS);
    } else {
        buf_put(&r->why, error_text(&why));
        fzta_claude_sessions_drop(&r->sessions); // what had come
        fzta_claude_sessions(projects, &r->sessions);
    }
    for (size_t i = 0; i < r->sessions.len; i++) resume_name(&r->sessions.items[i], buf_str(&titles));
    buf_drop(&titles);
}

static void resume_ask_one(struct resume_ask *r, str projects) {
    const str id = buf_str(&r->id);
    int64_t last = 0;
    struct error why;
    struct buf folder = FZTA_BUF;
    r->home = claude_call_transcripts_last(&id, 1, &last, &why) == status_ok;
    if (!r->home) buf_put(&r->why, error_text(&why));
    const bool here = fzta_claude_session_folder(projects, id, &folder);
    if (last > 0 || here) (void)resume_add(r, id, buf_str(&folder), last);
    buf_drop(&folder);
}

static void resume_ask_run(void *self) {
    struct resume_ask *r = self;
    struct buf projects = FZTA_BUF;
    claude_call_projects_dir(&projects);
    if (r->id.len > 0) {
        resume_ask_one(r, buf_str(&projects));
    } else {
        resume_ask_all(r, buf_str(&projects));
    }
    buf_drop(&projects);
}

static void resume_ask_drop(void *self) {
    struct resume_ask *r = self;
    buf_drop(&r->id);
    buf_drop(&r->why);
    fzta_claude_sessions_drop(&r->sessions);
    ALLOC_DROP(alloc_heap(), r, 1);
}

// The list as rows, each one's place in it its target.
static void resume_items(const struct fzta_claude_sessions *sessions, struct fzt_items *items) {
    const int64_t now = platform_unix_ms() / 1000;
    struct fzt_item *head = fzt_items_push(items);
    head->depth = -1;
    fzt_strings_push(&head->fields, STR("Name"));
    fzt_strings_push(&head->fields, STR("Folder \xC2\xB7 last active \xC2\xB7 first prompt"));
    for (size_t i = 0; i < sessions->len; i++) {
        const struct fzta_claude_session *s = &sessions->items[i];
        struct fzt_item *it = fzt_items_push(items);
        it->parent_idx = -1;
        it->property_of = -1;
        struct buf name = FZTA_BUF, label = FZTA_BUF, about = FZTA_BUF, at = FZTA_BUF;
        fzta_one_line(buf_str(&s->name), RESUME_NAME, &name);
        if (s->folder.len > 0) {
            fzta_folder_label(buf_str(&s->folder), &label);
            fzta_one_line(buf_str(&label), 24, &about);
            buf_put(&about, STR(" \xC2\xB7 "));
        }
        fzta_ago(s->active != INT64_MIN ? s->active : now, now, &about);
        buf_put(&about, STR(" \xC2\xB7 "));
        fzta_one_line(buf_str(&s->prompt), 120, &about);
        buf_format(&at, "%zu", i);
        fzt_strings_push(&it->fields, buf_str(&name));
        fzt_strings_push(&it->fields, buf_str(&about));
        fzt_item_set_action(it, STR("command"), buf_str(&at));
        buf_drop(&at);
        buf_drop(&about);
        buf_drop(&label);
        buf_drop(&name);
    }
}

// The session picked from the list, words in its search; nullptr: none was.
STATUS static enum status resume_pick(const struct resume_ask *r, str words, const struct fzta_claude_session **picked,
                                      struct fzta_cause *err) {
    *picked = nullptr;
    if (r->sessions.len == 0) {
        if (!r->home) fzta_detail(err, buf_str(&r->why));
        fzta_fail(err, r->home ? STR("there are no Claude sessions yet")
                               : STR("this PC has no Claude sessions, and home couldn't be asked for the others"));
        return status_failed;
    }
    struct fzt_items items = {0};
    resume_items(&r->sessions, &items);
    struct buf title = FZTA_BUF, target = FZTA_BUF;
    buf_format(&title, "Resume a Claude session (%zu%s, newest first)", r->sessions.len,
               r->home ? "" : " on this PC, as home can't be asked");
    bool any = false;
    enum status st = fzta_pick_row_of(&items, buf_str(&title), words, &target, &any, err);
    int64_t i = -1;
    if (st == status_ok && any && fzta_atoi(buf_str(&target), &i) && i >= 0 && (size_t)i < r->sessions.len) {
        *picked = &r->sessions.items[i];
    }
    buf_drop(&target);
    buf_drop(&title);
    return st;
}

// ---- Going on with it

// Whether another PC has the session open, asked of them. The ask's own, as it may be left.
struct resume_open {
    struct buf id;
    bool open;
    struct claude_call_elsewhere where;
};

static void resume_open_run(void *self) {
    struct resume_open *o = self;
    struct retry_stop *stop = retry_stop_new(); // never stopped: each PC has 3 seconds to say
    o->open = claude_call_session_elsewhere(buf_str(&o->id), false, stop, &o->where) && o->where.open;
    if (buf_str(&o->id).ptr[0] == '1') { // TRIAL ONLY: as if it were open on another PC, which said so after a while
        o->open = true;
        buf_clear(&o->where.pc);
        buf_put(&o->where.pc, STR("nelsonpc"));
        o->where.until_ms = platform_unix_ms() - 190 * 1000;
        (void)retry_pause(stop, 900);
    }
    retry_stop_free(stop);
}

static void resume_open_drop(void *self) {
    struct resume_open *o = self;
    buf_drop(&o->id);
    claude_call_elsewhere_drop(&o->where);
    ALLOC_DROP(alloc_heap(), o, 1);
}

// claude-harness takes a session from the PC it is open on and stops what runs there, a turn or its agents: he is asked
// first, also when nothing was said in it for long, as a tool may run for an hour. *go: go on.
STATUS static enum status resume_may_go(str id, bool *go, struct buf *said, struct fzta_cause *err) {
    *go = false;
    struct resume_open *o = ALLOC(alloc_heap(), struct resume_open, 1);
    *o = (struct resume_open){.id = FZTA_BUF};
    claude_call_elsewhere_init(&o->where);
    buf_put(&o->id, id);
    if (!fzta_waited(STR("asking the other PCs whether it is open there"), o, resume_open_run, resume_open_drop)) {
        buf_put(said, STR("stopped waiting: the other PCs hadn't all said whether it is open there"));
        return status_ok;
    }
    enum status st = status_ok;
    *go = !o->open;
    if (o->open) {
        struct fzt_items items = {0};
        struct buf head = FZTA_BUF, target = FZTA_BUF;
        buf_format(&head, "It is open on %.*s", (int)o->where.pc.len, o->where.pc.ptr);
        if (o->where.until_ms > 0) {
            buf_put(&head, STR(", where something was last said "));
            fzta_ago(o->where.until_ms / 1000, platform_unix_ms() / 1000, &head);
        }
        fzta_ask_head(&items, buf_str(&head));
        fzta_ask_row(&items, STR("Go on with it here: a turn that runs there is stopped"), STR("go"));
        fzta_ask_row(&items, STR("Leave it there"), STR(""));
        bool picked = false;
        st = fzta_pick_row(&items, STR("Go on with it here?"), &target, &picked, err);
        *go = st == status_ok && picked && str_eq(buf_str(&target), STR("go"));
        buf_drop(&target);
        buf_drop(&head);
    }
    resume_open_drop(o);
    return st;
}

// Goes on with the session: in the pane of this world it is open in, else in this tab, in its folder.
STATUS static enum status resume_go(const struct fzta_claude_session *s, struct buf *said, struct fzta_cause *err) {
    const str id = buf_str(&s->id);
    bool here = false, go = false;
    uint32_t pane = 0;
    if (fzta_core_claude_pane(id, &here, &pane, err) != status_ok) return status_failed;
    if (here) return fzta_core_show_pane(pane, err);
    enum status st = resume_may_go(id, &go, said, err);
    if (st == status_ok && go) {
        struct buf dir = FZTA_BUF;
        claude_call_session_folder(id, buf_str(&s->folder), &dir); // empty: the pane's
        st = fzta_start_claude(buf_str(&dir), id, err);
        buf_drop(&dir);
    }
    return st;
}

// ---- The commands

// A session's id is a uuid.
static bool resume_is_id(str word) {
    for (size_t i = 0; i < word.len; i++) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? word.ptr[i] != '-' : hex_digit_value(word.ptr[i]) < 0) return false;
    }
    return word.len == 36;
}

// An id alone, words to search for, or nothing.
static bool resume_takes(const struct fzt_strings *args) {
    const str first = args->len > 0 ? buf_str(&args->items[0]) : STR("");
    return !str_starts_with(first, STR("-")) && (args->len < 2 || !resume_is_id(first));
}

STATUS enum status fzta_resume_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (!resume_takes(args)) return fzta_usage_error(err, "resume-claude");
    const str first = args->len > 0 ? buf_str(&args->items[0]) : STR("");
    struct resume_ask *r = ALLOC(alloc_heap(), struct resume_ask, 1);
    *r = (struct resume_ask){.id = FZTA_BUF, .why = FZTA_BUF};
    if (resume_is_id(first)) buf_put(&r->id, first);
    if (!fzta_waited(STR("reading Claude's sessions"), r, resume_ask_run, resume_ask_drop)) {
        buf_put(said, STR(FZTA_WAIT_LEFT));
        return status_ok;
    }
    enum status st = status_ok;
    const struct fzta_claude_session *s = nullptr;
    if (r->id.len == 0) {
        struct buf words = FZTA_BUF;
        fzt_strings_join(&words, args, STR(" "));
        st = resume_pick(r, buf_str(&words), &s, err);
        buf_drop(&words);
    } else if (r->sessions.len > 0) {
        s = &r->sessions.items[0];
    } else {
        if (!r->home) fzta_detail(err, buf_str(&r->why));
        fzta_fail(err, r->home ? STR("no Claude session has this id")
                               : STR("this PC has no Claude session with this id, and home couldn't be asked"));
        st = status_failed;
    }
    if (st == status_ok && s != nullptr) st = resume_go(s, said, err);
    resume_ask_drop(r);
    return st;
}

// `claude`, typed as Claude Code's own command is: Claude in this folder, or with --resume a past session.
STATUS enum status fzta_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                               struct buf *said, struct fzta_cause *err) {
    if (args->len == 0) {
        struct buf dir = FZTA_BUF;
        struct error why;
        enum status st = platform_current_dir(&dir, &why);
        if (st == status_ok) {
            st = fzta_start_claude(buf_str(&dir), STR(""), err);
        } else {
            fzta_detail(err, error_text(&why));
        }
        buf_drop(&dir);
        return st;
    }
    const str first = buf_str(&args->items[0]);
    const struct fzt_strings session = {.items = &args->items[1], .len = args->len - 1};
    if ((!str_eq(first, STR("--resume")) && !str_eq(first, STR("-r"))) || !resume_takes(&session)) {
        return fzta_usage_error(err, "claude");
    }
    return fzta_resume_claude(ctx, out, &session, said, err);
}
