// fzt-files, the file manager: chained choosers, command first, as Nelson designed it (kb fzt-files-command-first; the
// Rust's files/ in fzt-picker). What to do is picked from a list, and then it asks for each thing that needs: a file, a
// folder, a name, a yes. The title is the sentence so far, `move take.wav to ▌`, and Escape takes its last word back.
//
//     fzt-files                                       the list
//     fzt-files rename|move|copy|delete <path>        that, begun with this file or folder; its new path is printed
//     fzt-files new-folder [<folder>]
//
// ix/files does it, as cp and mv do: nothing is ever replaced, and a copy has its name only once it is whole. What is
// logged of it is what was done and how it ended, never a path or a name (kb: the logs go to the NAS).
#include <buildinfo.h>
#include <files.h>
#include <logline.h>
#include <platform/core.h>
#include <platform/file.h>
#include <platform/thread.h>

#include <stdatomic.h>

#include "fzta.h"

#define MANAGE_NAME "fzt-files"
#define MANAGE_TITLE "fzt files"
#define MANAGE_WAITING "\u258c" // the word that is asked for, in the sentence
#ifdef _WIN32
#define MANAGE_BIN "the Recycle Bin"
#else
#define MANAGE_BIN "the Trash"
#endif

// --- The rows of a folder --------------------------------------------------------------------------
//
// As fzt-picker shows them: folders first, hidden ones and files left out but on the way to the folder it opens at.

struct manage_rows {
    struct fzt_provider provider;
    struct fzt_dir_provider dirs;
    struct buf start;
    bool folders_only;
};

static bool manage_hidden(str path, str name) {
#ifdef _WIN32
    (void)name;
    struct platform_file_facts facts;
    struct error ignored;
    return platform_file_facts(path, false, &facts, &ignored) != status_ok || facts.hidden || facts.system;
#else
    (void)path;
    return str_starts_with(name, STR("."));
#endif
}

// Whether path is the folder it opens at, or one that is in.
static bool manage_on_way(const struct manage_rows *r, str path) {
    const str start = buf_str(&r->start);
    return start.len >= path.len && fzt_equal_fold(str_slice(start, 0, path.len), path) &&
           (start.len == path.len || platform_is_separator(start.ptr[path.len]));
}

static void manage_rows_load(void *self, str parent, struct fzt_items *out) {
    const struct manage_rows *r = self;
    struct fzt_items all = {0};
    struct buf path = FZTA_BUF;
    r->dirs.provider.load_children(r->dirs.provider.self, parent, &all);
    for (size_t i = 0; i < all.len; i++) {
        struct fzt_item *it = &all.items[i];
        buf_clear(&path);
        platform_path_join(&path, parent, fzt_item_name(it));
        const bool file = !it->has_children;
        if ((file && r->folders_only) ||
            (manage_hidden(buf_str(&path), fzt_item_name(it)) && !manage_on_way(r, buf_str(&path)))) {
            fzt_item_drop(it);
            continue;
        }
        fzt_set(&it->original, buf_str(&path));
        *fzt_items_push(out) = *it;
    }
    FZT_LIST_DROP(&all);
    buf_drop(&path);
}

static struct manage_rows *manage_rows_new(bool folders_only, str start) {
    struct manage_rows *r = ALLOC(alloc_heap(), struct manage_rows, 1);
    *r = (struct manage_rows){.start = FZTA_BUF, .folders_only = folders_only};
    r->provider = (struct fzt_provider){.self = r, .load_children = manage_rows_load};
    fzt_dir_provider_init(&r->dirs);
    buf_put(&r->start, start);
    return r;
}

static void manage_rows_drop(struct manage_rows *r) {
    fzt_dir_provider_drop(&r->dirs);
    buf_drop(&r->start);
    ALLOC_DROP(alloc_heap(), r, 1);
}

// A picker of a file, or of a folder, that opens where r starts. Its pick's item has the whole path as its original.
static void manage_picker(const struct manage_rows *r, struct fzt_items *items, struct fzt_config *cfg) {
    fzta_ask_head(items, STR("Name"));
    const size_t head = items->len;
    fzt_list_drive_roots(items);
    for (size_t i = head; i < items->len; i++) {
        struct buf root = FZTA_BUF;
        platform_path_join(&root, fzt_item_name(&items->items[i]), STR(""));
        fzt_set(&items->items[i].original, buf_str(&root));
        buf_drop(&root);
    }
    *cfg = (struct fzt_config){.border = true, .tiered = true, .depth_penalty = 5, .header_lines = 1, .scoped_view = true,
                               .hide_palette = true, .folders_only = r->folders_only, .provider = &r->provider};
    *FZT_PUSH(&cfg->nth) = 1;
    fzt_set(&cfg->focused_dir, buf_str(&r->start));
}

STATUS enum status fzta_pick_folder(str start, struct buf *out, struct fzta_cause *err) {
    struct fzt_items items = {0};
    struct fzt_config cfg;
    struct fzt_terminal_pick pick = {0};
    struct buf from = FZTA_BUF;
    struct error why;
    if (start.len == 0 || platform_path_absolute(start, &from, &why) != status_ok || !platform_is_dir(buf_str(&from))) {
        buf_clear(&from);
        (void)platform_home(&from); // none: it opens at the top
    }
    struct manage_rows *r = manage_rows_new(true, buf_str(&from));
    buf_drop(&from);
    manage_picker(r, &items, &cfg);
    fzt_set(&cfg.title, STR("Pick a folder"));
    const enum status st = fzt_terminal_run(&items, &cfg, buildinfo_version(), &pick, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("the folder picker didn't open"));
    } else if (pick.has_item) {
        buf_put(out, buf_str(&pick.item.original));
    }
    fzt_terminal_pick_drop(&pick);
    manage_rows_drop(r);
    return st;
}

// --- What can be done ------------------------------------------------------------------------------

enum manage_ask : uint8_t { manage_ask_none, manage_ask_file, manage_ask_folder, manage_ask_name, manage_ask_sure };
enum manage_what : uint8_t { manage_open, manage_rename, manage_move, manage_copy, manage_delete, manage_make };
enum : size_t { MANAGE_ASKS = 2 };

struct manage_order {
    const char *name;
    const char *about;
    const char *verb;    // the sentence's first word
    const char *working; // while it runs
    const char *before[MANAGE_ASKS]; // the word ahead of each answer in the sentence
    enum manage_ask asks[MANAGE_ASKS];
    enum manage_what what;
};

static const struct manage_order manage_orders[] = {
    {"open file", "Open a file in its app, as a double-click does", "open", "Opening", {"", ""}, {manage_ask_file},
     manage_open},
    {"rename file", "Give a file a new name", "rename", "Renaming", {"", "to"}, {manage_ask_file, manage_ask_name},
     manage_rename},
    {"rename folder", "Give a folder a new name", "rename", "Renaming", {"", "to"},
     {manage_ask_folder, manage_ask_name}, manage_rename},
    {"move file", "Move a file to another folder", "move", "Moving", {"", "to"}, {manage_ask_file, manage_ask_folder},
     manage_move},
    {"move folder", "Move a folder into another folder", "move", "Moving", {"", "to"},
     {manage_ask_folder, manage_ask_folder}, manage_move},
    {"copy file", "Copy a file to another folder", "copy", "Copying", {"", "to"}, {manage_ask_file, manage_ask_folder},
     manage_copy},
    {"copy folder", "Copy a folder and what's in it", "copy", "Copying", {"", "to"},
     {manage_ask_folder, manage_ask_folder}, manage_copy},
    {"delete file", "Move a file to " MANAGE_BIN, "delete", "Deleting", {"", ""}, {manage_ask_file, manage_ask_sure},
     manage_delete},
    {"delete folder", "Move a folder to " MANAGE_BIN, "delete", "Deleting", {"", ""},
     {manage_ask_folder, manage_ask_sure}, manage_delete},
    {"new folder", "Make a folder", "new folder", "Making", {"in", "named"}, {manage_ask_folder, manage_ask_name},
     manage_make},
};
enum : size_t { MANAGE_ORDERS = sizeof manage_orders / sizeof manage_orders[0] };

static const struct manage_order *manage_order_of(str name) {
    for (size_t i = 0; i < MANAGE_ORDERS; i++) {
        if (str_eq(str_from(manage_orders[i].name), name)) return &manage_orders[i];
    }
    return nullptr;
}

// --- An order walked through -----------------------------------------------------------------------

// All of it is the menu's thread's but while an order is done: the menu is frozen then, and answers, done, st and why are
// that thread's until manage_finish.
struct manage {
    atomic_int refs; // the app's, and the thread's of an order being done
    atomic_bool stop;
    struct fzt_live live;
    struct fzta_reach reach;
    const struct manage_order *order; // nullptr: at the list
    struct buf answers[MANAGE_ASKS];
    size_t answered;
    size_t given;      // of those, how many came with the command line
    bool direct;       // begun with one: its end, or leaving it, is the app's
    bool info;         // the info rows are on screen
    bool reported;     // something has been done, so the panel has something to say
    bool finished;     // the direct one is done
    struct buf folder; // where the next chooser opens: the last one used
    int64_t percent;   // the last said
    struct buf now;    // the new path
    enum status st;
    struct error why;
    struct {
        struct manage_rows **items;
        size_t len;
        size_t cap;
    } rows; // every chooser's, until the app ends: a folder may still be read for one that is gone
};

static struct manage *manage_ref(struct manage *m) {
    atomic_fetch_add(&m->refs, 1);
    return m;
}

static void manage_unref(void *self) {
    struct manage *m = self;
    if (atomic_fetch_sub(&m->refs, 1) != 1) return;
    for (size_t i = 0; i < MANAGE_ASKS; i++) buf_drop(&m->answers[i]);
    for (size_t i = 0; i < m->rows.len; i++) manage_rows_drop(m->rows.items[i]);
    FZT_LIST_DROP(&m->rows);
    buf_drop(&m->folder);
    buf_drop(&m->now);
    fzt_live_drop(&m->live);
    fzta_reach_let_go(&m->reach);
    ALLOC_DROP(alloc_heap(), m, 1);
}

static bool manage_asks(const struct manage *m, size_t i) {
    return i < MANAGE_ASKS && m->order->asks[i] != manage_ask_none;
}

static void manage_sentence(const struct manage *m, struct buf *out) {
    buf_put(out, str_from(m->order->verb));
    for (size_t i = 0; manage_asks(m, i); i++) {
        if (m->order->before[i][0] != 0) buf_format(out, " %s", m->order->before[i]);
        buf_put_byte(out, ' ');
        if (i >= m->answered) {
            buf_put(out, STR(MANAGE_WAITING));
            break;
        }
        const str name = platform_path_file_name(buf_str(&m->answers[i]));
        buf_put(out, name.len > 0 ? name : buf_str(&m->answers[i]));
    }
}

static void manage_row(struct fzt_items *items, str name, str about, str target) {
    struct fzt_item *it = fzt_items_push(items);
    it->parent_idx = -1;
    fzt_strings_push(&it->fields, name);
    fzt_strings_push(&it->fields, about);
    if (target.len > 0) fzt_item_set_action(it, STR("command"), target);
}

// A step's settings, with the sentence, or title, on its border.
static void manage_step(const struct manage *m, str title, struct fzt_config *cfg) {
    struct buf sentence = FZTA_BUF;
    if (title.len == 0) manage_sentence(m, &sentence);
    *cfg = (struct fzt_config){.border = true, .tiered = true, .depth_penalty = 5, .hide_palette = true,
                               .show_panel = m->reported};
    *FZT_PUSH(&cfg->nth) = 1;
    fzt_set(&cfg->title, title.len > 0 ? title : buf_str(&sentence));
    buf_drop(&sentence);
}

static void manage_list(const struct manage *m, struct fzt_items *items, struct fzt_config *cfg) {
    for (size_t i = 0; i < MANAGE_ORDERS; i++) {
        const struct manage_order *o = &manage_orders[i];
        manage_row(items, str_from(o->name), str_from(o->about), str_from(o->name));
    }
    manage_row(items, STR("info"), STR("Show this app's repo, build, install path and checkout"), STR("info"));
    manage_row(items, STR("quit"), STR("Close " MANAGE_TITLE), STR("quit"));
    manage_step(m, STR(MANAGE_TITLE), cfg);
}

static void manage_home(struct manage *m) {
    struct fzt_items items = {0};
    struct fzt_config cfg;
    m->order = nullptr;
    m->answered = 0;
    m->info = false;
    manage_list(m, &items, &cfg);
    fzt_live_show(&m->live, &items, &cfg);
}

static void manage_info(struct manage *m) {
    struct fzt_items items = {0};
    struct fzt_config cfg;
    struct buildinfo_lines lines = {0};
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    m->info = true;
    buildinfo_read(STR("ix/fzt-automate"), now, alloc_heap(), &lines);
    for (size_t i = 0; i < lines.len; i++) manage_row(&items, lines.line[i].label, lines.line[i].value, STR(""));
    buildinfo_lines_drop(&lines);
    manage_step(m, STR(MANAGE_TITLE " info: Escape goes back"), &cfg);
    fzt_live_show(&m->live, &items, &cfg);
}

static void manage_run(struct manage *m);

// How many characters of a name are selected when it is changed: a folder's all, a file's up to its extension.
static int64_t manage_stem(str name, bool file) {
    size_t dot = name.len;
    while (file && dot > 0 && name.ptr[dot - 1] != '.') dot--;
    return (int64_t)fzt_rune_count(dot > 1 && file ? str_slice(name, 0, dot - 1) : name);
}

// The chooser for what the order needs next; with nothing more to ask, it is done.
static void manage_next(struct manage *m) {
    struct fzt_items items = {0};
    struct fzt_config cfg;
    const enum manage_ask ask = manage_asks(m, m->answered) ? m->order->asks[m->answered] : manage_ask_none;
    if (ask == manage_ask_none) {
        manage_run(m);
    } else if (ask == manage_ask_file || ask == manage_ask_folder) {
        struct manage_rows *r = manage_rows_new(ask == manage_ask_folder, buf_str(&m->folder));
        *FZT_PUSH(&m->rows) = r;
        manage_picker(r, &items, &cfg);
        struct buf sentence = FZTA_BUF;
        manage_sentence(m, &sentence);
        fzt_set(&cfg.title, buf_str(&sentence));
        buf_drop(&sentence);
        cfg.show_panel = m->reported;
        fzt_live_show(&m->live, &items, &cfg);
    } else if (ask == manage_ask_sure) {
        manage_row(&items, STR("Keep it"), STR("Go back"), STR("keep"));
        manage_row(&items, STR("Move it to " MANAGE_BIN), STR("It can be restored from there"), STR("sure"));
        manage_step(m, STR(""), &cfg);
        fzt_live_show(&m->live, &items, &cfg);
    } else {
        const bool rename = m->order->what == manage_rename;
        const str name = rename ? platform_path_file_name(buf_str(&m->answers[0])) : STR("");
        manage_step(m, STR(""), &cfg);
        fzt_live_show(&m->live, &items, &cfg);
        fzt_live_ask(&m->live, rename ? STR("new name") : STR("folder name"), name,
                     manage_stem(name, m->order->asks[0] == manage_ask_file));
    }
}

static void manage_answer(struct manage *m, str text) {
    buf_clear(&m->answers[m->answered]);
    buf_put(&m->answers[m->answered++], text);
    manage_next(m);
}

// The last answer taken back. Past the first, the order is left: for the list, or the app when it began with it.
static void manage_back(struct manage *m) {
    if (m->answered > m->given) {
        m->answered--;
        manage_next(m);
    } else if (m->direct) {
        fzt_live_close(&m->live);
    } else {
        manage_home(m);
    }
}

// --- An order done, on a thread of its own ---------------------------------------------------------

struct manage_says {
    struct manage *m;
    struct buf text;
    int32_t style;
    bool frozen;
};

static void manage_says_run(void *ctx, struct fzt_state *s) {
    const struct manage_says *say = ctx;
    s->frozen = say->frozen;
    fzt_set_panel(s, buf_str(&say->text), say->style);
}

static void manage_says_drop(void *ctx) {
    struct manage_says *say = ctx;
    buf_drop(&say->text);
    ALLOC_DROP(alloc_heap(), say, 1);
}

// text (taken) on the panel, the menu frozen or let go.
static void manage_say(const struct manage *m, struct buf text, int32_t style, bool frozen) {
    struct manage_says *say = ALLOC(alloc_heap(), struct manage_says, 1);
    *say = (struct manage_says){.text = text, .style = style, .frozen = frozen};
    fzt_live_update(&m->live, (struct fzt_live_call){.run = manage_says_run, .drop = manage_says_drop, .ctx = say});
}

static str manage_subject(const struct manage *m) {
    const str name = platform_path_file_name(buf_str(&m->answers[0]));
    return name.len > 0 ? name : buf_str(&m->answers[0]);
}

static bool manage_stopped(void *ctx) { return atomic_load(&((struct manage *)ctx)->stop); }

static void manage_copied(void *ctx, uint64_t done, uint64_t total) {
    struct manage *m = ctx;
    const int64_t percent = total > 0 ? (int64_t)(done >= total ? 100 : done * 100 / total) : 100;
    if (percent == m->percent) return;
    m->percent = percent;
    struct buf text = FZTA_BUF;
    const str subject = manage_subject(m);
    buf_format(&text, "%s %.*s: %lld%%. Escape stops it.", m->order->working, (int)subject.len, subject.ptr,
               (long long)percent);
    manage_say(m, text, FZT_PANEL_RUNNING, true);
}

// What was done, on the panel.
static void manage_done_text(const struct manage *m, struct buf *out) {
    const str subject = manage_subject(m), now = platform_path_file_name(buf_str(&m->now));
    const str to = buf_str(&m->answers[1]);
    switch (m->order->what) {
    case manage_open: buf_format(out, "Opened %.*s", (int)subject.len, subject.ptr); break;
    case manage_rename:
        buf_format(out, "Renamed %.*s to %.*s", (int)subject.len, subject.ptr, (int)now.len, now.ptr);
        break;
    case manage_move:
    case manage_copy:
        buf_format(out, "%s %.*s to %.*s", m->order->what == manage_move ? "Moved" : "Copied", (int)subject.len,
                   subject.ptr, (int)to.len, to.ptr);
        break;
    case manage_delete: buf_format(out, "Moved %.*s to " MANAGE_BIN, (int)subject.len, subject.ptr); break;
    case manage_make: buf_format(out, "Made %.*s", (int)m->now.len, m->now.ptr); break;
    }
}

// How it went (the menu's thread). After a failure the last thing is asked for again, so nothing filled in is lost.
static void manage_finish(void *ctx, struct fzt_state *s) {
    (void)s;
    struct manage *m = ctx;
    const bool ok = m->st == status_ok, stopped = !ok && str_eq(error_text(&m->why), STR("stopped"));
    fzt_live_on_abort(&m->live, (struct fzt_live_hook){0});
    const struct platform_log_field fields[] = {
        {STR("what"), str_from(m->order->name), true},
        {STR("ended"), ok ? STR("done") : stopped ? STR("stopped") : STR("failed"), true},
    };
    platform_log_fields(logline_level_info, STR("the file manager did something"), fields, 2);
    struct buf text = FZTA_BUF;
    if (ok) manage_done_text(m, &text);
    else if (stopped) buf_put(&text, STR("Stopped. Nothing was left behind."));
    else buf_put(&text, error_text(&m->why));
    manage_say(m, text, ok ? FZT_PANEL_OK : FZT_PANEL_FAILED, false);
    if (!ok) {
        m->answered--;
        manage_next(m);
    } else if (m->direct) {
        m->finished = true;
        fzt_live_close(&m->live);
    } else {
        const str folder = platform_path_parent(buf_str(&m->now));
        if (platform_is_dir(folder)) {
            buf_clear(&m->folder);
            buf_put(&m->folder, folder);
        }
        manage_home(m);
    }
}

static void manage_work(void *arg) {
    struct manage *m = arg;
    fzta_reach_give(m->reach);
    const struct files_job job = {.stop = manage_stopped, .copied = manage_copied, .ctx = m};
    const str it = buf_str(&m->answers[0]), to = buf_str(&m->answers[1]);
    struct fzta_cause why = {0};
    switch (m->order->what) {
    case manage_open:
        m->st = platform_file_exists(it) ? fzta_open_outside(it, nullptr, 0, STR(""), &why) : status_failed;
        if (m->st == status_ok) {
            buf_put(&m->now, it);
        } else if (why.len == 0) {
            error_set(&m->why, "it is no longer there");
        } else {
            struct buf text = FZTA_BUF;
            fzta_cause_text(&why, &text);
            error_set(&m->why, "it couldn't be opened: %.*s", (int)text.len, text.ptr);
            buf_drop(&text);
        }
        break;
    case manage_rename: m->st = files_one_rename(it, to, &m->now, &m->why); break;
    case manage_move: m->st = files_one_move(it, to, &job, &m->now, &m->why); break;
    case manage_copy: m->st = files_one_copy(it, to, &job, &m->now, &m->why); break;
    case manage_delete:
        m->st = files_one_trash(it, &m->why);
        if (m->st == status_ok) buf_put(&m->now, it);
        break;
    case manage_make: m->st = files_one_make(it, to, &m->now, &m->why); break;
    }
    fzta_cause_drop(&why);
    if (fzta_reach_enter()) {
        lang_world_done(fzta_world_here());
        fzta_reach_leave();
    }
    struct fzt_live live;
    fzt_live_clone(&m->live, &live);
    fzt_live_update(&live, (struct fzt_live_call){.run = manage_finish, .drop = manage_unref, .ctx = m});
    fzt_live_drop(&live);
}

static void manage_abort(void *ctx) { atomic_store(&((struct manage *)ctx)->stop, true); }

// Does what is filled in off the menu's thread, the menu frozen meanwhile; Escape stops what can be stopped. ix doesn't
// change to a new build in the middle of it, which would end a copy half made.
static void manage_run(struct manage *m) {
    struct fzt_items items = {0};
    struct fzt_config cfg;
    struct buf text = FZTA_BUF;
    const str subject = manage_subject(m);
    atomic_store(&m->stop, false);
    buf_clear(&m->now);
    m->percent = -1;
    m->reported = true;
    manage_step(m, STR(""), &cfg);
    fzt_live_show(&m->live, &items, &cfg);
    fzt_live_on_abort(&m->live, (struct fzt_live_hook){.run = manage_abort, .drop = manage_unref, .ctx = manage_ref(m)});
    buf_format(&text, "%s %.*s\u2026", m->order->working, (int)subject.len, subject.ptr);
    manage_say(m, text, FZT_PANEL_RUNNING, true);
    lang_world_busy(fzta_world_here(), m->order->what == manage_copy ? STR("a copy of files") : STR("a change to files"));
    struct platform_thread *t = nullptr;
    if (platform_thread_start(manage_work, manage_ref(m), 0, "fzt-files", &t, &m->why) == status_ok) {
        platform_thread_detach(t);
        return;
    }
    lang_world_done(fzta_world_here());
    m->st = status_failed;
    fzt_live_update(&m->live, (struct fzt_live_call){.run = manage_finish, .drop = manage_unref, .ctx = m});
}

// --- The app ---------------------------------------------------------------------------------------

static void manage_setup(void *self, struct fzt_live *live) {
    struct manage *m = self;
    fzt_live_clone(live, &m->live);
    if (m->order != nullptr) manage_next(m);
}

static void manage_on_pick(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    (void)live;
    struct manage *m = self;
    const str kind = buf_str(&pick->kind);
    const bool cancel = str_eq(kind, STR("cancel"));
    const str target = pick->has_item && pick->item.has_action ? buf_str(&pick->item.action_target) : STR("");
    if (m->info) {
        manage_home(m);
    } else if (m->order == nullptr) {
        if (cancel || str_eq(target, STR("quit"))) {
            fzt_live_close(&m->live);
        } else if (str_eq(target, STR("info"))) {
            manage_info(m);
        } else {
            m->order = manage_order_of(target);
            if (m->order != nullptr) manage_next(m);
        }
    } else if (cancel) {
        manage_back(m);
    } else if (str_eq(kind, STR("input"))) {
        manage_answer(m, buf_str(&pick->text));
    } else if (str_eq(kind, STR("select")) && manage_asks(m, m->answered)) {
        const bool sure = m->order->asks[m->answered] == manage_ask_sure;
        if (sure && !str_eq(target, STR("sure"))) manage_back(m);
        else if (sure) manage_answer(m, target);
        else if (pick->has_item && pick->item.original.len > 0) manage_answer(m, buf_str(&pick->item.original));
    }
}

// The order the words name, begun with the path given.
STATUS static enum status manage_direct(struct manage *m, const struct fzt_strings *args, struct fzta_cause *err) {
    const str verb = buf_str(&args->items[0]);
    const bool make = str_eq(verb, STR("new-folder"));
    if (args->len > 2 || (!make && (args->len != 2 || (!str_eq(verb, STR("rename")) && !str_eq(verb, STR("move")) &&
                                                       !str_eq(verb, STR("copy")) && !str_eq(verb, STR("delete")))))) {
        return fzta_usage_error(err, MANAGE_NAME);
    }
    m->direct = true;
    m->order = make ? manage_order_of(STR("new folder")) : nullptr;
    if (args->len < 2) return status_ok;
    struct error why;
    struct buf *path = &m->answers[0];
    if (platform_path_absolute(buf_str(&args->items[1]), path, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("that path can't be read"));
        return status_failed;
    }
    const enum platform_there there = platform_file_there(buf_str(path), &why);
    if (there == platform_there_unknown) {
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "%.*s can't be read", (int)path->len, path->ptr);
        return status_failed;
    }
    if (there == platform_there_nothing || (make && there != platform_there_folder)) {
        fzta_failf(err, "%.*s %s", (int)path->len, path->ptr, make ? "isn't a folder" : "doesn't exist");
        return status_failed;
    }
    if (!make) {
        struct buf name = FZTA_BUF;
        buf_format(&name, "%.*s %s", (int)verb.len, verb.ptr, there == platform_there_folder ? "folder" : "file");
        m->order = manage_order_of(buf_str(&name));
        buf_drop(&name);
        buf_clear(&m->folder);
        buf_put(&m->folder, platform_path_parent(buf_str(path)));
    }
    m->answered = 1;
    m->given = 1;
    return status_ok;
}

STATUS enum status fzta_files(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                              struct buf *said, struct fzta_cause *err) {
    (void)out;
    struct manage *m = ALLOC(alloc_heap(), struct manage, 1);
    *m = (struct manage){.refs = 1, .reach = fzta_reach_here(), .folder = FZTA_BUF, .now = FZTA_BUF, .st = status_failed};
    for (size_t i = 0; i < MANAGE_ASKS; i++) m->answers[i] = FZTA_BUF;
    buf_put(&m->folder, ctx->dir);
    enum status st = args->len > 0 ? manage_direct(m, args, err) : status_ok;
    if (st == status_ok) {
        struct fzt_items items = {0};
        struct fzt_config cfg;
        struct error why;
        if (m->order == nullptr) manage_list(m, &items, &cfg);
        else manage_step(m, STR(""), &cfg);
        const struct fzt_terminal_app app = {.self = m, .setup = manage_setup, .on_pick = manage_on_pick};
        st = fzt_terminal_run_loop(&items, &cfg, buildinfo_version(), &app, &why);
        if (st != status_ok) {
            fzta_detail(err, error_text(&why));
            fzta_fail(err, STR("the file manager didn't open"));
        }
        atomic_store(&m->stop, true); // a copy the tab was closed on ends, and leaves nothing behind
        if (m->finished) buf_put(said, buf_str(&m->now));
    }
    manage_unref(m);
    return st;
}
