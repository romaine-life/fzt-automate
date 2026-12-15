// The agent launchers (the Rust's claude_app.rs, builtin_agents.rs, builtin_workonapp.rs and
// builtin_claude_resume.rs): launch-claude, launch-opencode, work-on-app and resume-claude.
// launch-codex and resume-codex are not ported (ORD-412: Codex stopped being used on 2026-11-16);
// work-on-app still starts Codex when asked to.
//
// Every one starts its agent in this tab: the world restarts the pane as it when this process is
// the pane's own program (a pick from the at menu), and, typed in a shell, it opens as a tab after
// this one. Outside a pane of the world it fails. Neither Claude app is a typed shell line (kb
// c-world-menu-starts-at-claude): claude-harness is a world role, started directly; plain
// Claude Code is this role's claude-code built-in in the pane, which runs Claude Code's own
// interface on the pane's terminal through ix/claude-call, the world's one door to it (ORD-483).
#include <stdlib.h>

#include <claude_call.h>

#include "fzta.h"

void fzta_write_out(const struct fzta_writer *out, str text) {
    if (out != nullptr && out->write != nullptr) out->write(out->self, text);
}

bool fzta_ascii_fold_eq(str a, str b) {
    if (a.len != b.len) return false;
    for (size_t i = 0; i < a.len; i++) {
        char x = a.ptr[i];
        char y = b.ptr[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

// Whether a path's extension (Path::extension) is exe, any case.
static bool is_exe(str p) {
    str name = platform_path_file_name(p);
    size_t dot = name.len;
    for (size_t i = name.len; i > 1; i--) {
        if (name.ptr[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    return dot < name.len && fzta_ascii_fold_eq(str_slice(name, dot + 1, name.len - dot - 1), STR("exe"));
}

str fzta_json_text(yyjson_val *obj, const char *key) {
    yyjson_val *v = yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : nullptr;
    return yyjson_is_str(v) ? (str){yyjson_get_str(v), yyjson_get_len(v)} : STR("");
}

// --- Text ----------------------------------------------------------------------------------------

// The UTF-8 sequence at s[i]: its length, and whether it is White_Space (char::is_whitespace).
static size_t utf8_at(str s, size_t i, bool *space) {
    unsigned char c = (unsigned char)s.ptr[i];
    size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + n > s.len) n = s.len - i;
    uint32_t cp = c;
    if (n == 2) cp = ((c & 0x1Fu) << 6) | ((unsigned char)s.ptr[i + 1] & 0x3Fu);
    if (n == 3) cp = ((c & 0x0Fu) << 12) | (((unsigned char)s.ptr[i + 1] & 0x3Fu) << 6) | ((unsigned char)s.ptr[i + 2] & 0x3Fu);
    if (n == 4) {
        cp = ((c & 0x07u) << 18) | (((unsigned char)s.ptr[i + 1] & 0x3Fu) << 12) |
             (((unsigned char)s.ptr[i + 2] & 0x3Fu) << 6) | ((unsigned char)s.ptr[i + 3] & 0x3Fu);
    }
    *space = (cp >= 0x09 && cp <= 0x0D) || cp == 0x20 || cp == 0x85 || cp == 0xA0 || cp == 0x1680 ||
             (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
             cp == 0x3000;
    return n;
}

void fzta_one_line(str text, size_t width, struct buf *out) {
    size_t chars = 0;
    bool pending = false; // a space between words, written before the next one
    bool wrote = false;
    for (size_t i = 0; i < text.len && chars < width;) {
        bool space = false;
        size_t n = utf8_at(text, i, &space);
        if (space) {
            pending = wrote;
        } else {
            if (pending) {
                buf_put_byte(out, ' ');
                pending = false;
                if (++chars == width) break;
            }
            buf_put(out, str_slice(text, i, n));
            chars++;
            wrote = true;
        }
        i += n;
    }
}

str fzta_trim(str s) {
    size_t start = 0;
    while (start < s.len) {
        bool space = false;
        size_t n = utf8_at(s, start, &space);
        if (!space) break;
        start += n;
    }
    size_t end = s.len;
    while (end > start) {
        size_t at = end - 1;
        while (at > start && ((unsigned char)s.ptr[at] & 0xC0u) == 0x80u) at--;
        bool space = false;
        (void)utf8_at(s, at, &space);
        if (!space) break;
        end = at;
    }
    return str_slice(s, start, end - start);
}

void fzta_ago(int64_t then, int64_t now, struct buf *out) {
    int64_t secs = now > then ? now - then : 0;
    if (secs < 3600) {
        buf_format(out, "%lld min ago", (long long)(secs / 60));
    } else if (secs < (int64_t)24 * 3600) {
        buf_format(out, "%lld h ago", (long long)(secs / 3600));
    } else if (secs < (int64_t)14 * 24 * 3600) {
        buf_format(out, "%lld days ago", (long long)(secs / 3600 / 24));
    } else {
        struct buf when = FZTA_BUF;
        fzta_rfc3339(then, platform_utc_offset(then), &when);
        buf_put(out, str_slice(buf_str(&when), 0, when.len < 10 ? when.len : 10));
        buf_drop(&when);
    }
}

static str slash_base(str p, str whole) {
    while (p.len > 0 && p.ptr[p.len - 1] == '/') p.len--;
    if (p.len == 0) return whole.len > 0 && whole.ptr[0] == '/' ? STR("/") : STR(".");
    size_t at = 0;
    for (size_t i = p.len; i > 0; i--) {
        if (p.ptr[i - 1] == '/') {
            at = i;
            break;
        }
    }
    return str_slice(p, at, p.len - at);
}

void fzta_folder_label(str folder, struct buf *out) {
    struct buf f = FZTA_BUF;
    buf_put(&f, folder);
    for (size_t i = 0; i < f.len; i++) {
        if (f.ptr[i] == '\\') f.ptr[i] = '/';
    }
    str whole = buf_str(&f);
    size_t wt = str_find(whole, STR("/.claude/worktrees/"));
    if (wt < whole.len) {
        buf_put(out, slash_base(str_slice(whole, 0, wt), whole));
        buf_put(out, STR(" (worktree)"));
    } else {
        buf_put(out, slash_base(whole, whole));
    }
    buf_drop(&f);
}

void fzta_typed_prompt(yyjson_val *message, struct buf *out) {
    yyjson_val *content = yyjson_is_obj(message) ? yyjson_obj_get(message, "content") : nullptr;
    struct buf text = FZTA_BUF;
    bool ok = true;
    if (yyjson_is_str(content)) {
        buf_put(&text, (str){yyjson_get_str(content), yyjson_get_len(content)});
    } else if (yyjson_is_arr(content)) {
        size_t i = 0;
        size_t max = 0;
        yyjson_val *b = nullptr;
        yyjson_arr_foreach(content, i, max, b) {
            if (!yyjson_is_obj(b)) {
                ok = false;
                break;
            }
            // Each key found ignoring case, the first in the block's order.
            str type = STR("");
            str t = STR("");
            bool has_type = false;
            bool has_text = false;
            size_t k = 0;
            size_t kmax = 0;
            yyjson_val *key = nullptr;
            yyjson_val *val = nullptr;
            yyjson_obj_foreach(b, k, kmax, key, val) {
                str name = {yyjson_get_str(key), yyjson_get_len(key)};
                str v = yyjson_is_str(val) ? (str){yyjson_get_str(val), yyjson_get_len(val)} : STR("");
                if (!has_type && fzta_ascii_fold_eq(name, STR("type"))) {
                    type = v;
                    has_type = true;
                } else if (!has_text && fzta_ascii_fold_eq(name, STR("text"))) {
                    t = v;
                    has_text = true;
                }
            }
            if (!str_eq(type, STR("text"))) {
                ok = false;
                break;
            }
            buf_put(&text, t);
        }
    } else {
        ok = false;
    }
    str p = fzta_trim(buf_str(&text));
    if (ok && !(p.len > 0 && p.ptr[0] == '<')) buf_put(out, p);
    buf_drop(&text);
}

str fzta_go_base(str p) {
    bool windows = fzt_is_windows();
    if (p.len == 0) return STR(".");
    while (p.len > 0 && (p.ptr[p.len - 1] == '/' || (windows && p.ptr[p.len - 1] == '\\'))) p.len--;
    if (p.len == 0) return windows ? STR("\\") : STR("/");
    for (size_t i = p.len; i > 0; i--) {
        if (p.ptr[i - 1] == '/' || (windows && p.ptr[i - 1] == '\\')) return str_slice(p, i, p.len - i);
    }
    return p;
}

str fzta_image_name(str image) {
    for (size_t i = image.len; i > 0; i--) {
        if (image.ptr[i - 1] == '\\' || image.ptr[i - 1] == '/') return str_slice(image, i, image.len - i);
    }
    return image;
}

// --- Claude sessions (builtin_claude_resume.rs) --------------------------------------------------

// The first prompt is near the top, and the titles are rewritten all through a transcript, so its
// tail has the newest.
#define SESSION_HEAD ((uint64_t)2 << 20)
#define SESSION_TAIL ((uint64_t)256 << 10)
// The name claude-harness gives a new session until it has a real one.
#define CLAUDE_HARNESS_UNNAMED "claude-harness"

void fzta_claude_sessions_drop(struct fzta_claude_sessions *s) {
    for (size_t i = 0; i < s->len; i++) {
        buf_drop(&s->items[i].id);
        buf_drop(&s->items[i].name);
        buf_drop(&s->items[i].folder);
        buf_drop(&s->items[i].prompt);
    }
    FZT_LIST_DROP(s);
}

struct scan {
    struct buf custom;
    struct buf ai;
};

// One part of a transcript read: false when the rest needs no reading.
static void scan(str data, bool first, uint64_t size, struct fzta_claude_session *s, struct scan *found) {
    while (data.len > 0) {
        size_t nl = str_find(data, STR("\n"));
        str line = str_slice(data, 0, nl);
        data = nl < data.len ? str_slice(data, nl + 1, data.len - nl - 1) : STR("");
        if (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
        if (line.len == 0 || line.ptr[0] != '{' || str_find(line, STR("\"type\":\"")) == line.len) continue;
        if (str_find(line, STR("-title\"")) == line.len &&
            !(first && str_find(line, STR("\"type\":\"user\"")) < line.len)) {
            continue;
        }
        yyjson_doc *doc = fzta_json_read(line, nullptr);
        if (doc == nullptr) continue;
        yyjson_val *e = yyjson_doc_get_root(doc);
        str type = fzta_json_text(e, "type");
        bool done = false;
        if (str_eq(type, STR("custom-title"))) {
            buf_clear(&found->custom);
            buf_put(&found->custom, fzta_json_text(e, "customTitle"));
        } else if (str_eq(type, STR("ai-title"))) {
            buf_clear(&found->ai);
            buf_put(&found->ai, fzta_json_text(e, "aiTitle"));
        } else if (str_eq(type, STR("user"))) {
            if (first && s->folder.len == 0) buf_put(&s->folder, fzta_json_text(e, "cwd"));
            bool meta = yyjson_is_true(yyjson_obj_get(e, "isMeta"));
            if (first && s->prompt.len == 0 && !meta) {
                fzta_typed_prompt(yyjson_obj_get(e, "message"), &s->prompt);
                done = s->prompt.len > 0 && size > SESSION_TAIL; // the tail has the titles
            }
        }
        yyjson_doc_free(doc);
        if (done) return;
    }
}

// Up to cap bytes of f from where it is, appended to out.
static void read_up_to(struct platform_file f, uint64_t cap, struct buf *out) {
    char chunk[65536];
    while (cap > 0) {
        size_t want = cap < sizeof chunk ? (size_t)cap : sizeof chunk;
        size_t got = 0;
        struct error why;
        if (platform_file_read_some(f, chunk, want, &got, &why) != status_ok || got == 0) return;
        buf_put(out, (str){chunk, got});
        cap -= got;
    }
}

// Reads one transcript; false for one with no prompt typed, no name, or no folder left.
static bool read_session(str file, str titles, struct fzta_claude_session *s) {
    struct platform_file fh;
    struct error why;
    if (platform_file_open(file, platform_open_read, &fh, &why) != status_ok) return false;
    uint64_t size = 0;
    if (platform_file_size(file, &size, &why) != status_ok) {
        platform_file_close(&fh);
        return false;
    }
    *s = (struct fzta_claude_session){FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, INT64_MIN};
    if (platform_file_modified(file, &s->active, &why) != status_ok) s->active = INT64_MIN;
    str name = platform_path_file_name(file);
    if (str_ends_with(name, STR(".jsonl"))) name.len -= 6;
    buf_put(&s->id, name);
    struct scan found = {FZTA_BUF, FZTA_BUF};
    struct buf part = FZTA_BUF;
    read_up_to(fh, SESSION_HEAD, &part);
    scan(buf_str(&part), true, size, s, &found);
    bool keep = s->prompt.len > 0;
    if (keep && size > SESSION_TAIL && platform_file_seek(fh, (int64_t)(size - SESSION_TAIL), &why) == status_ok) {
        buf_clear(&part);
        read_up_to(fh, UINT64_MAX, &part);
        scan(buf_str(&part), false, size, s, &found);
    }
    platform_file_close(&fh);
    buf_drop(&part);
    if (keep) {
        bool placeholder = str_eq(buf_str(&found.custom), STR(CLAUDE_HARNESS_UNNAMED));
        if (!placeholder) buf_put(&s->name, buf_str(&found.custom));
        if (s->name.len == 0) {
            struct buf path = FZTA_BUF;
            struct buf title = FZTA_BUF;
            platform_path_join(&path, titles, buf_str(&s->id));
            if (platform_file_read(buf_str(&path), &title, &why) == status_ok) buf_put(&s->name, fzta_trim(buf_str(&title)));
            buf_drop(&title);
            buf_drop(&path);
        }
        if (s->name.len == 0) buf_put(&s->name, buf_str(&found.ai));
        if (s->name.len == 0) {
            if (placeholder) {
                fzta_one_line(buf_str(&s->prompt), 40, &s->name);
            } else {
                keep = false;
            }
        }
        // Claude resumes a session in its folder, so one whose folder is gone can't be resumed and
        // isn't listed.
        if (keep && !platform_is_dir(buf_str(&s->folder))) keep = false;
    }
    buf_drop(&found.custom);
    buf_drop(&found.ai);
    if (!keep) {
        buf_drop(&s->id);
        buf_drop(&s->name);
        buf_drop(&s->folder);
        buf_drop(&s->prompt);
    }
    return keep;
}

int fzta_compare_bufs(const void *a, const void *b) {
    return str_compare(buf_str((const struct buf *)a), buf_str((const struct buf *)b));
}

// Newest first, a session never changed last; ties keep their order (the Rust's stable sort).
struct ranked {
    const struct fzta_claude_session *s;
    size_t at;
};

static int newest_first(const void *a, const void *b) {
    const struct ranked *x = a;
    const struct ranked *y = b;
    if (x->s->active != y->s->active) return x->s->active > y->s->active ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

void fzta_claude_sessions(str projects, str titles, struct fzta_claude_sessions *out) {
    struct platform_buf_list dirs;
    platform_buf_list_init(&dirs, alloc_heap());
    struct error why;
    struct fzt_strings files = {0};
    if (platform_dir_list(projects, &dirs, &why) == status_ok) {
        for (size_t i = 0; i < dirs.len; i++) {
            struct buf dir = FZTA_BUF;
            platform_path_join(&dir, projects, buf_str(&dirs.items[i]));
            struct platform_buf_list names;
            platform_buf_list_init(&names, alloc_heap());
            if (platform_is_dir(buf_str(&dir)) && platform_dir_list(buf_str(&dir), &names, &why) == status_ok) {
                for (size_t k = 0; k < names.len; k++) {
                    if (!str_ends_with(buf_str(&names.items[k]), STR(".jsonl"))) continue;
                    struct buf f = FZTA_BUF;
                    platform_path_join(&f, buf_str(&dir), buf_str(&names.items[k]));
                    fzt_strings_push(&files, buf_str(&f));
                    buf_drop(&f);
                }
            }
            platform_buf_list_drop(&names);
            buf_drop(&dir);
        }
    }
    platform_buf_list_drop(&dirs);
    if (files.len > 1) qsort(files.items, files.len, sizeof files.items[0], fzta_compare_bufs);
    struct fzta_claude_sessions read = {0};
    for (size_t i = 0; i < files.len; i++) {
        struct fzta_claude_session s;
        if (read_session(buf_str(&files.items[i]), titles, &s)) *FZT_PUSH(&read) = s;
    }
    fzt_strings_drop(&files);
    if (read.len == 0) {
        FZT_LIST_DROP(&read);
        return;
    }
    struct ranked *order = ALLOC(alloc_heap(), struct ranked, read.len);
    for (size_t i = 0; i < read.len; i++) order[i] = (struct ranked){&read.items[i], i};
    qsort(order, read.len, sizeof order[0], newest_first);
    for (size_t i = 0; i < read.len; i++) *FZT_PUSH(out) = *order[i].s;
    ALLOC_DROP(alloc_heap(), order, read.len);
    FZT_LIST_DROP(&read);
}

bool fzta_claude_session_folder(str projects, str id, struct buf *out) {
    // An id is a transcript's file name, never a path.
    if (id.len == 0 || str_find(id, STR("/")) < id.len || str_find(id, STR("\\")) < id.len) return false;
    struct buf file_name = FZTA_BUF;
    buf_format(&file_name, "%.*s.jsonl", (int)id.len, id.ptr);
    struct platform_buf_list dirs;
    platform_buf_list_init(&dirs, alloc_heap());
    struct error why;
    bool found = false;
    if (platform_dir_list(projects, &dirs, &why) == status_ok) {
        for (size_t i = 0; i < dirs.len && !found; i++) {
            struct buf dir = FZTA_BUF;
            struct buf file = FZTA_BUF;
            platform_path_join(&dir, projects, buf_str(&dirs.items[i]));
            platform_path_join(&file, buf_str(&dir), buf_str(&file_name));
            struct platform_file fh;
            if (platform_file_open(buf_str(&file), platform_open_read, &fh, &why) == status_ok) {
                struct fzta_claude_session s = {FZTA_BUF, FZTA_BUF, FZTA_BUF, FZTA_BUF, INT64_MIN};
                struct scan seen = {FZTA_BUF, FZTA_BUF};
                struct buf head = FZTA_BUF;
                read_up_to(fh, SESSION_HEAD, &head);
                platform_file_close(&fh);
                // Read up to the first prompt typed: the folder is on the first user line.
                scan(buf_str(&head), true, UINT64_MAX, &s, &seen);
                if (s.folder.len > 0) {
                    buf_put(out, buf_str(&s.folder));
                    found = true;
                }
                buf_drop(&head);
                buf_drop(&seen.custom);
                buf_drop(&seen.ai);
                buf_drop(&s.id);
                buf_drop(&s.name);
                buf_drop(&s.folder);
                buf_drop(&s.prompt);
            }
            buf_drop(&file);
            buf_drop(&dir);
        }
    }
    platform_buf_list_drop(&dirs);
    buf_drop(&file_name);
    return found;
}

// --- The Claude app (claude_app.rs) --------------------------------------------------------------

// The world's @claude-app (a global session option), empty when unset.
STATUS static enum status claude_app_setting(struct buf *out, struct fzta_cause *err) {
    struct lang_world *w = nullptr;
    struct lang_world_error werr;
    struct lang_options *opts = nullptr;
    enum status st = fzta_world(&w, &werr);
    if (st == status_ok) {
        struct lang_option_show req = {.name = STR("@claude-app"), .has_name = true, .global = true, .quiet = true};
        st = lang_world_option_show(w, &req, &opts, &werr);
    }
    if (st != status_ok) {
        fzta_world_failed(err, &werr);
        fzta_fail(err, STR("can't ask the world which Claude app to start"));
        return st;
    }
    for (size_t i = 0; i < opts->options.len; i++) {
        const struct lang_option_value *o = &opts->options.items[i];
        if (!str_eq(o->name, STR("@claude-app"))) continue;
        const str *t = o->value != nullptr ? lang_value_get_text(o->value) : nullptr;
        if (t != nullptr) buf_put(out, *t);
        break;
    }
    lang_free(alloc_heap(), &lang_options_desc, opts);
    return status_ok;
}

// The world's @claude-app, which must say which app, and one a pane of the world can run.
STATUS static enum status read_claude_app(struct buf *out, struct fzta_cause *err) {
    if (claude_app_setting(out, err) != status_ok) return status_failed;
    if (str_eq(buf_str(out), STR(FZTA_APP_CLAUDE_CODE))) {
        // A pane of the world is native: Claude Code's own interface has no terminal there, and
        // claude-harness draws it (kb claude-windows-at-claude-why, ORD-1050).
        fzta_failf(err, FZTA_CLAUDE_CODE_NEEDS_A_TERMINAL);
        return status_failed;
    }
    if (out->len > 0) return status_ok;
    fzta_failf(err, "the world's @claude-app doesn't say which Claude app to start: it is " FZTA_APP_CLAUDE_HARNESS
                    " or " FZTA_APP_CLAUDE_CODE);
    return status_failed;
}

// The words that run role as the world's app: the world's own file, the role first (role_argv).
static void role_argv(str role, struct fzt_strings *out) {
    struct buf file = FZTA_BUF;
    platform_world_file(&file);
    fzt_strings_push(out, buf_str(&file));
    fzt_strings_push(out, role);
    buf_drop(&file);
}

STATUS enum status fzta_claude_argv(str app, str session_id, bool chrome, struct fzt_strings *out, bool *role,
                                    struct fzta_cause *err) {
    *role = false;
    if (str_eq(app, STR(FZTA_APP_CLAUDE_CODE))) {
        // This role's claude-code built-in, which starts Claude Code through ix/claude-call.
        role_argv(STR(FZTA_ROLE), out);
        *role = true;
        fzt_strings_push(out, STR(FZTA_CLAUDE_CODE_BUILTIN));
        fzta_claude_code_words(session_id, chrome, out);
        return status_ok;
    }
    if (str_eq(app, STR(FZTA_APP_CLAUDE_HARNESS))) {
        // claude-harness is a role of the world: the world's file runs it.
        role_argv(STR(FZTA_APP_CLAUDE_HARNESS), out);
        *role = true;
        if (session_id.len > 0) {
            fzt_strings_push(out, STR("-resume"));
            fzt_strings_push(out, session_id);
        }
        if (chrome) fzt_strings_push(out, STR("-claude-arg=--chrome"));
        return status_ok;
    }
    struct buf quoted = FZTA_BUF;
    fzta_go_quote(app, &quoted);
    fzta_failf(err, "the world's @claude-app is %.*s: it can be " FZTA_APP_CLAUDE_HARNESS " or " FZTA_APP_CLAUDE_CODE,
               (int)quoted.len, quoted.ptr);
    buf_drop(&quoted);
    return status_failed;
}

void fzta_claude_code_words(str session_id, bool chrome, struct fzt_strings *out) {
    if (session_id.len > 0) {
        fzt_strings_push(out, STR("--resume"));
        fzt_strings_push(out, session_id);
    }
    if (chrome) fzt_strings_push(out, STR("--chrome"));
}

STATUS enum status fzta_claude_code_args(const struct fzt_strings *args, str *session_id, bool *chrome,
                                         struct fzta_cause *err) {
    *session_id = STR("");
    *chrome = false;
    for (size_t i = 0; i < args->len; i++) {
        str a = buf_str(&args->items[i]);
        if (str_eq(a, STR("--resume")) && i + 1 < args->len && session_id->len == 0) {
            *session_id = buf_str(&args->items[++i]);
        } else if (str_eq(a, STR("--chrome")) && !*chrome) {
            *chrome = true;
        } else {
            return fzta_usage_error(err, FZTA_CLAUDE_CODE_BUILTIN);
        }
    }
    return status_ok;
}

STATUS enum status fzta_claude_code(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    str session_id;
    bool chrome;
    if (fzta_claude_code_args(args, &session_id, &chrome, err) != status_ok) return status_failed;
    // In the world's process this runs in a native pane, or in no pane: never on a terminal.
    if (lang_world_current() != nullptr) {
        fzta_failf(err, FZTA_CLAUDE_CODE_NEEDS_A_TERMINAL);
        return status_failed;
    }
    // In this pane's folder: the world started this role there.
    const struct claude_call_code code = {.caller = STR(FZTA_ROLE), .resume = session_id, .chrome = chrome};
    struct platform_exit_status exit = {0};
    struct error why;
    if (claude_call_code(&code, &exit, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "Claude Code couldn't start");
        return status_failed;
    }
    if (exit.kind == platform_exit_code && exit.code == 0) return status_ok;
    struct buf text = FZTA_BUF;
    fzta_exit_text(&exit, &text);
    fzta_failf(err, "Claude Code %.*s", (int)text.len, text.ptr);
    buf_drop(&text);
    return status_failed;
}

// Starts argv in dir in this tab, named name (respawn_here): the pane restarts as it when this
// process is the pane's own program; typed in a shell, it opens as a tab after this one.
STATUS static enum status respawn_here(str dir, str name, const struct fzt_strings *argv, bool role,
                                       enum lang_keep keep, struct fzta_cause *err) {
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    struct fzta_step s = {.kind = fzta_step_program, .dir = FZTA_BUF, .app = FZTA_BUF, .role = role};
    for (size_t i = 0; i < argv->len; i++) fzt_strings_push(&s.args, buf_str(&argv->items[i]));
    enum status st;
    if (!caller.own) {
        st = fzta_open_after_here(dir, &s, keep, err);
    } else {
        struct fzta_respawn_request req = {0};
        st = fzta_respawn_pick_request(caller.pane, dir, &s, &req, err);
        if (st == status_ok) {
            req.program.keep = keep;
            st = fzta_respawn_here(&req, name, err);
        }
        fzta_respawn_request_drop(&req);
    }
    fzta_step_drop(&s);
    return st;
}

STATUS enum status fzta_start_claude(str dir, str session_id, bool chrome, struct fzta_cause *err) {
    struct buf app = FZTA_BUF;
    struct fzt_strings argv = {0};
    bool role = false;
    enum status st = read_claude_app(&app, err);
    if (st == status_ok) st = fzta_claude_argv(buf_str(&app), session_id, chrome, &argv, &role, err);
    if (st == status_ok) st = respawn_here(dir, buf_str(&app), &argv, role, lang_keep_none, err);
    fzt_strings_drop(&argv);
    buf_drop(&app);
    return st;
}

STATUS enum status fzta_launch_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)said;
    if (args->len > 1) return fzta_usage_error(err, "launch-claude");
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    enum status st = status_ok;
    if (args->len == 0) {
        struct buf app = FZTA_BUF;
        st = read_claude_app(&app, err);
        bool done = false;
        if (st == status_ok && str_eq(buf_str(&app), STR(FZTA_APP_CLAUDE_HARNESS))) {
            // claude-harness picks the repo itself.
            struct fzt_strings argv = {0};
            bool role = false;
            st = fzta_claude_argv(buf_str(&app), STR(""), false, &argv, &role, err);
            if (st == status_ok) {
                fzt_strings_push(&argv, STR("-pick-repo"));
                st = respawn_here(STR(FZTA_REPOS_ROOT), buf_str(&app), &argv, role, lang_keep_none, err);
            }
            fzt_strings_drop(&argv);
            done = true;
        }
        buf_drop(&app);
        if (st != status_ok || done) return st;
    }
    struct buf dir = FZTA_BUF;
    st = fzta_launch_folder(out, STR("Claude"), STR(FZTA_REPOS_ROOT), args, &dir, err);
    if (st == status_ok && dir.len > 0) st = fzta_start_claude(buf_str(&dir), STR(""), false, err);
    buf_drop(&dir);
    return st;
}

// --- OpenCode and Codex (builtin_agents.rs) ------------------------------------------------------

// npm's Windows command is a .cmd shim: the package's executable is started directly instead.
STATUS static enum status open_code_program(struct buf *out, struct fzta_cause *err) {
    struct buf program = FZTA_BUF;
    enum status st = status_ok;
    if (!fzta_which(STR("opencode"), &program)) {
        fzta_failf(err, "OpenCode isn't installed here (not on PATH); run sync-home");
        st = status_failed;
    } else if (fzt_is_windows() && !is_exe(buf_str(&program))) {
        struct buf p = FZTA_BUF;
        platform_path_join(&p, platform_path_parent(buf_str(&program)), STR("node_modules"));
        const char *const parts[] = {"@opencode", "cli", "bin", "opencode.exe"};
        for (size_t i = 0; i < 4; i++) {
            struct buf next = FZTA_BUF;
            platform_path_join(&next, buf_str(&p), str_from(parts[i]));
            buf_drop(&p);
            p = next;
        }
        if (!platform_file_exists(buf_str(&p)) || platform_is_dir(buf_str(&p))) {
            fzta_failf(err, "OpenCode's npm executable is missing; run sync-home to repair @opencode/cli");
            st = status_failed;
        } else {
            buf_put(out, buf_str(&p));
        }
        buf_drop(&p);
    } else {
        buf_put(out, buf_str(&program));
    }
    buf_drop(&program);
    return st;
}

STATUS static enum status check_open_code_auth(str file, struct fzta_cause *err) {
    struct buf data = FZTA_BUF;
    struct error why;
    if (platform_file_read(file, &data, &why) != status_ok) {
        buf_drop(&data);
        fzta_failf(err, "OpenCode's Anthropic API login can't be read; run sync-home to provision it");
        return status_failed;
    }
    // Never the file's contents or the parser's error: they may hold the key.
    yyjson_doc *doc = fzta_json_read(buf_str(&data), nullptr);
    yyjson_val *a = doc != nullptr ? yyjson_obj_get(yyjson_doc_get_root(doc), "anthropic") : nullptr;
    bool ok = doc != nullptr && str_eq(fzta_json_text(a, "type"), STR("api")) && fzta_trim(fzta_json_text(a, "key")).len > 0;
    if (doc != nullptr) yyjson_doc_free(doc);
    buf_drop(&data);
    if (ok) return status_ok;
    fzta_failf(err, "OpenCode has no Anthropic API key login; run sync-home to provision it");
    return status_failed;
}

STATUS static enum status home_dir(struct buf *out, struct fzta_cause *err) {
    bool windows = fzt_is_windows();
    if (platform_env(windows ? platform_env_userprofile : platform_env_home, out) && out->len > 0) return status_ok;
    fzta_detailf(err, "%%%s%% is not defined", windows ? "USERPROFILE" : "HOME");
    return status_failed;
}

STATUS enum status fzta_launch_opencode(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                        const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)said;
    if (args->len > 1) return fzta_usage_error(err, "launch-opencode");
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    struct buf program = FZTA_BUF;
    struct buf home = FZTA_BUF;
    struct buf data_home = FZTA_BUF;
    struct buf auth = FZTA_BUF;
    struct buf dir = FZTA_BUF;
    enum status st = open_code_program(&program, err);
    if (st == status_ok) st = home_dir(&home, err);
    if (st == status_ok) {
        if (!platform_env(platform_env_xdg_data, &data_home) || data_home.len == 0) {
            struct buf local = FZTA_BUF;
            buf_clear(&data_home);
            platform_path_join(&local, buf_str(&home), STR(".local"));
            platform_path_join(&data_home, buf_str(&local), STR("share"));
            buf_drop(&local);
        }
        struct buf oc = FZTA_BUF;
        platform_path_join(&oc, buf_str(&data_home), STR("opencode"));
        platform_path_join(&auth, buf_str(&oc), STR("auth.json"));
        buf_drop(&oc);
        st = check_open_code_auth(buf_str(&auth), err);
    }
    if (st == status_ok) st = fzta_launch_folder(out, STR("Claude in OpenCode (API key)"), STR(FZTA_REPOS_ROOT), args, &dir, err);
    if (st == status_ok && dir.len > 0) {
        fzta_write_out(out, STR("Starting Claude in OpenCode using the Anthropic API key\xE2\x80\xA6\n"));
        struct fzt_strings argv = {0};
        fzt_strings_push(&argv, buf_str(&program));
        st = respawn_here(buf_str(&dir), STR("OpenCode"), &argv, false, lang_keep_failed, err);
        fzt_strings_drop(&argv);
    }
    buf_drop(&dir);
    buf_drop(&auth);
    buf_drop(&data_home);
    buf_drop(&home);
    buf_drop(&program);
    return st;
}

// The paths under root matching parts, each `*` any run of characters within one name (Go's
// filepath.Glob for these patterns), appended to out.
// parts[at..count] are what is left to match.
static void glob(str root, const char *const *parts, size_t at, size_t count, struct fzt_strings *out) {
    if (at == count) {
        fzt_strings_push(out, root);
        return;
    }
    str first = str_from(parts[at]);
    size_t star = str_find(first, STR("*"));
    if (star == first.len) {
        struct buf p = FZTA_BUF;
        platform_path_join(&p, root, first);
        if (platform_file_exists(buf_str(&p))) glob(buf_str(&p), parts, at + 1, count, out);
        buf_drop(&p);
        return;
    }
    str pre = str_slice(first, 0, star);
    str post = str_slice(first, star + 1, first.len - star - 1);
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error why;
    if (platform_dir_list(root, &names, &why) == status_ok) {
        struct fzt_strings kept = {0};
        for (size_t i = 0; i < names.len; i++) {
            str n = buf_str(&names.items[i]);
            if (n.len >= pre.len + post.len && str_starts_with(n, pre) && str_ends_with(n, post)) {
                fzt_strings_push(&kept, n);
            }
        }
        if (kept.len > 1) qsort(kept.items, kept.len, sizeof kept.items[0], fzta_compare_bufs);
        for (size_t i = 0; i < kept.len; i++) {
            struct buf p = FZTA_BUF;
            platform_path_join(&p, root, buf_str(&kept.items[i]));
            glob(buf_str(&p), parts, at + 1, count, out);
            buf_drop(&p);
        }
        fzt_strings_drop(&kept);
    }
    platform_buf_list_drop(&names);
}

STATUS static enum status codex_program(struct buf *out, struct fzta_cause *err) {
    struct buf p = FZTA_BUF;
    if (!fzta_which(STR("codex"), &p)) {
        buf_drop(&p);
        fzta_failf(err, "Codex isn't installed here; run sync-home");
        return status_failed;
    }
    if (!fzt_is_windows() || is_exe(buf_str(&p))) {
        buf_put(out, buf_str(&p));
        buf_drop(&p);
        return status_ok;
    }
    // The native executable under the npm shims' folder.
    struct buf base = FZTA_BUF;
    const char *const at[] = {"node_modules", "@openai", "codex"};
    buf_put(&base, platform_path_parent(buf_str(&p)));
    for (size_t i = 0; i < 3; i++) {
        struct buf next = FZTA_BUF;
        platform_path_join(&next, buf_str(&base), str_from(at[i]));
        buf_drop(&base);
        base = next;
    }
    static const char *const first[] = {"node_modules", "@openai", "codex-win32-*", "vendor", "*", "bin", "codex.exe"};
    static const char *const second[] = {"vendor", "*", "codex", "codex.exe"};
    const char *const *patterns[] = {first, second};
    const size_t counts[] = {7, 4};
    bool found = false;
    for (size_t i = 0; i < 2 && !found; i++) {
        struct fzt_strings matches = {0};
        glob(buf_str(&base), patterns[i], 0, counts[i], &matches);
        if (matches.len == 1) {
            buf_put(out, buf_str(&matches.items[0]));
            found = true;
        }
        fzt_strings_drop(&matches);
    }
    buf_drop(&base);
    buf_drop(&p);
    if (found) return status_ok;
    fzta_failf(err, "Codex's native npm executable is missing; run sync-home");
    return status_failed;
}

// The shared Codex daemon keeps the environment of its first terminal, so this runtime stays in
// its pane (--no-daemon).
STATUS static enum status start_codex(str program, str dir, struct fzta_cause *err) {
    struct fzt_strings argv = {0};
    fzt_strings_push(&argv, program);
    fzt_strings_push(&argv, STR("--no-daemon"));
    enum status st = respawn_here(dir, STR("Codex"), &argv, false, lang_keep_failed, err);
    fzt_strings_drop(&argv);
    return st;
}

// --- work-on-app (builtin_workonapp.rs) ----------------------------------------------------------

void fzta_processes_drop(struct fzta_processes *p) {
    for (size_t i = 0; i < p->len; i++) {
        buf_drop(&p->items[i].exe);
        buf_drop(&p->items[i].repo);
    }
    FZT_LIST_DROP(p);
}

STATUS enum status fzta_app_repos(str file, struct fzt_strings *exes, struct fzt_strings *repos,
                                  struct fzta_cause *err) {
    struct buf data = FZTA_BUF;
    struct error why;
    if (platform_file_read(file, &data, &why) != status_ok) {
        buf_drop(&data);
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("can't read which repo each app is in"));
        return status_failed;
    }
    yyjson_read_err rerr;
    yyjson_doc *doc = fzta_json_read(buf_str(&data), &rerr);
    buf_drop(&data);
    if (doc == nullptr) {
        fzta_detail(err, str_from(rerr.msg));
        fzta_failf(err, "can't read %.*s", (int)file.len, file.ptr);
        return status_failed;
    }
    yyjson_val *m = yyjson_obj_get(yyjson_doc_get_root(doc), "appRepos");
    size_t i = 0;
    size_t max = 0;
    yyjson_val *k = nullptr;
    yyjson_val *v = nullptr;
    if (yyjson_is_obj(m)) {
        yyjson_obj_foreach(m, i, max, k, v) {
            struct buf lower = FZTA_BUF;
            uniseg_lowercase(&lower, (str){yyjson_get_str(k), yyjson_get_len(k)});
            str repo = yyjson_is_str(v) ? (str){yyjson_get_str(v), yyjson_get_len(v)} : STR("");
            // A later key replaces an earlier one, as the Rust's map insert.
            bool replaced = false;
            for (size_t e = 0; e < exes->len && !replaced; e++) {
                if (str_eq(buf_str(&exes->items[e]), buf_str(&lower))) {
                    buf_clear(&repos->items[e]);
                    buf_put(&repos->items[e], repo);
                    replaced = true;
                }
            }
            if (!replaced) {
                fzt_strings_push(exes, buf_str(&lower));
                fzt_strings_push(repos, repo);
            }
            buf_drop(&lower);
        }
    }
    yyjson_doc_free(doc);
    return status_ok;
}

// Whether a process is known, and the repo it is known by (which app_repos may give as "").
static bool known_repo(const struct fzta_process *p, const struct fzt_strings *exes, const struct fzt_strings *repos,
                       str *repo) {
    if (p->repo.len > 0) {
        *repo = buf_str(&p->repo);
        return true;
    }
    struct buf lower = FZTA_BUF;
    uniseg_lowercase(&lower, buf_str(&p->exe));
    bool hit = false;
    for (size_t i = 0; i < exes->len && !hit; i++) {
        if (str_eq(buf_str(&exes->items[i]), buf_str(&lower))) {
            *repo = buf_str(&repos->items[i]);
            hit = true;
        }
    }
    buf_drop(&lower);
    return hit;
}

struct job_order {
    const struct fzta_process *p;
    size_t at;
};

static int newest_job(const void *a, const void *b) {
    const struct job_order *x = a;
    const struct job_order *y = b;
    if (x->p->started != y->p->started) return x->p->started > y->p->started ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

// p's children (top excluded), newest first, appended to queue as indexes.
static void push_jobs(const struct fzta_processes *procs, size_t top, const struct fzta_process *p, size_t **queue,
                      size_t *len, size_t *cap) {
    struct job_order *kids = ALLOC(alloc_heap(), struct job_order, procs->len > 0 ? procs->len : 1);
    size_t n = 0;
    for (size_t i = 0; i < procs->len; i++) {
        const struct fzta_process *k = &procs->items[i];
        if (i == top || k->parent != p->pid || k->started < p->started ||
            fzta_ascii_fold_eq(buf_str(&k->exe), STR("conhost.exe"))) {
            continue;
        }
        kids[n++] = (struct job_order){k, i};
    }
    if (n > 1) qsort(kids, n, sizeof kids[0], newest_job);
    for (size_t i = 0; i < n; i++) {
        if (*len == *cap) {
            size_t grown = *cap == 0 ? 8 : *cap * 2;
            size_t *more = ALLOC(alloc_heap(), size_t, grown);
            for (size_t k = 0; k < *len; k++) more[k] = (*queue)[k];
            if (*queue != nullptr) ALLOC_DROP(alloc_heap(), *queue, *cap);
            *queue = more;
            *cap = grown;
        }
        (*queue)[(*len)++] = kids[i].at;
    }
    ALLOC_DROP(alloc_heap(), kids, procs->len > 0 ? procs->len : 1);
}

void fzta_find_app(const struct fzta_processes *procs, uint32_t root, const struct fzt_strings *exes,
                   const struct fzt_strings *repos, struct buf *repo, struct buf *running) {
    size_t top = procs->len;
    for (size_t i = 0; i < procs->len; i++) {
        if (procs->items[i].pid == root) top = i;
    }
    if (top == procs->len) return;
    // Only processes other than the pane's own are anyone's children.
    size_t *queue = nullptr;
    size_t len = 0;
    size_t cap = 0;
    push_jobs(procs, top, &procs->items[top], &queue, &len, &cap);
    bool found = false;
    for (size_t at = 0; at < len && !found; at++) {
        const struct fzta_process *p = &procs->items[queue[at]];
        str r = STR("");
        if (known_repo(p, exes, repos, &r)) {
            buf_put(repo, r);
            found = true;
            break;
        }
        if (running->len == 0) buf_put(running, buf_str(&p->exe));
        push_jobs(procs, top, p, &queue, &len, &cap);
    }
    if (queue != nullptr) ALLOC_DROP(alloc_heap(), queue, cap);
    if (found) {
        buf_clear(running);
        return;
    }
    str r = STR("");
    if (known_repo(&procs->items[top], exes, repos, &r)) {
        buf_put(repo, r);
        buf_clear(running);
        return;
    }
    if (running->len == 0) buf_put(running, buf_str(&procs->items[top].exe));
}

#define NOT_SAID "the world can't say what the tab you came from is running"

// What runs in the active pane of tab, by the world's record, and the pane's own program among it
// (pane_processes). A role started by hand isn't known by its repo: that needs the build's record
// of its component, which only ix.exe holds (ORD-412).
STATUS static enum status pane_processes(str tab, struct fzta_processes *out, uint32_t *root, struct fzta_cause *err) {
    *root = 0;
    uint32_t pane = 0;
    if (fzta_tab_pane(tab, &pane, err) != status_ok) {
        fzta_fail(err, STR(NOT_SAID));
        return status_failed;
    }
    struct lang_world *w = nullptr;
    struct lang_world_error werr;
    struct lang_processes *recorded = nullptr;
    enum status st = fzta_world(&w, &werr);
    if (st == status_ok) {
        struct lang_role_processes req = {.pane = pane, .has_pane = true, .running = true};
        st = lang_world_role_processes(w, &req, &recorded, &werr);
    }
    if (st != status_ok) {
        fzta_world_failed(err, &werr);
        fzta_fail(err, STR(NOT_SAID));
        return st;
    }
    for (size_t i = 0; i < recorded->processes.len; i++) {
        const struct lang_process_record *r = &recorded->processes.items[i];
        struct fzta_process *p = FZT_PUSH(out);
        *p = (struct fzta_process){r->pid, r->parent, FZTA_BUF, (uint64_t)r->started, FZTA_BUF};
        buf_put(&p->exe, fzta_image_name(r->image));
        if (r->pid == r->owner) *root = r->pid;
    }
    lang_free(alloc_heap(), &lang_processes_desc, recorded);
    if (*root == 0) {
        fzta_failf(err, "the world recorded no program running in that tab");
        return status_failed;
    }
    return status_ok;
}

STATUS enum status fzta_repo_checkout(const struct fzta_writer *out, str root, str repo, struct buf *dir,
                                      struct fzta_cause *err) {
    size_t slash = repo.len;
    for (size_t i = repo.len; i > 0; i--) {
        if (repo.ptr[i - 1] == '/') {
            slash = i - 1;
            break;
        }
    }
    str base = slash < repo.len ? str_slice(repo, slash + 1, repo.len - slash - 1) : repo;
    struct buf joined = FZTA_BUF;
    platform_path_join(&joined, root, base);
    fzt_path_clean(dir, buf_str(&joined), fzt_is_windows());
    buf_drop(&joined);
    struct buf git = FZTA_BUF;
    platform_path_join(&git, buf_str(dir), STR(".git"));
    bool checked_out = platform_file_exists(buf_str(&git));
    buf_drop(&git);
    if (checked_out) return status_ok;
    if (platform_file_exists(buf_str(dir))) {
        fzta_failf(err, "%.*s exists but isn't a git checkout", (int)dir->len, dir->ptr);
        buf_clear(dir);
        return status_failed;
    }
    struct buf line = FZTA_BUF;
    buf_format(&line, "Cloning %.*s into %.*s\n", (int)repo.len, repo.ptr, (int)dir->len, dir->ptr);
    fzta_write_out(out, buf_str(&line));
    buf_drop(&line);
    struct buf url = FZTA_BUF;
    buf_format(&url, FZTA_FORGEJO_BASE "%.*s.git", (int)repo.len, repo.ptr);
    // git's own words go where the Rust let git write them, once it has ended.
    const str args[] = {STR("clone"), buf_str(&url), buf_str(dir)};
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    enum status st = fzta_git(STR(""), args, 3, nullptr, 0, STR(""), &ran, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else {
        fzta_write_out(out, buf_str(&ran.output));
        if (!fzta_exited_well(&ran.exit)) {
            struct buf exit = FZTA_BUF;
            fzta_exit_text(&ran.exit, &exit);
            fzta_detail(err, buf_str(&exit));
            buf_drop(&exit);
            st = status_failed;
        }
    }
    if (st != status_ok) {
        fzta_failf(err, "couldn't clone %.*s (git's reason is above)", (int)repo.len, repo.ptr);
        buf_clear(dir);
    }
    buf_drop(&ran.output);
    buf_drop(&url);
    return st;
}

// The folder the agent starts in: the app's repo, else one the person picks (work_folder).
STATUS static enum status work_folder(const struct fzta_writer *out, str agent, str tab, struct buf *dir,
                                      struct fzta_cause *err) {
    struct fzt_strings exes = {0};
    struct fzt_strings repos = {0};
    struct fzta_processes procs = {0};
    struct buf repo = FZTA_BUF;
    struct buf running = FZTA_BUF;
    uint32_t root = 0;
    struct buf state = FZTA_BUF;
    fzta_home_state(&state);
    enum status st = fzta_app_repos(buf_str(&state), &exes, &repos, err);
    buf_drop(&state);
    if (st == status_ok) st = pane_processes(tab, &procs, &root, err);
    if (st == status_ok) {
        fzta_find_app(&procs, root, &exes, &repos, &repo, &running);
        if (repo.len > 0) {
            st = fzta_repo_checkout(out, STR(FZTA_REPOS_ROOT), buf_str(&repo), dir, err);
        } else {
            // The Rust opened the folder picker titled with what the tab runs, at the tab's
            // folder; the picker waits on a door (fzta_pick_folder).
            st = fzta_pick_folder(dir, err);
            if (st != status_ok) {
                str what = running.len > 0 ? buf_str(&running) : STR("nothing");
                fzta_failf(err, "no app recognized (that tab is running %.*s), so %s needs a folder", (int)what.len,
                           what.ptr, str_eq(agent, STR("codex")) ? "Codex" : "Claude");
            }
        }
    }
    buf_drop(&running);
    buf_drop(&repo);
    fzta_processes_drop(&procs);
    fzt_strings_drop(&repos);
    fzt_strings_drop(&exes);
    return st;
}

STATUS enum status fzta_work_on_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)said;
    if (args->len != 1) return fzta_usage_error(err, "work-on-app");
    str agent = buf_str(&args->items[0]);
    if (!str_eq(agent, STR("claude")) && !str_eq(agent, STR("codex"))) return fzta_usage_error(err, "work-on-app");
    struct buf tab = FZTA_BUF;
    fzta_caller_option(str_slice(STR(FZTA_ORIGIN_TAB_OPTION), 1, sizeof FZTA_ORIGIN_TAB_OPTION - 2), &tab);
    if (tab.len == 0) {
        buf_drop(&tab);
        fzta_failf(err,
                   "the world didn't say which tab this was started from: use the at menu or the Ctrl+T chord");
        return status_failed;
    }
    struct buf dir = FZTA_BUF;
    enum status st = work_folder(out, agent, buf_str(&tab), &dir, err);
    if (st == status_ok && dir.len > 0) {
        if (str_eq(agent, STR("claude"))) {
            st = fzta_start_claude(buf_str(&dir), STR(""), false, err);
        } else {
            struct buf program = FZTA_BUF;
            st = codex_program(&program, err);
            if (st == status_ok) st = start_codex(buf_str(&program), buf_str(&dir), err);
            buf_drop(&program);
        }
    }
    buf_drop(&dir);
    buf_drop(&tab);
    return st;
}

// --- resume-claude (builtin_claude_resume.rs) ----------------------------------------------------

static void claude_home(struct buf *out) {
    (void)platform_env(fzt_is_windows() ? platform_env_userprofile : platform_env_home, out);
}

static void path3(str a, const char *b, const char *c, struct buf *out) {
    struct buf mid = FZTA_BUF;
    platform_path_join(&mid, a, str_from(b));
    platform_path_join(out, buf_str(&mid), str_from(c));
    buf_drop(&mid);
}

STATUS enum status fzta_resume_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    if (args->len > 0) {
        bool named = args->len <= 2 && !str_starts_with(buf_str(&args->items[0]), STR("-")) &&
                     (args->len == 1 || str_eq(buf_str(&args->items[1]), STR("--chrome")));
        if (!named) return fzta_usage_error(err, "resume-claude");
        str id = buf_str(&args->items[0]);
        struct buf home = FZTA_BUF;
        struct buf projects = FZTA_BUF;
        struct buf dir = FZTA_BUF;
        claude_home(&home);
        path3(buf_str(&home), ".claude", "projects", &projects);
        enum status st = status_ok;
        // Claude resumes a session in its own folder, as the picker does; one this PC has no
        // transcript of starts here, and Claude says it can't find it.
        if (fzta_claude_session_folder(buf_str(&projects), id, &dir)) {
            if (!platform_is_dir(buf_str(&dir))) {
                fzta_failf(err, "%.*s's folder %.*s is gone, so Claude can't resume it there", (int)id.len, id.ptr,
                           (int)dir.len, dir.ptr);
                st = status_failed;
            }
        } else {
            struct error why;
            st = platform_current_dir(&dir, &why);
            if (st != status_ok) fzta_detail(err, error_text(&why));
        }
        if (st == status_ok) st = fzta_start_claude(buf_str(&dir), id, args->len == 2, err);
        buf_drop(&dir);
        buf_drop(&projects);
        buf_drop(&home);
        return st;
    }
    struct buf home = FZTA_BUF;
    claude_home(&home);
    struct buf projects = FZTA_BUF;
    struct buf state = FZTA_BUF;
    struct buf titles = FZTA_BUF;
    path3(buf_str(&home), ".claude", "projects", &projects);
    path3(buf_str(&home), ".local", "state", &state);
    platform_path_join(&titles, buf_str(&state), STR("claude-title"));
    struct fzta_claude_sessions sessions = {0};
    fzta_claude_sessions(buf_str(&projects), buf_str(&titles), &sessions);
    enum status st = status_ok;
    if (sessions.len == 0) {
        fzta_failf(err, "no Claude sessions on this PC");
        st = status_failed;
    }
    struct buf target = FZTA_BUF;
    bool picked = false;
    if (st == status_ok) {
        int64_t now = platform_unix_ms() / 1000;
        struct fzt_items items = {0};
        struct fzt_item *h = fzt_items_push(&items);
        h->depth = -1;
        fzt_strings_push(&h->fields, STR("Name"));
        fzt_strings_push(&h->fields, STR("Folder \xC2\xB7 last active \xC2\xB7 first prompt"));
        for (size_t i = 0; i < sessions.len; i++) {
            const struct fzta_claude_session *s = &sessions.items[i];
            struct fzt_item *it = fzt_items_push(&items);
            it->parent_idx = -1;
            it->property_of = -1;
            struct buf name = FZTA_BUF;
            fzta_one_line(buf_str(&s->name), 40, &name);
            fzt_strings_push(&it->fields, buf_str(&name));
            buf_drop(&name);
            struct buf label = FZTA_BUF;
            struct buf about = FZTA_BUF;
            fzta_folder_label(buf_str(&s->folder), &label);
            fzta_one_line(buf_str(&label), 24, &about);
            buf_put(&about, STR(" \xC2\xB7 "));
            fzta_ago(s->active != INT64_MIN ? s->active : now, now, &about);
            buf_put(&about, STR(" \xC2\xB7 "));
            fzta_one_line(buf_str(&s->prompt), 120, &about);
            fzt_strings_push(&it->fields, buf_str(&about));
            buf_drop(&about);
            buf_drop(&label);
            struct buf at = FZTA_BUF;
            buf_format(&at, "%zu", i);
            fzt_item_set_action(it, STR("command"), buf_str(&at));
            buf_drop(&at);
        }
        struct buf title = FZTA_BUF;
        buf_format(&title, "Resume a Claude session (%zu on this PC, newest first)", sessions.len);
        st = fzta_pick_row(&items, buf_str(&title), &target, &picked, err);
        buf_drop(&title);
    }
    if (st == status_ok && picked) {
        int64_t i = 0;
        if (!fzta_atoi(buf_str(&target), &i) || i < 0) i = 0;
        const struct fzta_claude_session *s = &sessions.items[(size_t)i < sessions.len ? (size_t)i : sessions.len - 1];
        if (!platform_is_dir(buf_str(&s->folder))) {
            fzta_failf(err, "%.*s's folder %.*s is gone, so Claude can't resume it there", (int)s->name.len,
                       s->name.ptr, (int)s->folder.len, s->folder.ptr);
            st = status_failed;
        } else {
            st = fzta_start_claude(buf_str(&s->folder), buf_str(&s->id), false, err);
        }
    }
    buf_drop(&target);
    fzta_claude_sessions_drop(&sessions);
    buf_drop(&titles);
    buf_drop(&state);
    buf_drop(&projects);
    buf_drop(&home);
    return st;
}
