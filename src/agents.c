// The agent launchers (the Rust's claude_app.rs, builtin_agents.rs and builtin_workonapp.rs): launch-claude and
// work-on-app; and the past sessions this PC has the transcripts of, which resume.c lists while home can't be asked.
//
// Every one starts its agent in this tab: the world restarts the pane as it when this process is
// the pane's own program (a pick from the at menu), and, typed in a shell, it opens as a tab after
// this one. Outside a pane of the world it fails. claude-harness is a world role, started directly,
// never a typed shell line (kb c-world-menu-starts-at-claude). Claude Code's own interface isn't run in
// ix: ix checks what its Claude has, which that interface doesn't say (kb
// ix-polices-claude-no-accounts). The past sessions are ix's own Claude's.
#include <stdlib.h>

#include "base/ascii.h"
#include "fzta.h"
#include "platform/core.h"

str fzta_json_text(yyjson_val *obj, const char *key) {
    yyjson_val *v = yyjson_is_obj(obj) ? yyjson_obj_get(obj, key) : nullptr;
    return yyjson_is_str(v) ? (str){yyjson_get_str(v), yyjson_get_len(v)} : STR("");
}

// --- Text ----------------------------------------------------------------------------------------

// The rune at s[i] (base's reading): its length, and whether it is White_Space (char::is_whitespace).
static size_t rune_at(str s, size_t i, bool *space) {
    size_t n = 0;
    *space = fzt_is_space(utf8_decode(s, i, &n));
    return n;
}

void fzta_one_line(str text, size_t width, struct buf *out) {
    size_t chars = 0;
    bool pending = false; // a space between words, written before the next one
    bool wrote = false;
    for (size_t i = 0; i < text.len && chars < width;) {
        bool space = false;
        size_t n = rune_at(text, i, &space);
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
        size_t n = rune_at(s, start, &space);
        if (!space) break;
        start += n;
    }
    size_t end = s.len;
    while (end > start) {
        size_t n = 0;
        if (!fzt_is_space(utf8_decode_last(str_slice(s, start, end - start), end - start, &n))) break;
        end -= n;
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
        date_format(out, fzta_local_moment(then), DATE_DAY);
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
                if (!has_type && ascii_same_fold(name, STR("type"))) {
                    type = v;
                    has_type = true;
                } else if (!has_text && ascii_same_fold(name, STR("text"))) {
                    t = v;
                    has_text = true;
                }
            }
            if (str_eq(type, STR("image"))) continue; // a picture beside their words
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

// --- Claude sessions (builtin_claude_resume.rs) --------------------------------------------------

// The first prompt is near the top, and the titles are rewritten all through a transcript, so its
// tail has the newest.
#define SESSION_HEAD ((uint64_t)2 << 20)
#define SESSION_TAIL ((uint64_t)256 << 10)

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

// Reads one transcript; false for one with no prompt typed.
static bool read_session(str file, struct fzta_claude_session *s) {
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
    if (keep) buf_put(&s->name, buf_str(found.custom.len > 0 ? &found.custom : &found.ai));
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

void fzta_claude_sessions(str projects, struct fzta_claude_sessions *out) {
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
        if (read_session(buf_str(&files.items[i]), &s)) *FZT_PUSH(&read) = s;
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
    if (fzta_core_global_option(STR("@claude-app"), out, err) == status_ok) return status_ok;
    fzta_fail(err, STR("can't ask the world which Claude app to start"));
    return status_failed;
}

// The world's @claude-app, which must say which app, and one a pane of the world can run.
STATUS static enum status read_claude_app(struct buf *out, struct fzta_cause *err) {
    if (claude_app_setting(out, err) != status_ok) return status_failed;
    if (out->len > 0) return status_ok;
    fzta_failf(err, "the world's @claude-app doesn't say which Claude app to start: it is " FZTA_APP_CLAUDE_HARNESS);
    return status_failed;
}

// Whether the world's @claude-app names claude-harness, the one Claude app a pane of the world runs.
STATUS static enum status claude_app_is_harness(struct fzta_cause *err) {
    struct buf app = FZTA_BUF;
    enum status st = read_claude_app(&app, err);
    if (st == status_ok && !str_eq(buf_str(&app), STR(FZTA_APP_CLAUDE_HARNESS))) {
        struct buf quoted = FZTA_BUF;
        ascii_quote(&quoted, ascii_quote_go, buf_str(&app));
        fzta_failf(err, "the world's @claude-app is %.*s: it can be " FZTA_APP_CLAUDE_HARNESS, (int)quoted.len,
                   quoted.ptr);
        buf_drop(&quoted);
        st = status_failed;
    }
    buf_drop(&app);
    return st;
}

// claude-harness's window, typed (window, its values), started in this tab: the pane restarts holding
// it when this process is the pane's own program; typed in a shell, it opens as a tab after this one, in its folder.
STATUS static enum status window_here(struct lang_claude_harness_window *window, struct fzta_cause *err) {
    struct lang_app_run run = {0};
    lang_app_run_set_claude_harness_window(&run, window);
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    if (caller.own) {
        // Respawning the native pane this run is the program of asks this run to end; the call returns all the same.
        if (fzta_core_respawn_run(caller.pane, &run, err) == status_ok) return status_ok;
        fzta_fail(err, STR("the world couldn't start " FZTA_APP_CLAUDE_HARNESS " in this tab"));
        return status_failed;
    }
    if (!caller.has_tab) {
        fzta_failf(err, "the world didn't say which tab this is");
        return status_failed;
    }
    struct buf client = FZTA_BUF;
    enum status st = fzta_caller_client(&client, err);
    if (st == status_ok) {
        struct fzta_tab_request req = {
            .beside = true,
            .tab = caller.tab,
            .native = true,
            .show_to = buf_str(&client),
            .program = {.working_directory = window->dir, .keep = lang_keep_none},
            .run = &run,
        };
        st = fzta_open_tab(&req, STR(FZTA_APP_CLAUDE_HARNESS), err);
    }
    buf_drop(&client);
    return st;
}

STATUS enum status fzta_start_claude(str dir, str session_id, struct fzta_cause *err) {
    if (claude_app_is_harness(err) != status_ok) return status_failed;
    struct lang_claude_harness_window window = {.dir = dir, .resume = session_id};
    return window_here(&window, err);
}

// launch-claude from folder (empty: claude-harness picks the repo itself).
STATUS static enum status launch_claude(str folder, struct fzta_cause *err) {
    struct fzta_caller caller;
    if (fzta_caller_pane(&caller, err) != status_ok) return status_failed;
    enum status st = status_ok;
    if (folder.len == 0) {
        if (claude_app_is_harness(err) != status_ok) return status_failed;
        struct lang_claude_harness_window window = {.dir = platform_folder(platform_folder_repos), .pick_repo = true};
        return window_here(&window, err);
    }
    struct buf dir = FZTA_BUF;
    st = fzta_pick_folder(folder, &dir, err);
    if (st == status_ok && dir.len > 0) st = fzta_start_claude(buf_str(&dir), STR(""), err);
    buf_drop(&dir);
    return st;
}

STATUS enum status fzta_launch_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    if (args->len > 1) return fzta_usage_error(err, "launch-claude");
    return launch_claude(args->len == 1 ? buf_str(&args->items[0]) : STR(""), err);
}

STATUS enum status fzta_launch_claude_typed(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                            const void *values, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    const struct lang_fzt_automate_launch_claude *launch = values;
    return launch_claude(launch->folder, err);
}

// --- work-on-app (builtin_workonapp.rs) ----------------------------------------------------------
//
// Claude in the repo of the app in the tab it was opened from; where that repo isn't known, the list of repos (kb
// tmux-current-chords). It never is: an app of ix's own runs in ix and has no program in its tab, and the world lists no
// other program with its repo. So the list opens until ix can say which repo a tab's app is from.

STATUS enum status fzta_work_on_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    // A second word is the tab it came from, which the menu's takeover and the Ctrl+T chord give it.
    uint32_t tab = 0;
    if (args->len != 1 && args->len != 2) return fzta_usage_error(err, "work-on-app");
    if (!str_eq(buf_str(&args->items[0]), STR("claude"))) return fzta_usage_error(err, "work-on-app");
    if (args->len == 2 && !fzta_parse_tab(buf_str(&args->items[1]), &tab)) return fzta_usage_error(err, "work-on-app");
    return launch_claude(STR(""), err);
}

STATUS enum status fzta_work_on_app_typed(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                          const void *values, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    const struct lang_fzt_automate_work_on_app *work = values;
    if (work->agent != lang_fzt_automate_agent_claude) return fzta_usage_error(err, "work-on-app");
    return launch_claude(STR(""), err);
}
