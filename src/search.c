// claude-search (the Rust's builtin_claude_search.rs): searches every past Claude session in ix's own records of them,
// claude-call's transcript entries by their word index (claude_call_transcripts.h), as ix/search does, best first,
// and opens the one picked in VS Code (on Linux, Kate) as Markdown, at the entry that matched, or deletes it for good, or its whole
// session, once Nelson has said yes to what that does (backend plan's "he can delete anything at any time"). On every platform alike: the entries
// are in claude-call's database, which ix's backend keeps, asked from any PC.
#include <base/ascii.h>
#include <buildinfo.h>

#include "fzta.h"
#include "platform/core.h"
#include "platform/tty.h"

#define SEARCH_LIMIT 300

// A time as "2006-01-02 15:04" in this PC's zone.
static void local_minute(int64_t secs, struct buf *out) {
    date_format(out, fzta_local_moment(secs), "2006-01-02 15:04");
}

// An entry's time as Claude Code wrote it, in this PC's zone to the minute; nothing when it has none.
static void search_minute(str time, struct buf *out) {
    struct date_moment m;
    if (date_rfc3339_parse(time, &m)) local_minute(m.unix, out);
}

// Who said an entry, as a heading names them: Claude, Nelson, or the record's word (agent, tool, system).
static str search_speaker(str who) {
    if (str_eq(who, STR("claude"))) return STR("Claude");
    if (str_eq(who, STR("nelson"))) return STR("Nelson");
    return who;
}

struct hit {
    struct buf transcript;
    uint64_t place;
    struct buf session;
    struct buf time;
    struct buf who;
    struct buf text;
};

struct hits {
    struct hit *items;
    size_t len;
    size_t cap;
};

static void hits_drop(struct hits *h) {
    for (size_t i = 0; i < h->len; i++) {
        buf_drop(&h->items[i].transcript);
        buf_drop(&h->items[i].session);
        buf_drop(&h->items[i].time);
        buf_drop(&h->items[i].who);
        buf_drop(&h->items[i].text);
    }
    FZT_LIST_DROP(h);
}

// --- The search, by the records' word index ------------------------------------------------------

// Each entry the index found, best first, up to SEARCH_LIMIT; one that said nothing has nothing to show.
static bool search_found(void *ctx, const struct claude_call_said *e) {
    struct hits *h = ctx;
    if (e->text.len == 0) return true;
    if (h->len == SEARCH_LIMIT) return false;
    struct hit *n = FZT_PUSH(h);
    *n = (struct hit){FZTA_BUF, e->place, FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF};
    buf_put(&n->transcript, e->transcript);
    buf_put(&n->session, e->session);
    buf_put(&n->time, e->time);
    buf_put(&n->who, e->who);
    buf_put(&n->text, e->text);
    return true;
}

// --- The transcript as Markdown, from its records ------------------------------------------------

struct session_md {
    uint64_t place;   // the hit's
    struct buf md;
    size_t written;   // the line the next entry starts at
    size_t jump;      // the hit's line
};

static bool search_render(void *ctx, const struct claude_call_said *e) {
    struct session_md *s = ctx;
    if (e->place == s->place) s->jump = s->written;
    if (e->text.len == 0) return true;
    size_t from = s->md.len;
    if (e->time.len > 0) buf_format(&s->md, "<!-- %.*s -->\n", (int)e->time.len, e->time.ptr);
    str who = search_speaker(e->who);
    buf_format(&s->md, "## %.*s\n\n", (int)who.len, who.ptr);
    buf_put(&s->md, fzta_trim(e->text));
    buf_put(&s->md, STR("\n\n"));
    for (size_t k = from; k < s->md.len; k++) s->written += s->md.ptr[k] == '\n';
    return true;
}

// The folder the sessions are written to as Markdown, and a transcript's file there: a subagent's is named below its
// session's folder, so one file name is made of it.
static void md_folder(struct buf *dir) {
    struct buf temp = FZTA_BUF;
    platform_temp_dir(&temp);
    platform_path_join(dir, buf_str(&temp), STR("claude-search"));
    buf_drop(&temp);
}

static void md_name(str transcript, struct buf *name) {
    for (size_t k = 0; k < transcript.len; k++) {
        char c = transcript.ptr[k];
        buf_put_byte(name, c == '/' || c == '\\' ? '-' : c);
    }
    buf_put(name, STR(".md"));
}

// Writes the hit's session as Markdown to the temp folder: the file and the line to open at.
STATUS static enum status write_session(const struct hit *h, struct buf *target, struct fzta_cause *err) {
    struct session_md s = {.place = h->place, .md = FZTA_BUF, .written = 5, .jump = 1};
    buf_format(&s.md, "# Claude session %.*s\n\n<!-- %.*s -->\n\n", (int)h->session.len, h->session.ptr,
               (int)h->transcript.len, h->transcript.ptr);
    struct error why;
    enum status st = claude_call_transcript_read(buf_str(&h->transcript), search_render, &s, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("the session's records couldn't be read"));
        buf_drop(&s.md);
        return st;
    }
    struct buf dir = FZTA_BUF;
    struct buf out_path = FZTA_BUF;
    struct buf name = FZTA_BUF;
    md_folder(&dir);
    md_name(buf_str(&h->transcript), &name);
    platform_path_join(&out_path, buf_str(&dir), buf_str(&name));
    st = platform_dir_create_all(buf_str(&dir), &why);
    if (st == status_ok) st = platform_file_write(buf_str(&out_path), buf_str(&s.md), &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else {
        buf_format(target, "%.*s:%zu", (int)out_path.len, out_path.ptr, s.jump);
    }
    buf_drop(&s.md);
    buf_drop(&name);
    buf_drop(&out_path);
    buf_drop(&dir);
    return st;
}

// --- Deleting for good ---------------------------------------------------------------------------

void fzta_ask_row(struct fzt_items *items, str text, str target) {
    struct fzt_item *it = fzt_items_push(items);
    it->parent_idx = -1;
    it->property_of = -1;
    fzt_strings_push(&it->fields, text);
    fzt_item_set_action(it, STR("command"), target);
}

void fzta_ask_head(struct fzt_items *items, str text) {
    struct fzt_item *head = fzt_items_push(items);
    head->depth = -1;
    fzt_strings_push(&head->fields, text);
}

void fzta_forget_items(const struct fzta_forget *f, str line, struct fzt_items *items) {
    struct buf what = FZTA_BUF;
    if (f->place > 0) {
        buf_put(&what, line);
    } else {
        buf_format(&what, "All %llu lines", (unsigned long long)f->size.lines);
        if (f->size.agents > 0) {
            buf_format(&what, ", and its %llu subagents' %llu", (unsigned long long)f->size.agents,
                       (unsigned long long)f->size.agent_lines);
        }
    }
    fzta_ask_head(items, buf_str(&what));
    buf_drop(&what);
    fzta_ask_row(items, STR("No, keep it"), STR(""));
    fzta_ask_row(items, STR("Yes, delete it for good"), STR(FZTA_FORGET_YES));
    // Each a row, so all of it is on the screen; picked, it is no yes.
    static const char *const says[] = {
        "Goes: from ix's record of Claude's sessions now, and its backups within hours. Azure keeps a sealed copy 14 more days.",
        "Goes: from Claude's own file on each PC, once the session isn't open there. Claude no longer knows it then.",
        "Stays: the NAS's copy, if it has one, and that copy's backups. ix deletes nothing there.",
        "Goes: from the window it was said in, if open, and from that PC's save of it.",
        "Stays: copies of open windows from before this version, for up to about three months.",
        "Stays: whatever else repeats it: an answer, a summary, a file, a message still waiting, what you typed and didn't send.",
    };
    for (size_t i = 0; i < sizeof says / sizeof says[0]; i++) fzta_ask_row(items, str_from(says[i]), STR(""));
}

// This PC's Markdown copies of the session, written when it was opened: "<session>.md", and one for each other transcript
// of it.
STATUS static enum status forget_copies(str session, struct fzta_cause *err) {
    struct buf dir = FZTA_BUF;
    struct buf path = FZTA_BUF;
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    md_folder(&dir);
    struct error why;
    enum status st = platform_is_dir(buf_str(&dir)) ? platform_dir_list(buf_str(&dir), &names, &why) : status_ok;
    for (size_t i = 0; st == status_ok && i < names.len; i++) {
        str name = buf_str(&names.items[i]);
        bool of_it = name.len > session.len && str_starts_with(name, session) &&
                     (name.ptr[session.len] == '.' || name.ptr[session.len] == '-');
        if (!of_it) continue;
        buf_clear(&path);
        platform_path_join(&path, buf_str(&dir), name);
        st = platform_file_remove(buf_str(&path), &why);
    }
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "it is deleted, but a copy opened from here before is still in %.*s", (int)dir.len, dir.ptr);
    }
    platform_buf_list_drop(&names);
    buf_drop(&path);
    buf_drop(&dir);
    return st;
}

bool fzta_nelson_here(struct fzta_cause *err) {
    bool screen = fzta_is_pane_app() || (platform_tty_is_terminal() && platform_tty_stdout_is_terminal());
    if (!screen || platform_env_is_set(platform_env_claude_session)) {
        fzta_failf(err, "only Nelson deletes for good, on a screen: nothing was deleted");
        return false;
    }
    return true;
}

// The delete asked for, or how much there is of the session: the ask's own, as it may be left.
struct forget_ask {
    struct buf session;
    struct buf transcript;
    uint64_t place;
    int64_t until_ms;
    struct claude_call_session_size size;
    uint64_t lines;
    enum status st;
    struct fzta_cause err;
};

static struct forget_ask *forget_ask_new(const struct fzta_forget *f, int64_t until_ms) {
    struct forget_ask *a = ALLOC(alloc_heap(), struct forget_ask, 1);
    *a = (struct forget_ask){.session = FZTA_BUF,
                             .transcript = FZTA_BUF,
                             .place = f->place,
                             .until_ms = until_ms,
                             .st = status_failed};
    buf_put(&a->session, f->session);
    buf_put(&a->transcript, f->transcript);
    return a;
}

static void forget_ask_drop(void *self) {
    struct forget_ask *a = self;
    buf_drop(&a->session);
    buf_drop(&a->transcript);
    fzta_cause_drop(&a->err);
    ALLOC_DROP(alloc_heap(), a, 1);
}

// The ask's end, its failure into err; it is let go.
STATUS static enum status forget_ask_end(struct forget_ask *a, struct fzta_cause *err) {
    enum status st = a->st;
    *err = a->err;
    a->err = (struct fzta_cause){0};
    forget_ask_drop(a);
    return st;
}

static void size_ask_run(void *self) {
    struct forget_ask *a = self;
    struct error why;
    a->st = claude_call_session_lines(buf_str(&a->session), &a->size, &why);
    if (a->st == status_ok) return;
    fzta_detail(&a->err, error_text(&why));
    fzta_fail(&a->err, STR("how much the session has couldn't be asked: nothing was deleted"));
}

static void forget_ask_run(void *self) {
    struct forget_ask *a = self;
    struct error why;
    a->st = a->place > 0 ? claude_call_line_forget(buf_str(&a->transcript), a->place, &a->lines, &why)
                         : claude_call_session_forget(buf_str(&a->session), a->until_ms, &a->lines, &why);
    if (a->st != status_ok) {
        fzta_detail(&a->err, error_text(&why));
        fzta_failf(&a->err, "it couldn't all be deleted (%llu lines were): search and delete again",
                   (unsigned long long)a->lines);
        return;
    }
    a->st = forget_copies(buf_str(&a->session), &a->err);
}

static void forget_ask_left(void *self) {
    struct forget_ask *a = self;
    if (a->st != status_ok) fzta_delete_left("claude-search", &a->err);
    forget_ask_drop(a);
}

enum status fzta_forget(const struct fzta_forget *f, int64_t until_ms, uint64_t *lines, bool *left,
                        struct fzta_cause *err) {
    *left = false;
    if (!fzta_nelson_here(err)) return status_failed;
    struct forget_ask *a = forget_ask_new(f, until_ms);
    *left = !fzta_waited(STR(FZTA_DELETE_WAIT), a, forget_ask_run, forget_ask_left);
    if (*left) return status_ok;
    *lines = a->lines;
    return forget_ask_end(a, err);
}

// How much the session has, into f's size.
STATUS static enum status forget_size(struct fzta_forget *f, bool *left, struct fzta_cause *err) {
    struct forget_ask *a = forget_ask_new(f, 0);
    *left = !fzta_waited(STR("asking how much the session has"), a, size_ask_run, forget_ask_drop);
    if (*left) return status_ok;
    f->size = a->size;
    return forget_ask_end(a, err);
}

// What to do with the hit picked: *open, or what is deleted and what is said of it; neither when Nelson closes it.
STATUS static enum status picked_hit(const struct hit *h, bool *open, struct buf *said, struct fzta_cause *err) {
    struct buf line = FZTA_BUF;
    struct buf target = FZTA_BUF;
    fzta_one_line(buf_str(&h->text), 100, &line);
    struct fzt_items items = {0};
    fzta_ask_head(&items, buf_str(&line));
    fzta_ask_row(&items, STR("open"), STR("open"));
    fzta_ask_row(&items, STR("delete this for good"), STR("line"));
    fzta_ask_row(&items, STR("delete the whole session for good"), STR("session"));
    bool picked = false;
    enum status st = fzta_pick_row(&items, STR("What to do with it"), &target, &picked, err);
    *open = st == status_ok && picked && str_eq(buf_str(&target), STR("open"));
    if (st == status_ok && picked && !*open) {
        bool whole = str_eq(buf_str(&target), STR("session"));
        struct fzta_forget f = {.session = buf_str(&h->session),
                                .transcript = buf_str(&h->transcript),
                                .place = whole ? 0 : h->place};
        // What is written after he was told how much there is stays.
        int64_t until_ms = platform_unix_ms();
        bool left = false;
        if (whole) st = forget_size(&f, &left, err);
        picked = false;
        if (left) buf_put(said, STR(FZTA_WAIT_LEFT ", and nothing was deleted"));
        if (st == status_ok && !left) {
            struct fzt_items ask = {0};
            fzta_forget_items(&f, buf_str(&line), &ask);
            buf_clear(&target);
            st = fzta_pick_row(&ask, whole ? STR("Delete this whole session for good?") : STR("Delete this for good?"),
                               &target, &picked, err);
        }
        if (st == status_ok && picked && str_eq(buf_str(&target), STR(FZTA_FORGET_YES))) {
            uint64_t lines = 0;
            st = fzta_forget(&f, until_ms, &lines, &left, err);
            if (left) buf_put(said, STR(FZTA_DELETE_LEFT));
            else if (st == status_ok) buf_format(said, "%llu line%s deleted for good", (unsigned long long)lines, lines == 1 ? "" : "s");
        }
    }
    buf_drop(&target);
    buf_drop(&line);
    return st;
}

// --- claude-search -------------------------------------------------------------------------------

static void ask_setup(void *self, struct fzt_live *live) {
    (void)self;
    fzt_live_ask(live, STR("words to search for"), STR(""), 0);
}

static void ask_answered(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    if (str_eq(buf_str(&pick->kind), STR("input"))) buf_put((struct buf *)self, fzta_trim(buf_str(&pick->text)));
    fzt_live_close(live);
}

// Asks for the words in the pane, as the results are shown, so it waits as a menu does; none on Escape.
STATUS static enum status ask_words(struct buf *words, struct fzta_cause *err) {
    struct fzt_items items = {0};
    struct fzt_config cfg = {.border = true, .hide_palette = true};
    fzt_set(&cfg.title, STR("Search past Claude sessions"));
    const struct fzt_terminal_app app = {.self = words, .setup = ask_setup, .on_pick = ask_answered};
    struct error why;
    enum status st = fzt_terminal_run_loop(&items, &cfg, buildinfo_version(), &app, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("the words couldn't be asked for here: claude-search <words>"));
    }
    return st;
}

// A search asked for: the ask's own, as it may be left.
struct find_ask {
    struct buf words;
    struct hits hits;
    uint64_t matched;
    bool some; // none has all of the words
    enum status st;
    struct error why;
};

static void find_ask_run(void *self) {
    struct find_ask *f = self;
    bool more = false;
    const struct claude_call_find find = {.words = buf_str(&f->words), .most = SEARCH_LIMIT};
    f->st = claude_call_transcripts_find(&find, search_found, &f->hits, &more, &f->some, &f->matched, &f->why);
}

static void find_ask_drop(void *self) {
    struct find_ask *f = self;
    buf_drop(&f->words);
    hits_drop(&f->hits);
    ALLOC_DROP(alloc_heap(), f, 1);
}

// The hit's session written to open, asked for: the ask's own, as it may be left.
struct open_ask {
    struct hit hit; // its transcript, session and place
    struct buf target;
    enum status st;
    struct fzta_cause err;
};

static void open_ask_run(void *self) {
    struct open_ask *o = self;
    o->st = write_session(&o->hit, &o->target, &o->err);
}

static void open_ask_drop(void *self) {
    struct open_ask *o = self;
    buf_drop(&o->hit.transcript);
    buf_drop(&o->hit.session);
    buf_drop(&o->target);
    fzta_cause_drop(&o->err);
    ALLOC_DROP(alloc_heap(), o, 1);
}

// Writes h's session to open: its file and line in target, or *left when the person left the wait.
STATUS static enum status open_session(const struct hit *h, struct buf *target, bool *left, struct fzta_cause *err) {
    struct open_ask *o = ALLOC(alloc_heap(), struct open_ask, 1);
    *o = (struct open_ask){.hit = {.transcript = FZTA_BUF, .place = h->place, .session = FZTA_BUF},
                           .target = FZTA_BUF,
                           .st = status_failed};
    buf_put(&o->hit.transcript, buf_str(&h->transcript));
    buf_put(&o->hit.session, buf_str(&h->session));
    *left = !fzta_waited(STR("reading the session"), o, open_ask_run, open_ask_drop);
    if (*left) return status_ok;
    buf_put(target, buf_str(&o->target));
    *err = o->err;
    o->err = (struct fzta_cause){0};
    enum status st = o->st;
    open_ask_drop(o);
    return st;
}

// Opens at, the written session's "<file>:<line>", in the PC's editor: VS Code on Windows, Kate on Linux.
STATUS static enum status search_editor(str at, struct fzta_cause *err) {
#ifdef _WIN32
    struct buf code = FZTA_BUF;
    fzta_code_program(&code);
    const str rest[] = {STR("-g"), at};
    enum status st = fzta_open_outside(buf_str(&code), rest, 2, STR(""), err);
    if (st != status_ok) fzta_failf(err, "VS Code didn't open %.*s", (int)at.len, at.ptr);
    buf_drop(&code);
#else
    size_t colon = at.len;
    while (colon > 0 && at.ptr[colon - 1] != ':') colon--;
    const str rest[] = {STR("--line"), str_slice(at, colon, at.len - colon), str_slice(at, 0, colon > 0 ? colon - 1 : 0)};
    enum status st = fzta_open_outside(STR("kate"), rest, 3, STR(""), err);
    if (st != status_ok) fzta_failf(err, "Kate didn't open %.*s", (int)at.len, at.ptr);
#endif
    return st;
}

STATUS enum status fzta_claude_search(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    struct buf words = FZTA_BUF;
    for (size_t i = 0; i < args->len; i++) {
        if (i > 0) buf_put_byte(&words, ' ');
        buf_put(&words, buf_str(&args->items[i]));
    }
    if (words.len == 0) {
        enum status asked = ask_words(&words, err);
        if (asked != status_ok || words.len == 0) {
            buf_drop(&words);
            return asked;
        }
    }
    struct find_ask *asked = ALLOC(alloc_heap(), struct find_ask, 1);
    *asked = (struct find_ask){.words = FZTA_BUF, .st = status_failed};
    buf_put(&asked->words, buf_str(&words));
    if (!fzta_waited(STR("searching Claude's sessions"), asked, find_ask_run, find_ask_drop)) {
        buf_put(said, STR(FZTA_WAIT_LEFT));
        buf_drop(&words);
        return status_ok;
    }
    struct hits hits = asked->hits;
    asked->hits = (struct hits){0};
    uint64_t matched = asked->matched;
    bool some = asked->some;
    struct error why = asked->why;
    enum status st = asked->st;
    find_ask_drop(asked);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("Claude's sessions couldn't be searched"));
    }
    if (st == status_ok && hits.len == 0) {
        struct buf quoted = FZTA_BUF;
        ascii_quote(&quoted, ascii_quote_go, buf_str(&words));
        fzta_failf(err, "nothing in Claude's past sessions matches %.*s", (int)quoted.len, quoted.ptr);
        buf_drop(&quoted);
        st = status_failed;
    }
    struct buf target = FZTA_BUF;
    bool picked = false;
    if (st == status_ok) {
        struct fzt_items items = {0};
        struct fzt_item *head = fzt_items_push(&items);
        head->depth = -1;
        // Two columns: fzt draws a row's first two alone.
        fzt_strings_push(&head->fields, STR("When"));
        fzt_strings_push(&head->fields, STR("Who \xC2\xB7 match"));
        for (size_t i = 0; i < hits.len; i++) {
            const struct hit *h = &hits.items[i];
            struct fzt_item *it = fzt_items_push(&items);
            it->parent_idx = -1;
            it->property_of = -1;
            struct buf when = FZTA_BUF;
            struct buf text = FZTA_BUF;
            struct buf at = FZTA_BUF;
            search_minute(buf_str(&h->time), &when);
            buf_put(&text, search_speaker(buf_str(&h->who)));
            buf_put(&text, STR(" \xC2\xB7 "));
            fzta_one_line(buf_str(&h->text), 160, &text);
            buf_format(&at, "%zu", i);
            fzt_strings_push(&it->fields, buf_str(&when));
            fzt_strings_push(&it->fields, buf_str(&text));
            fzt_item_set_action(it, STR("command"), buf_str(&at));
            buf_drop(&at);
            buf_drop(&text);
            buf_drop(&when);
        }
        struct buf title = FZTA_BUF;
        if (some) {
            buf_format(&title, "none has every word of %.*s: the best %zu that have some", (int)words.len, words.ptr, hits.len);
        } else if (matched > hits.len) {
            buf_format(&title, "the best %zu of %llu matches for %.*s", hits.len, (unsigned long long)matched,
                       (int)words.len, words.ptr);
        } else {
            buf_format(&title, "%zu matches for %.*s, best first", hits.len, (int)words.len, words.ptr);
        }
        st = fzta_pick_row(&items, buf_str(&title), &target, &picked, err);
        buf_drop(&title);
    }
    if (st == status_ok && picked) {
        int64_t i = -1;
        if (!fzta_atoi(buf_str(&target), &i) || i < 0 || (size_t)i >= hits.len) {
            fzta_failf(err, "the picker returned a row it wasn't given");
            st = status_failed;
        } else {
            struct buf open = FZTA_BUF;
            bool opens = false;
            st = picked_hit(&hits.items[i], &opens, said, err);
            bool left = false;
            if (st == status_ok && opens) st = open_session(&hits.items[i], &open, &left, err);
            if (left) {
                buf_put(said, STR(FZTA_WAIT_LEFT));
                opens = false;
            }
            if (st == status_ok && opens) {
                st = search_editor(buf_str(&open), err);
            }
            buf_drop(&open);
        }
    }
    buf_drop(&target);
    hits_drop(&hits);
    buf_drop(&words);
    return st;
}
