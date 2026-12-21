// claude-search (the Rust's builtin_claude_search.rs): searches every past Claude session in ix's own records of them,
// claude-call's transcript entries by their word index (claude_call_transcripts.h), as ix/search does, best first,
// and opens the one picked in VS Code as Markdown, at the entry that matched. On every platform alike: the entries
// are in claude-call's database, which ix's backend keeps, asked from any PC.
#include <base/ascii.h>
#include <buildinfo.h>
#include <claude_call_transcripts.h>

#include "fzta.h"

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
    struct buf temp = FZTA_BUF;
    struct buf dir = FZTA_BUF;
    struct buf out_path = FZTA_BUF;
    struct buf name = FZTA_BUF;
    platform_temp_dir(&temp);
    platform_path_join(&dir, buf_str(&temp), STR("claude-search"));
    // A subagent's transcript is named below its session's folder: one file name of it.
    for (size_t k = 0; k < h->transcript.len; k++) {
        char c = h->transcript.ptr[k];
        buf_put_byte(&name, c == '/' || c == '\\' ? '-' : c);
    }
    buf_put(&name, STR(".md"));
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
    buf_drop(&temp);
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

STATUS enum status fzta_claude_search(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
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
    struct hits hits = {0};
    uint64_t matched = 0;
    bool more = false;
    struct error why;
    const struct claude_call_find find = {.words = buf_str(&words), .most = SEARCH_LIMIT};
    enum status st = claude_call_transcripts_find(&find, search_found, &hits, &more, &matched, &why);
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
        const char *const cols[] = {"When", "Who", "Match"};
        for (size_t i = 0; i < 3; i++) fzt_strings_push(&head->fields, str_from(cols[i]));
        for (size_t i = 0; i < hits.len; i++) {
            const struct hit *h = &hits.items[i];
            struct fzt_item *it = fzt_items_push(&items);
            it->parent_idx = -1;
            it->property_of = -1;
            struct buf when = FZTA_BUF;
            struct buf text = FZTA_BUF;
            struct buf at = FZTA_BUF;
            search_minute(buf_str(&h->time), &when);
            fzta_one_line(buf_str(&h->text), 160, &text);
            buf_format(&at, "%zu", i);
            fzt_strings_push(&it->fields, buf_str(&when));
            fzt_strings_push(&it->fields, search_speaker(buf_str(&h->who)));
            fzt_strings_push(&it->fields, buf_str(&text));
            fzt_item_set_action(it, STR("command"), buf_str(&at));
            buf_drop(&at);
            buf_drop(&text);
            buf_drop(&when);
        }
        struct buf title = FZTA_BUF;
        if (matched > hits.len) {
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
            st = write_session(&hits.items[i], &open, err);
            if (st == status_ok) {
                struct buf code = FZTA_BUF;
                fzta_code_program(&code);
                const str rest[] = {STR("-g"), buf_str(&open)};
                st = fzta_open_outside(buf_str(&code), rest, 2, STR(""), err);
                if (st != status_ok) fzta_failf(err, "VS Code didn't open %.*s", (int)open.len, open.ptr);
                buf_drop(&code);
            }
            buf_drop(&open);
        }
    }
    buf_drop(&target);
    hits_drop(&hits);
    buf_drop(&words);
    return st;
}
