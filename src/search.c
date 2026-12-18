// claude-search (the Rust's builtin_claude_search.rs): searches every past Claude session, through
// the session index on Windows and this PC's own transcripts elsewhere, and opens the one picked
// in VS Code as Markdown, at the line that matched.
#include <stdlib.h>

#include <buildinfo.h>
#include <claude_call.h>

#include "fzta.h"

#define TRANSCRIPT_SHARE "\\\\NelsonNAS\\claude-transcripts"
#define SESSION_INDEX "https://session-index.home.romaine.life"
#define SEARCH_LIMIT 300
#define SEARCH_TIMEOUT_MS 90000
#define TOOL_LINES 40
// Go's zero time, which a time the answer doesn't give stays at.
#define ZERO_TIME (-62135596800LL)

void fzta_query_escape(str s, struct buf *out) {
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            buf_put_byte(out, (char)c);
        } else if (c == ' ') {
            buf_put_byte(out, '+');
        } else {
            buf_put_byte(out, '%');
            buf_put_byte(out, hex[c >> 4]);
            buf_put_byte(out, hex[c & 0xF]);
        }
    }
}

// A time as "2006-01-02 15:04" in this PC's zone.
static void local_minute(int64_t secs, struct buf *out) {
    struct buf t = FZTA_BUF;
    fzta_rfc3339(secs, platform_utc_offset(secs), &t);
    str s = buf_str(&t);
    // The year may run past four digits' width only before year 1; the minute ends 6 from the 'T'.
    size_t tee = str_find(s, STR("T"));
    if (tee < s.len && tee + 6 <= s.len) {
        buf_put(out, str_slice(s, 0, tee));
        buf_put_byte(out, ' ');
        buf_put(out, str_slice(s, tee + 1, 5));
    }
    buf_drop(&t);
}

struct hit {
    int64_t secs;
    int32_t nanos;
    struct buf pc;
    struct buf session;
    struct buf who;
    struct buf text;
    struct buf file;
    int64_t line;
    size_t at;
};

struct hits {
    struct hit *items;
    size_t len;
    size_t cap;
};

static void hits_drop(struct hits *h) {
    for (size_t i = 0; i < h->len; i++) {
        buf_drop(&h->items[i].pc);
        buf_drop(&h->items[i].session);
        buf_drop(&h->items[i].who);
        buf_drop(&h->items[i].text);
        buf_drop(&h->items[i].file);
    }
    FZT_LIST_DROP(h);
}

static struct hit *hit_push(struct hits *h) {
    struct hit *e = FZT_PUSH(h);
    *e = (struct hit){ZERO_TIME, 0, FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, 0, h->len - 1};
    return e;
}

static void hit_time(str s, int64_t *secs, int32_t *nanos) {
    if (!fzta_parse_rfc3339(s, secs, nanos)) {
        *secs = ZERO_TIME;
        *nanos = 0;
    }
}

// --- The session index ---------------------------------------------------------------------------

STATUS static enum status search_archive(str token, str words, struct hits *out, int64_t *current,
                                         struct fzta_cause *err) {
    struct buf url = FZTA_BUF;
    struct buf bearer = FZTA_BUF;
    buf_format(&url, SESSION_INDEX "/search?limit=%d&q=", SEARCH_LIMIT);
    fzta_query_escape(words, &url);
    buf_format(&bearer, "Bearer %.*s", (int)token.len, token.ptr);
    const struct netclient_header headers[] = {{STR("Authorization"), buf_str(&bearer)}};
    struct netclient_request req = {.method = STR("GET"), .url = buf_str(&url), .headers = headers, .header_count = 1};
    struct netclient_options o = {.dial_ms = SEARCH_TIMEOUT_MS,
                                  .headers_ms = SEARCH_TIMEOUT_MS,
                                  .idle_ms = SEARCH_TIMEOUT_MS,
                                  .no_retry = true};
    struct netclient_client *c = netclient_client_new(&o);
    struct netclient_response *resp = nullptr;
    struct netclient_error nerr;
    struct buf body = FZTA_BUF;
    uint16_t status = 0;
    enum status st = fzta_doors_send(c, &req, &resp, &nerr);
    if (st != status_ok) {
        fzta_detail(err, netclient_error_text(&nerr));
        fzta_fail(err, STR("can't reach the session index"));
    } else {
        status = netclient_response_status(resp);
        if (netclient_response_read_all(resp, &body, &nerr) != status_ok) buf_clear(&body);
        netclient_response_free(resp);
    }
    netclient_client_free(c);
    buf_drop(&bearer);
    buf_drop(&url);
    if (st == status_ok && status != 200) {
        fzta_answered(err, STR("the session index"), status, str_slice(buf_str(&body), 0, body.len < 500 ? body.len : 500));
        st = status_failed;
    }
    yyjson_doc *doc = nullptr;
    if (st == status_ok) {
        yyjson_read_err why;
        doc = fzta_json_read(buf_str(&body), &why);
        if (doc == nullptr) {
            fzta_detail(err, str_from(why.msg));
            fzta_fail(err, STR("the session index's answer was unreadable"));
            st = status_failed;
        }
    }
    buf_drop(&body);
    if (st != status_ok) return st;
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *list = yyjson_is_obj(root) ? yyjson_obj_get(root, "hits") : nullptr;
    if (yyjson_is_arr(list)) {
        size_t i = 0;
        size_t max = 0;
        yyjson_val *h = nullptr;
        yyjson_arr_foreach(list, i, max, h) {
            struct hit *e = hit_push(out);
            hit_time(fzta_json_text(h, "when"), &e->secs, &e->nanos);
            buf_put(&e->pc, fzta_json_text(h, "pc"));
            buf_put(&e->session, fzta_json_text(h, "session"));
            buf_put(&e->who, fzta_json_text(h, "who"));
            buf_put(&e->text, fzta_json_text(h, "text"));
            buf_put(&e->file, fzta_json_text(h, "file"));
            yyjson_val *line = yyjson_is_obj(h) ? yyjson_obj_get(h, "line") : nullptr;
            if (yyjson_is_int(line)) e->line = yyjson_get_sint(line);
        }
    }
    int32_t nanos = 0;
    hit_time(fzta_json_text(root, "current"), current, &nanos);
    yyjson_doc_free(doc);
    return status_ok;
}

// --- This PC's transcripts -----------------------------------------------------------------------

void fzta_entry_text(yyjson_val *entry, struct buf *out) {
    str kind = fzta_json_text(entry, "type");
    if (!str_eq(kind, STR("user")) && !str_eq(kind, STR("assistant"))) return;
    yyjson_val *m = yyjson_obj_get(entry, "message");
    yyjson_val *content = yyjson_is_obj(m) ? yyjson_obj_get(m, "content") : nullptr;
    if (yyjson_is_str(content)) {
        buf_put(out, (str){yyjson_get_str(content), yyjson_get_len(content)});
        return;
    }
    if (!yyjson_is_arr(content)) return;
    bool first = true;
    size_t i = 0;
    size_t max = 0;
    yyjson_val *b = nullptr;
    yyjson_arr_foreach(content, i, max, b) {
        if (!str_eq(fzta_json_text(b, "type"), STR("text"))) continue;
        if (!first) buf_put_byte(out, '\n');
        first = false;
        buf_put(out, fzta_json_text(b, "text"));
    }
}

static bool has_all_words(str text, const struct fzt_strings *want) {
    for (size_t i = 0; i < want->len; i++) {
        if (str_find(text, buf_str(&want->items[i])) == text.len && want->items[i].len > 0) return false;
    }
    return true;
}

// A line of f at a time, its newline and a carriage return before it dropped: false at the end.
struct transcript_lines {
    struct platform_file f;
    struct buf pending;
    size_t at;
    bool done;
};

static bool next_transcript_line(struct transcript_lines *r, struct buf *line) {
    buf_clear(line);
    for (;;) {
        str rest = str_slice(buf_str(&r->pending), r->at, r->pending.len - r->at);
        size_t nl = str_find(rest, STR("\n"));
        if (nl < rest.len) {
            str l = str_slice(rest, 0, nl);
            if (l.len > 0 && l.ptr[l.len - 1] == '\r') l.len--;
            buf_put(line, l);
            r->at += nl + 1;
            return true;
        }
        if (r->done) {
            if (rest.len == 0) return false;
            str l = rest;
            if (l.len > 0 && l.ptr[l.len - 1] == '\r') l.len--;
            buf_put(line, l);
            r->at = r->pending.len;
            return true;
        }
        // Keep what is left, then read more.
        struct buf keep = FZTA_BUF;
        buf_put(&keep, rest);
        buf_drop(&r->pending);
        r->pending = keep;
        r->at = 0;
        char chunk[65536];
        size_t got = 0;
        struct error why;
        if (platform_file_read_some(r->f, chunk, sizeof chunk, &got, &why) != status_ok || got == 0) {
            r->done = true;
        } else {
            buf_put(&r->pending, (str){chunk, got});
        }
    }
}

static void search_transcript(str file, str host, const struct fzt_strings *want, struct hits *out) {
    struct transcript_lines r = {.pending = FZTA_BUF};
    struct error why;
    if (platform_file_open(file, platform_open_read, &r.f, &why) != status_ok) return;
    str session = platform_path_file_name(file);
    while (str_ends_with(session, STR(".jsonl"))) session.len -= 6;
    struct buf line = FZTA_BUF;
    int64_t n = 0;
    while (next_transcript_line(&r, &line)) {
        n++;
        struct buf lower = FZTA_BUF;
        uniseg_lowercase(&lower, buf_str(&line));
        bool maybe = has_all_words(buf_str(&lower), want);
        buf_drop(&lower);
        if (!maybe) continue;
        yyjson_doc *doc = fzta_json_read(buf_str(&line), nullptr);
        if (doc == nullptr) continue;
        yyjson_val *entry = yyjson_doc_get_root(doc);
        struct buf text = FZTA_BUF;
        struct buf matched = FZTA_BUF;
        fzta_entry_text(entry, &text);
        uniseg_lowercase(&matched, buf_str(&text));
        if (text.len > 0 && has_all_words(buf_str(&matched), want)) {
            struct hit *e = hit_push(out);
            hit_time(fzta_json_text(entry, "timestamp"), &e->secs, &e->nanos);
            buf_put(&e->pc, host);
            buf_put(&e->session, session);
            buf_put(&e->who, str_eq(fzta_json_text(entry, "type"), STR("assistant")) ? STR("Claude") : STR("Nelson"));
            buf_put(&e->text, buf_str(&text));
            buf_put(&e->file, file);
            e->line = n;
        }
        buf_drop(&matched);
        buf_drop(&text);
        yyjson_doc_free(doc);
    }
    buf_drop(&line);
    buf_drop(&r.pending);
    platform_file_close(&r.f);
}

static int newest_hit(const void *a, const void *b) {
    const struct hit *x = a;
    const struct hit *y = b;
    if (x->secs != y->secs) return x->secs > y->secs ? -1 : 1;
    if (x->nanos != y->nanos) return x->nanos > y->nanos ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

static void search_local(str words, struct hits *out, int64_t *current) {
    *current = platform_unix_ms() / 1000;
    struct buf lower = FZTA_BUF;
    uniseg_lowercase(&lower, words);
    struct fzt_strings want = {0};
    str rest = buf_str(&lower);
    while (rest.len > 0) {
        rest = fzta_trim(rest);
        size_t end = 0;
        while (end < rest.len && rest.ptr[end] != ' ' && rest.ptr[end] != '\t' && rest.ptr[end] != '\n' &&
               rest.ptr[end] != '\r' && rest.ptr[end] != '\v' && rest.ptr[end] != '\f') {
            end++;
        }
        if (end > 0) fzt_strings_push(&want, str_slice(rest, 0, end));
        rest = str_slice(rest, end, rest.len - end);
    }
    buf_drop(&lower);
    struct buf host = FZTA_BUF;
    struct buf root = FZTA_BUF;
    platform_hostname(&host);
    claude_call_projects_dir(&root);
    struct fzt_strings files = {0};
    struct platform_buf_list dirs;
    platform_buf_list_init(&dirs, alloc_heap());
    struct error why;
    if (platform_dir_list(buf_str(&root), &dirs, &why) == status_ok) {
        for (size_t i = 0; i < dirs.len; i++) {
            struct buf d = FZTA_BUF;
            platform_path_join(&d, buf_str(&root), buf_str(&dirs.items[i]));
            struct platform_buf_list names;
            platform_buf_list_init(&names, alloc_heap());
            if (platform_dir_list(buf_str(&d), &names, &why) == status_ok) {
                for (size_t k = 0; k < names.len; k++) {
                    if (!str_ends_with(buf_str(&names.items[k]), STR(".jsonl"))) continue;
                    struct buf f = FZTA_BUF;
                    platform_path_join(&f, buf_str(&d), buf_str(&names.items[k]));
                    fzt_strings_push(&files, buf_str(&f));
                    buf_drop(&f);
                }
            }
            platform_buf_list_drop(&names);
            buf_drop(&d);
        }
    }
    platform_buf_list_drop(&dirs);
    if (files.len > 1) qsort(files.items, files.len, sizeof files.items[0], fzta_compare_bufs);
    for (size_t i = 0; i < files.len; i++) search_transcript(buf_str(&files.items[i]), buf_str(&host), &want, out);
    if (out->len > 1) qsort(out->items, out->len, sizeof out->items[0], newest_hit);
    while (out->len > SEARCH_LIMIT) {
        struct hit *e = &out->items[--out->len];
        buf_drop(&e->pc);
        buf_drop(&e->session);
        buf_drop(&e->who);
        buf_drop(&e->text);
        buf_drop(&e->file);
    }
    fzt_strings_drop(&files);
    fzt_strings_drop(&want);
    buf_drop(&root);
    buf_drop(&host);
}

// --- The transcript as Markdown ------------------------------------------------------------------

static void entry_part(struct buf *out, bool *first) {
    if (!*first) buf_put(out, STR("\n\n"));
    *first = false;
}

void fzta_render_entry(yyjson_val *entry, struct buf *out) {
    str kind = fzta_json_text(entry, "type");
    if (!str_eq(kind, STR("user")) && !str_eq(kind, STR("assistant"))) return;
    yyjson_val *m = yyjson_obj_get(entry, "message");
    yyjson_val *content = yyjson_is_obj(m) ? yyjson_obj_get(m, "content") : nullptr;
    const char *who = str_eq(kind, STR("assistant")) ? "Claude" : "Nelson";
    struct buf parts = FZTA_BUF;
    bool first = true;
    if (yyjson_is_str(content)) {
        str t = fzta_trim((str){yyjson_get_str(content), yyjson_get_len(content)});
        if (t.len > 0) {
            entry_part(&parts, &first);
            buf_format(&parts, "## %s\n\n%.*s", who, (int)t.len, t.ptr);
        }
    } else if (yyjson_is_arr(content)) {
        size_t i = 0;
        size_t max = 0;
        yyjson_val *b = nullptr;
        yyjson_arr_foreach(content, i, max, b) {
            if (!yyjson_is_obj(b)) continue;
            str type = fzta_json_text(b, "type");
            if (str_eq(type, STR("text"))) {
                str t = fzta_trim(fzta_json_text(b, "text"));
                if (t.len == 0) continue;
                entry_part(&parts, &first);
                buf_format(&parts, "## %s\n\n%.*s", who, (int)t.len, t.ptr);
            } else if (str_eq(type, STR("thinking"))) {
                str t = fzta_trim(fzta_json_text(b, "thinking"));
                if (t.len == 0) continue;
                entry_part(&parts, &first);
                buf_format(&parts, "### thinking\n\n%.*s", (int)t.len, t.ptr);
            } else if (str_eq(type, STR("tool_use"))) {
                str name = fzta_trim(fzta_json_text(b, "name"));
                entry_part(&parts, &first);
                buf_format(&parts, "### tool: %.*s\n\n", (int)name.len, name.ptr);
                fzta_json_pretty(yyjson_obj_get(b, "input"), STR(" "), true, true, &parts);
            } else if (str_eq(type, STR("tool_result"))) {
                struct buf body = FZTA_BUF;
                yyjson_val *c = yyjson_obj_get(b, "content");
                if (yyjson_is_str(c)) {
                    buf_put(&body, (str){yyjson_get_str(c), yyjson_get_len(c)});
                } else if (yyjson_is_arr(c)) {
                    bool one = true;
                    size_t k = 0;
                    size_t kmax = 0;
                    yyjson_val *x = nullptr;
                    yyjson_arr_foreach(c, k, kmax, x) {
                        if (!yyjson_is_obj(x)) continue;
                        if (!one) buf_put_byte(&body, '\n');
                        one = false;
                        buf_put(&body, fzta_json_text(x, "text"));
                    }
                }
                str trimmed = buf_str(&body);
                while (trimmed.len > 0 && trimmed.ptr[trimmed.len - 1] == '\n') trimmed.len--;
                size_t lines = 1;
                size_t cut = trimmed.len;
                for (size_t k = 0; k < trimmed.len; k++) {
                    if (trimmed.ptr[k] != '\n') continue;
                    if (lines == TOOL_LINES) cut = k;
                    lines++;
                }
                entry_part(&parts, &first);
                buf_put(&parts, STR("### result\n\n"));
                buf_put(&parts, str_slice(trimmed, 0, lines > TOOL_LINES ? cut : trimmed.len));
                if (lines > TOOL_LINES) buf_format(&parts, "\n... (%zu more lines)", lines - TOOL_LINES);
                buf_drop(&body);
            }
        }
    }
    if (parts.len > 0) {
        str ts = fzta_json_text(entry, "timestamp");
        buf_format(out, "<!-- %.*s -->\n", (int)ts.len, ts.ptr);
        buf_put(out, buf_str(&parts));
    }
    buf_drop(&parts);
}

// Writes the hit's session as Markdown to the temp folder: the file and the line to open at.
STATUS static enum status write_session(const struct hit *h, struct buf *target, struct fzta_cause *err) {
    str rel = buf_str(&h->file);
    struct buf path = FZTA_BUF;
    if (platform_path_is_absolute(rel)) {
        buf_put(&path, rel);
    } else {
        buf_put(&path, STR(TRANSCRIPT_SHARE));
        str rest = rel;
        for (;;) {
            size_t slash = str_find(rest, STR("/"));
            struct buf next = FZTA_BUF;
            platform_path_join(&next, buf_str(&path), str_slice(rest, 0, slash));
            buf_drop(&path);
            path = next;
            if (slash == rest.len) break;
            rest = str_slice(rest, slash + 1, rest.len - slash - 1);
        }
    }
    struct transcript_lines r = {.pending = FZTA_BUF};
    struct error why;
    enum status st = platform_file_open(buf_str(&path), platform_open_read, &r.f, &why);
    buf_drop(&path);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        return st;
    }
    struct buf temp = FZTA_BUF;
    struct buf dir = FZTA_BUF;
    struct buf out_path = FZTA_BUF;
    struct buf name = FZTA_BUF;
    platform_temp_dir(&temp);
    platform_path_join(&dir, buf_str(&temp), STR("claude-search"));
    buf_format(&name, "%.*s-%.*s.md", (int)h->pc.len, h->pc.ptr, (int)h->session.len, h->session.ptr);
    platform_path_join(&out_path, buf_str(&dir), buf_str(&name));
    struct buf md = FZTA_BUF;
    buf_format(&md, "# Claude session %.*s on %.*s\n\n<!-- %.*s -->\n\n", (int)h->session.len, h->session.ptr,
               (int)h->pc.len, h->pc.ptr, (int)rel.len, rel.ptr);
    size_t written = 5;
    size_t jump = 1;
    int64_t n = 0;
    struct buf line = FZTA_BUF;
    while (next_transcript_line(&r, &line)) {
        n++;
        if (n == h->line) jump = written;
        yyjson_doc *doc = fzta_json_read_flags(buf_str(&line), YYJSON_READ_NUMBER_AS_RAW, nullptr);
        if (doc == nullptr) continue;
        struct buf text = FZTA_BUF;
        fzta_render_entry(yyjson_doc_get_root(doc), &text);
        yyjson_doc_free(doc);
        if (text.len > 0) {
            buf_put(&md, buf_str(&text));
            buf_put(&md, STR("\n\n"));
            for (size_t k = 0; k < text.len; k++) written += text.ptr[k] == '\n';
            written += 2;
        }
        buf_drop(&text);
    }
    buf_drop(&line);
    buf_drop(&r.pending);
    platform_file_close(&r.f);
    st = platform_dir_create_all(buf_str(&dir), &why);
    if (st == status_ok) st = platform_file_write(buf_str(&out_path), buf_str(&md), &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else {
        buf_format(target, "%.*s:%zu", (int)out_path.len, out_path.ptr, jump);
    }
    buf_drop(&md);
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
    int64_t current = ZERO_TIME;
    enum status st = status_ok;
    if (fzt_is_windows()) {
        struct authclient_credentials creds;
        struct authclient_error ae;
        st = authclient_home_token(nullptr, STR("session-index"), &creds, &ae);
        if (st != status_ok) {
            fzta_sign_in_failed(err, STR("the session index"), &ae);
        } else {
            st = search_archive(buf_str(&creds.token), buf_str(&words), &hits, &current, err);
        }
        authclient_credentials_drop(&creds);
    } else {
        search_local(buf_str(&words), &hits, &current);
    }
    struct buf now = FZTA_BUF;
    if (st == status_ok) local_minute(current, &now);
    if (st == status_ok && hits.len == 0) {
        struct buf quoted = FZTA_BUF;
        fzta_go_quote(buf_str(&words), &quoted);
        fzta_failf(err, "nothing in the archive matches %.*s (index current at %.*s)", (int)quoted.len, quoted.ptr,
                   (int)now.len, now.ptr);
        buf_drop(&quoted);
        st = status_failed;
    }
    struct buf target = FZTA_BUF;
    bool picked = false;
    if (st == status_ok) {
        struct fzt_items items = {0};
        struct fzt_item *head = fzt_items_push(&items);
        head->depth = -1;
        const char *const cols[] = {"When", "PC", "Who", "Match"};
        for (size_t i = 0; i < 4; i++) fzt_strings_push(&head->fields, str_from(cols[i]));
        for (size_t i = 0; i < hits.len; i++) {
            const struct hit *h = &hits.items[i];
            struct fzt_item *it = fzt_items_push(&items);
            it->parent_idx = -1;
            it->property_of = -1;
            struct buf when = FZTA_BUF;
            struct buf text = FZTA_BUF;
            struct buf at = FZTA_BUF;
            local_minute(h->secs, &when);
            fzta_one_line(buf_str(&h->text), 160, &text);
            buf_format(&at, "%zu", i);
            fzt_strings_push(&it->fields, buf_str(&when));
            fzt_strings_push(&it->fields, buf_str(&h->pc));
            fzt_strings_push(&it->fields, buf_str(&h->who));
            fzt_strings_push(&it->fields, buf_str(&text));
            fzt_item_set_action(it, STR("command"), buf_str(&at));
            buf_drop(&at);
            buf_drop(&text);
            buf_drop(&when);
        }
        struct buf title = FZTA_BUF;
        buf_format(&title, "%zu matches for %.*s, best first (index current at %.*s)", hits.len, (int)words.len,
                   words.ptr, (int)now.len, now.ptr);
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
    buf_drop(&now);
    hits_drop(&hits);
    buf_drop(&words);
    return st;
}
