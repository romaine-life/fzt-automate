// The desktop's built-ins (the Rust's builtin_desktop.rs and desktop.rs, Go's
// builtin_desktop.go): open windows, Start-menu programs, and switching to or starting a program.
//
// The desktop is read through ix/platform's outside doors (platform_outside_*, kb
// c-world-outside-doors, ORD-590): the taskbar's windows, a switch past Windows' foreground lock,
// the Start menu's apps, a Start menu id's program and a program's description. Each door is
// called from one function here that c-checker lists, and the lists are copied into this
// component's own records at once. Elsewhere than Windows the listings fail "this works on Windows
// only", as the Rust's did.
#include "base/ascii.h"
#include "fzta.h"
#include "platform/core.h"
#include "platform/outside.h"

#include <stdckdint.h>

// --- The doors (c-checker's outside_window_sites) --------------------------------------------------

// A door's failure, "what: the cause", as the Rust's fail(what, cause): what is said, the cause is
// under it in the log.
static void door_failed(struct fzta_cause *err, str text) {
    size_t colon = str_find(text, STR(": "));
    if (colon >= text.len) {
        fzta_failf(err, "%.*s", (int)text.len, text.ptr);
        return;
    }
    fzta_detail(err, (str){&text.ptr[colon + 2], text.len - colon - 2});
    fzta_fail(err, (str){text.ptr, colon});
}

void fzta_windows_drop(struct fzta_windows *ws) {
    for (size_t i = 0; i < ws->len; i++) {
        buf_drop(&ws->items[i].title);
        buf_drop(&ws->items[i].program);
        buf_drop(&ws->items[i].app_id);
        buf_drop(&ws->items[i].app);
    }
    if (ws->items) ALLOC_DROP(alloc_heap(), ws->items, ws->cap);
    *ws = (struct fzta_windows){0};
}

void fzta_windows_push(struct fzta_windows *ws, uint64_t handle, uint32_t pid, str title, str program, str app_id, str app) {
    if (ws->len == ws->cap) {
        size_t cap = ws->cap ? ws->cap * 2 : 16;
        ws->items = ws->items ? ALLOC_RESIZE(alloc_heap(), ws->items, ws->cap, cap)
                              : ALLOC(alloc_heap(), struct fzta_window, cap);
        ws->cap = cap;
    }
    struct fzta_window *w = &ws->items[ws->len++];
    *w = (struct fzta_window){
        .handle = handle, .pid = pid, .title = FZTA_BUF, .program = FZTA_BUF, .app_id = FZTA_BUF, .app = FZTA_BUF};
    buf_put(&w->title, title);
    buf_put(&w->program, program);
    buf_put(&w->app_id, app_id);
    buf_put(&w->app, app);
}

// The windows the taskbar shows, on every virtual desktop, the most recent first (list_windows); app_ids: each one's
// app id too.
STATUS static enum status desktop_windows(bool app_ids, struct fzta_windows *out, struct fzta_cause *err) {
    struct platform_outside_desktop_windows list;
    struct error why;
    if (platform_outside_desktop_windows_list(alloc_heap(), app_ids, &list, &why) != status_ok) {
        platform_outside_desktop_windows_drop(&list);
        door_failed(err, error_text(&why));
        return status_failed;
    }
    for (size_t i = 0; i < list.len; i++) {
        const struct platform_outside_desktop_window *w = &list.items[i];
        fzta_windows_push(out, w->window, w->pid, buf_str(&w->title), buf_str(&w->program), buf_str(&w->app_id),
                          buf_str(&w->app));
    }
    platform_outside_desktop_windows_drop(&list);
    return status_ok;
}

// Whether the window is still there.
static bool desktop_window_exists(uint64_t handle) {
    return platform_outside_window_exists(handle);
}

// Brings the window to the front, past Windows' foreground lock: whether Windows took it
// (focus_window).
static bool desktop_switch(uint64_t handle) {
    return platform_outside_window_switch(handle);
}

// The Start menu's apps (start_apps): each name and AppUserModelID.
STATUS static enum status desktop_start_apps(struct fzt_strings *names, struct fzt_strings *ids,
                                             struct fzta_cause *err) {
    struct platform_outside_start_apps list;
    struct error why;
    if (platform_outside_start_apps_list(alloc_heap(), &list, &why) != status_ok) {
        platform_outside_start_apps_drop(&list);
        door_failed(err, error_text(&why));
        return status_failed;
    }
    for (size_t i = 0; i < list.len; i++) {
        fzt_strings_push(names, buf_str(&list.items[i].name));
        fzt_strings_push(ids, buf_str(&list.items[i].app_id));
    }
    platform_outside_start_apps_drop(&list);
    return status_ok;
}

// The program a Start menu AppID names, or nothing (app_id_path).
static void desktop_app_program(str app_id, struct buf *out) {
    (void)platform_outside_app_program(app_id, out);
}

// A program's FileDescription (file_description), empty when it has none.
static bool desktop_describe(str path, struct buf *out) {
    return platform_outside_file_description(path, out);
}

// --- Rows and names ------------------------------------------------------------------------------

// name with tabs as spaces, numbered when it repeats ("Notepad (2)"): fzt returns the picked name,
// so two rows can't share one (unique_names). seen holds every name given before.
static void unique_name(struct fzt_strings *seen, str name, struct buf *out) {
    struct buf plain = FZTA_BUF;
    for (size_t i = 0; i < name.len; i++) buf_put_byte(&plain, name.ptr[i] == '\t' ? ' ' : name.ptr[i]);
    size_t n = 1;
    for (size_t i = 0; i < seen->len; i++) {
        if (str_eq(buf_str(&seen->items[i]), buf_str(&plain))) n++;
    }
    fzt_strings_push(seen, buf_str(&plain));
    buf_put(out, buf_str(&plain));
    if (n > 1) buf_format(out, " (%zu)", n);
    buf_drop(&plain);
}

static bool ascii_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

void fzta_short_program_name(str path, struct buf *out) {
    if (path.len == 0) return;
    str base = platform_path_file_name(path);
    // Go's filepath.Ext: from the last dot of the name.
    for (size_t i = base.len; i > 0; i--) {
        if (base.ptr[i - 1] == '.') {
            base.len = i - 1;
            break;
        }
    }
    struct buf lower = FZTA_BUF;
    uniseg_lowercase(&lower, base);
    // (?i)([a-z])[-_]?x?(?:64|32)$, replaced by the letter: the leftmost match starts at the letter,
    // so the longest run between it and the digits is tried first.
    str l = buf_str(&lower);
    if (str_ends_with(l, STR("64")) || str_ends_with(l, STR("32"))) {
        str head = {l.ptr, l.len - 2};
        static const char *const between[] = {"-x", "_x", "x", "-", "_", ""};
        for (size_t i = 0; i < sizeof between / sizeof between[0]; i++) {
            str b = str_from(between[i]);
            if (!str_ends_with(head, b)) continue;
            str rest = {head.ptr, head.len - b.len};
            if (rest.len > 0 && ascii_letter(rest.ptr[rest.len - 1])) {
                buf_put(out, rest);
                buf_drop(&lower);
                return;
            }
        }
    }
    buf_put(out, l);
    buf_drop(&lower);
}

void fzta_window_id(uint64_t handle, struct buf *out) {
    buf_format(out, "%llu", (unsigned long long)handle);
}

void fzta_window_rows_of(const struct fzta_windows *ws, uint32_t own, struct fzta_rows *out) {
    struct fzt_strings seen = {0};
    for (size_t i = 0; i < ws->len; i++) {
        const struct fzta_window *w = &ws->items[i];
        if (w->pid == own) continue;
        struct buf name = FZTA_BUF;
        struct buf description = FZTA_BUF;
        fzta_short_program_name(buf_str(&w->program), &name);
        if (name.len == 0) uniseg_lowercase(&name, buf_str(&w->app)); // a Flatpak's, a game's
        if (name.len == 0) { // no menu has it: its id, "com.carriez.flutter_hbb"
            str app = buf_str(&w->app_id);
            size_t at = app.len;
            while (at > 0 && app.ptr[at - 1] != '.') at--;
            uniseg_lowercase(&name, str_slice(app, at, app.len - at));
        }
        if (name.len == 0) {
            buf_put(&name, buf_str(&w->title));
            if (w->pid != 0) buf_format(&description, "pid %u", w->pid);
        } else {
            buf_put(&description, buf_str(&w->title));
        }
        struct buf shown = FZTA_BUF;
        unique_name(&seen, buf_str(&name), &shown);
        struct fzt_strings words = {0};
        struct buf id = FZTA_BUF;
        fzta_window_id(w->handle, &id);
        fzt_strings_push(&words, STR("focus"));
        fzt_strings_push(&words, buf_str(&id));
        struct buf action = FZTA_BUF;
        fzta_join_args(&words, &action);
        fzta_rows_push(out, buf_str(&shown), buf_str(&description), buf_str(&action));
        buf_drop(&action);
        buf_drop(&id);
        fzt_strings_drop(&words);
        buf_drop(&shown);
        buf_drop(&description);
        buf_drop(&name);
    }
    if (out->len == 0) fzta_rows_push(out, STR("no other window is open"), STR(""), STR(""));
    fzt_strings_drop(&seen);
}

bool fzta_is_program(str name, str app_id) {
    struct buf lower_buf = FZTA_BUF;
    uniseg_lowercase(&lower_buf, app_id);
    str lower = buf_str(&lower_buf);
    bool program = true;
    bool exe = str_ends_with(lower, STR(".exe"));
    bool link = str_starts_with(lower, STR("http://")) || str_starts_with(lower, STR("https://"));
    bool document = str_find(app_id, STR("\\")) < app_id.len && !exe;
    if (link || document) {
        program = false;
    } else {
        struct buf lower_name = FZTA_BUF;
        uniseg_lowercase(&lower_name, name);
        program = !str_starts_with(buf_str(&lower_name), STR("uninstall"));
        buf_drop(&lower_name);
    }
    // \\unins[^\\]*\.exe$
    if (program && exe) {
        size_t slash = lower.len;
        for (size_t i = lower.len; i > 0; i--) {
            if (lower.ptr[i - 1] == '\\') {
                slash = i - 1;
                break;
            }
        }
        if (slash < lower.len && str_starts_with((str){&lower.ptr[slash + 1], lower.len - slash - 1}, STR("unins"))) {
            program = false;
        }
    }
    buf_drop(&lower_buf);
    return program;
}

const struct fzta_window *fzta_window_for(const struct fzta_windows *ws, str name, const str *paths, size_t count,
                                          fzta_describe_fn describe) {
    for (size_t p = 0; p < count; p++) {
        if (!platform_path_is_absolute(paths[p])) continue;
        for (size_t i = 0; i < ws->len; i++) {
            if (ascii_same_fold(buf_str(&ws->items[i].program), paths[p])) return &ws->items[i];
        }
    }
    for (size_t i = 0; i < ws->len; i++) {
        const struct fzta_window *w = &ws->items[i];
        if (str_eq(buf_str(&w->title), name)) return w;
        if (w->program.len > 0) {
            struct buf d = FZTA_BUF;
            (void)describe(buf_str(&w->program), &d);
            bool named = str_eq(buf_str(&d), name);
            buf_drop(&d);
            if (named) return w;
        }
    }
    return nullptr;
}

// Go's strconv.ParseUint(s, 0, 64) as the Rust wrote it: decimal, or 0x, 0o, 0b, or a leading 0
// for octal, with underscores between digits.
static bool parse_uint0(str s, uint64_t *out) {
    str digits = s;
    unsigned radix = 10;
    if (str_starts_with(s, STR("0x")) || str_starts_with(s, STR("0X"))) {
        digits = (str){&s.ptr[2], s.len - 2};
        radix = 16;
    } else if (str_starts_with(s, STR("0o")) || str_starts_with(s, STR("0O"))) {
        digits = (str){&s.ptr[2], s.len - 2};
        radix = 8;
    } else if (str_starts_with(s, STR("0b")) || str_starts_with(s, STR("0B"))) {
        digits = (str){&s.ptr[2], s.len - 2};
        radix = 2;
    } else if (s.len > 1 && s.ptr[0] == '0') {
        digits = (str){&s.ptr[1], s.len - 1};
        radix = 8;
    }
    if (digits.len == 0 || digits.ptr[0] == '_' || digits.ptr[digits.len - 1] == '_' ||
        str_find(digits, STR("__")) < digits.len) {
        return false;
    }
    // Rust's from_str_radix: an optional +, then at least one digit, none past u64.
    size_t at = digits.ptr[0] == '+' ? 1 : 0;
    uint64_t n = 0;
    bool any = false;
    for (; at < digits.len; at++) {
        char c = digits.ptr[at];
        if (c == '_') continue;
        unsigned d = 0;
        if (c >= '0' && c <= '9') {
            d = (unsigned)(c - '0');
        } else if (c >= 'a' && c <= 'z') {
            d = (unsigned)(c - 'a') + 10;
        } else if (c >= 'A' && c <= 'Z') {
            d = (unsigned)(c - 'A') + 10;
        } else {
            return false;
        }
        if (d >= radix) return false;
        if (ckd_mul(&n, n, (uint64_t)radix) || ckd_add(&n, n, (uint64_t)d)) return false;
        any = true;
    }
    *out = n;
    return any;
}

STATUS enum status fzta_parse_window_id(str s, uint64_t *out, struct fzta_cause *err) {
    uint64_t n = 0;
    if (parse_uint0(s, &n) && n != 0) {
        *out = n;
        return status_ok;
    }
    struct buf quoted = FZTA_BUF;
    ascii_quote(&quoted, ascii_quote_go, s);
    fzta_detailf(err, "%.*s is not a window handle", (int)quoted.len, quoted.ptr);
    fzta_fail(err, STR("that row doesn't name a window"));
    buf_drop(&quoted);
    return status_failed;
}

// --- The built-ins -------------------------------------------------------------------------------

STATUS enum status fzta_window_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    struct fzta_windows ws = {0};
    enum status st = desktop_windows(false, &ws, err);
    if (st == status_ok) fzta_window_rows_of(&ws, platform_process_id(), out);
    fzta_windows_drop(&ws);
    return st;
}

STATUS enum status fzta_focus(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                              struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    if (args->len != 1) return fzta_usage_error(err, "focus");
    uint64_t h = 0;
    if (fzta_parse_window_id(buf_str(&args->items[0]), &h, err) != status_ok) return status_failed;
    if (!desktop_window_exists(h)) {
        fzta_failf(err, "that window has closed since the list was made");
        return status_failed;
    }
    if (!desktop_switch(h)) {
        fzta_failf(err, "the desktop refused to switch to that window");
        return status_failed;
    }
    return status_ok;
}

void fzta_program_rows_of(const struct fzt_strings *names, const struct fzt_strings *ids, struct fzta_rows *out) {
    struct fzt_strings seen = {0};
    for (size_t i = 0; i < names->len && i < ids->len; i++) {
        str name = buf_str(&names->items[i]);
        str id = buf_str(&ids->items[i]);
        if (!fzta_is_program(name, id)) continue;
        struct buf shown = FZTA_BUF;
        unique_name(&seen, name, &shown);
        struct fzt_strings words = {0};
        fzt_strings_push(&words, STR("installed-app"));
        fzt_strings_push(&words, name);
        fzt_strings_push(&words, id);
        struct buf action = FZTA_BUF;
        fzta_join_args(&words, &action);
        fzta_rows_push(out, buf_str(&shown), STR(""), buf_str(&action));
        buf_drop(&action);
        fzt_strings_drop(&words);
        buf_drop(&shown);
    }
    fzt_strings_drop(&seen);
}

STATUS enum status fzta_program_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                     struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    struct fzt_strings names = {0};
    struct fzt_strings ids = {0};
    enum status st = desktop_start_apps(&names, &ids, err);
    if (st == status_ok) fzta_program_rows_of(&names, &ids, out);
    fzt_strings_drop(&ids);
    fzt_strings_drop(&names);
    return st;
}

// "<name> is open, but the desktop refused to switch to it", or nothing when it switched.
STATUS static enum status switch_to(const struct fzta_window *w, str name, struct fzta_cause *err) {
    if (desktop_switch(w->handle)) return status_ok;
    fzta_failf(err, "%.*s is open, but the desktop refused to switch to it", (int)name.len, name.ptr);
    return status_failed;
}

// The path Windows reports for a running program's file: links followed; anything that can't be
// read stays as given (final_path).
static void final_path(str path, struct buf *out) {
    struct error why;
    if (!platform_path_is_absolute(path) || platform_canonicalize(path, out, &why) != status_ok) {
        buf_clear(out);
        buf_put(out, path);
    }
}

// Switches to the program's newest window, or starts it with its arguments and returns at once.
STATUS enum status fzta_launch(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len < 2) return fzta_usage_error(err, "launch");
    str name = buf_str(&args->items[0]);
    str program = buf_str(&args->items[1]);
    struct fzta_windows ws = {0};
    if (desktop_windows(false, &ws, err) != status_ok) {
        fzta_windows_drop(&ws);
        return status_failed;
    }
    struct buf fin = FZTA_BUF;
    struct buf at = FZTA_BUF;
#ifndef _WIN32
    // An installed program is only its name here (fzta_tool_path): its window is known by where PATH has it.
    if (!platform_path_is_absolute(program)) (void)fzta_which(program, &at);
#endif
    final_path(at.len > 0 ? buf_str(&at) : program, &fin);
    buf_drop(&at);
    str paths[] = {program, buf_str(&fin)};
    const struct fzta_window *w = fzta_window_for(&ws, name, paths, 2, desktop_describe);
    enum status st = status_ok;
    if (w != nullptr) {
        st = switch_to(w, name, err);
    } else {
        str dir = platform_path_is_absolute(program) ? platform_path_parent(program) : STR("");
        str *rest = fzta_strs_of(args);
        // An installed tool's program (tool:<name>) through the outsider door, its words typed, a ! before it; a
        // link, or a program by its path, is handed to the PC.
        bool tool = fzta_tool_program(program);
        if (tool) {
            struct error why;
            st = fzta_tool_start(program, &rest[2], args->len - 2, dir, &why);
            if (st != status_ok) fzta_detail(err, error_text(&why));
        } else {
            st = fzta_open_outside(program, &rest[2], args->len - 2, dir, err);
        }
        fzta_strs_free(rest, args->len);
        if (st != status_ok) {
            struct buf words = FZTA_BUF;
            buf_format(&words, "%.*s didn't start", (int)name.len, name.ptr);
            fzta_fail(err, buf_str(&words));
            buf_drop(&words);
        } else {
            buf_format(said, "%sstarted %.*s", tool ? "! " : "", (int)name.len, name.ptr);
        }
    }
    buf_drop(&fin);
    fzta_windows_drop(&ws);
    return st;
}

// Switches to an app from Windows' installed-apps list, or opens it by its AppUserModelID.
STATUS enum status fzta_installed_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len != 2) return fzta_usage_error(err, "installed-app");
    str name = buf_str(&args->items[0]);
    str app_id = buf_str(&args->items[1]);
    struct fzta_windows ws = {0};
    if (desktop_windows(true, &ws, err) != status_ok) {
        fzta_windows_drop(&ws);
        return status_failed;
    }
    const struct fzta_window *w = nullptr;
    for (size_t i = 0; i < ws.len && w == nullptr; i++) {
        if (str_eq(buf_str(&ws.items[i].app_id), app_id)) w = &ws.items[i];
    }
    struct buf exe = FZTA_BUF;
    desktop_app_program(app_id, &exe);
    if (w == nullptr && exe.len > 0) {
        str paths[] = {buf_str(&exe)};
        // Only the path: a title or description match is tried below, after it.
        for (size_t i = 0; i < ws.len && w == nullptr; i++) {
            if (ascii_same_fold(buf_str(&ws.items[i].program), paths[0])) w = &ws.items[i];
        }
    }
    if (w == nullptr) w = fzta_window_for(&ws, name, nullptr, 0, desktop_describe);
    enum status st = status_ok;
    if (w != nullptr) {
        st = switch_to(w, name, err);
    } else {
        struct buf target = FZTA_BUF;
        buf_format(&target, "%.*s.desktop", (int)app_id.len, app_id.ptr);
        st = fzta_open_outside(buf_str(&target), nullptr, 0, STR(""), err);
        if (st != status_ok) {
            struct buf words = FZTA_BUF;
            buf_format(&words, "%.*s didn't open", (int)name.len, name.ptr);
            fzta_fail(err, buf_str(&words));
            buf_drop(&words);
        } else {
            buf_format(said, "opened %.*s", (int)name.len, name.ptr);
        }
        buf_drop(&target);
    }
    buf_drop(&exe);
    fzta_windows_drop(&ws);
    return st;
}
