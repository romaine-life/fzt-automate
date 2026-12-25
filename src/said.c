// What a failure says to the person at the screen, and the log it goes to whole (Go: said.go;
// the Rust's said.rs and frontend/failure.rs). The screen shows what failed in words of what the
// person was doing ("the menu didn't sync: can't reach the menu service"); what failed underneath
// goes whole to fzt-automate.log in the config folder, and the screen points there. The world's log
// of this app (kb world-owns-every-log), which is kept for good, gets what failed, where and how it
// exited, and nothing a program printed.
#include <stdarg.h>
#include "base/ascii.h"
#include <string.h>

#include <logline.h>
#include <platform/core.h>
#include <platform/file.h>
#include <platform/reactor.h>
#include <platform/system.h>

#include "fzta.h"

void fzta_cause_drop(struct fzta_cause *c) {
    for (size_t i = 0; i < c->len; i++) buf_drop(&c->links[i].text);
    if (c->cap > 0) ALLOC_DROP(alloc_heap(), c->links, c->cap);
    *c = (struct fzta_cause){0};
}

str fzta_cause_root(const struct fzta_cause *c) {
    return c->len > 0 ? buf_str(&c->links[0].text) : STR("");
}

bool fzta_cause_empty(const struct fzta_cause *c) {
    return c->len == 0;
}

static struct buf *cause_push(struct fzta_cause *c, enum fzta_link_kind kind) {
    if (c->len == c->cap) {
        size_t cap = c->cap == 0 ? 4 : c->cap * 2;
        c->links = c->cap == 0 ? ALLOC(alloc_heap(), struct fzta_link, cap)
                               : ALLOC_RESIZE(alloc_heap(), c->links, c->cap, cap);
        c->cap = cap;
    }
    struct fzta_link *l = &c->links[c->len++];
    l->kind = kind;
    buf_init(&l->text, alloc_heap());
    return &l->text;
}

void fzta_detail(struct fzta_cause *c, str text) {
    if (c->len != 0) fault("a detail under a cause that has one");
    buf_put(cause_push(c, fzta_link_detail), text);
}

void fzta_detailf(struct fzta_cause *c, const char *format, ...) {
    if (c->len != 0) fault("a detail under a cause that has one");
    va_list args;
    va_start(args, format);
    buf_vformat(cause_push(c, fzta_link_detail), format, args);
    va_end(args);
}

void fzta_exited(struct fzta_cause *c, const struct platform_exit_status *exit) {
    struct buf text = FZTA_BUF;
    fzta_exit_text(exit, &text);
    fzta_detail(c, buf_str(&text));
    buf_drop(&text);
    c->exited = true;
    c->exit = *exit;
}

void fzta_fail(struct fzta_cause *c, str said) {
    buf_put(cause_push(c, fzta_link_failure), said);
}

void fzta_failf(struct fzta_cause *c, const char *format, ...) {
    va_list args;
    va_start(args, format);
    buf_vformat(cause_push(c, fzta_link_failure), format, args);
    va_end(args);
}

void fzta_told(struct fzta_cause *c, str text) {
    buf_put(cause_push(c, fzta_link_told), text);
}

void fzta_menu_fail(struct fzta_cause *c, str said) {
    buf_put(cause_push(c, fzta_link_menu), said);
}

void fzta_cause_text(const struct fzta_cause *c, struct buf *out) {
    for (size_t i = c->len; i > 0; i--) {
        if (i != c->len) buf_put(out, STR(": "));
        buf_put(out, buf_str(&c->links[i - 1].text));
    }
}

str fzta_status_text(uint16_t status) {
    switch (status) {
    case 200: return STR("OK");
    case 201: return STR("Created");
    case 204: return STR("No Content");
    case 301: return STR("Moved Permanently");
    case 302: return STR("Found");
    case 304: return STR("Not Modified");
    case 307: return STR("Temporary Redirect");
    case 308: return STR("Permanent Redirect");
    case 400: return STR("Bad Request");
    case 401: return STR("Unauthorized");
    case 403: return STR("Forbidden");
    case 404: return STR("Not Found");
    case 405: return STR("Method Not Allowed");
    case 408: return STR("Request Timeout");
    case 409: return STR("Conflict");
    case 410: return STR("Gone");
    case 413: return STR("Request Entity Too Large");
    case 415: return STR("Unsupported Media Type");
    case 422: return STR("Unprocessable Entity");
    case 429: return STR("Too Many Requests");
    case 500: return STR("Internal Server Error");
    case 501: return STR("Not Implemented");
    case 502: return STR("Bad Gateway");
    case 503: return STR("Service Unavailable");
    case 504: return STR("Gateway Timeout");
    default: return STR("");
    }
}

void fzta_ran_failed(struct fzta_cause *c, str program, str err, str output) {
    str text = ascii_trim_space(output);
    if (text.len == 0) {
        fzta_detailf(c, "%.*s: %.*s", (int)program.len, program.ptr, (int)err.len, err.ptr);
    } else {
        fzta_detailf(c, "%.*s: %.*s: %.*s", (int)program.len, program.ptr, (int)err.len, err.ptr, (int)text.len,
                     text.ptr);
    }
}

void fzta_answered(struct fzta_cause *c, str service, uint16_t status, str body) {
    str t = fzta_status_text(status);
    struct buf cause = FZTA_BUF;
    buf_format(&cause, "HTTP %u %.*s", (unsigned)status, (int)t.len, t.ptr);
    str text = ascii_trim_space(body);
    if (text.len > 0) buf_format(&cause, ": %.*s", (int)text.len, text.ptr);
    fzta_detail(c, buf_str(&cause));
    buf_drop(&cause);
    int n = (int)service.len;
    const char *s = service.ptr;
    if (status == 401 || status == 403) fzta_failf(c, "%.*s refused this PC's sign-in", n, s);
    else if (status == 404) fzta_failf(c, "%.*s doesn't have it", n, s);
    else if (status == 429) fzta_failf(c, "%.*s is busy; try again in a minute", n, s);
    else if (status >= 500) fzta_failf(c, "%.*s is down or restarting; try again in a minute", n, s);
    else fzta_failf(c, "%.*s turned the request down", n, s);
}

// What kind of sign-in failure auth-client's error is, in words, or empty.
static str sign_in_kind(const struct authclient_error *e) {
    if (!e->auth) return STR("");
    str kind = authclient_error_kind(e);
    if (str_eq(kind, STR("unreachable")) || str_eq(kind, STR("timeout"))) {
        return STR(": the sign-in service didn't answer");
    }
    if (str_eq(kind, STR("refused"))) return STR(": the sign-in service turned this PC down");
    if (str_eq(kind, STR("key"))) return STR(": this PC's key is locked or missing");
    if (str_eq(kind, STR("unregistered"))) return STR(": this PC isn't enrolled");
    return STR("");
}

void fzta_sign_in_failed(struct fzta_cause *c, str service, const struct authclient_error *e) {
    fzta_detail(c, authclient_error_text(e));
    str kind = sign_in_kind(e);
    fzta_failf(c, "this PC couldn't sign in to %.*s%.*s", (int)service.len, service.ptr, (int)kind.len, kind.ptr);
}

void fzta_log_pointer(struct buf *out) {
    buf_put(out, STR(" (more in " FZTA_FAILURE_LOG_NAME ")"));
}

static bool is_said(const struct fzta_link *l) {
    return l->kind == fzta_link_failure || l->kind == fzta_link_told;
}

void fzta_on_screen(const struct fzta_cause *c, struct buf *out) {
    size_t start = out->len;
    size_t last_at = 0;
    size_t last_len = 0;
    bool any = false;
    bool dropped = false;
    for (size_t i = c->len; i > 0; i--) {
        const struct fzta_link *l = &c->links[i - 1];
        if (!is_said(l)) continue;
        str said = buf_str(&l->text);
        if (said.len > 0 && !(any && str_eq(str_slice(buf_str(out), last_at, last_len), said))) {
            if (any) buf_put(out, STR(": "));
            last_at = out->len;
            last_len = said.len;
            buf_put(out, said);
            any = true;
        }
        if (l->kind == fzta_link_told) {
            dropped = false;
            break;
        }
        dropped = i > 1 && !is_said(&c->links[i - 2]);
    }
    if (!any) {
        out->len = start;
        buf_put(out, STR("something failed"));
        dropped = true;
    }
    if (dropped) fzta_log_pointer(out);
}

bool fzta_has_failure(const struct fzta_cause *c) {
    for (size_t i = 0; i < c->len; i++) {
        if (is_said(&c->links[i])) return true;
    }
    return false;
}

void fzta_said_or(struct fzta_cause *c, str otherwise) {
    if (!fzta_has_failure(c)) fzta_fail(c, otherwise);
}

void fzta_masked(str text, size_t n, struct buf *out) {
    struct buf red = FZTA_BUF;
    logline_redact(text, &red);
    if (red.len > n) {
        size_t cut = n;
        // Back to a character's start, as Rust's is_char_boundary.
        while (cut > 0 && ((unsigned char)red.ptr[cut] & 0xC0) == 0x80) cut--;
        buf_put(out, (str){red.ptr, cut});
        buf_put(out, STR(" [truncated]"));
    } else {
        buf_put(out, buf_str(&red));
    }
    buf_drop(&red);
}

static void open_kept_log(struct logline_logger *log) {
    struct buf path = FZTA_BUF;
    platform_app_log_path(STR("fzt-automate"), &path);
    logline_logger_open(log, buf_str(&path));
    buf_drop(&path);
}

static void open_log(str dir, struct logline_logger *log) {
    struct buf folder = FZTA_BUF;
    if (dir.len == 0) fzta_config_dir(&folder);
    else buf_put(&folder, dir);
    struct buf path = FZTA_BUF;
    platform_path_join(&path, buf_str(&folder), STR(FZTA_FAILURE_LOG_NAME));
    logline_logger_open(log, buf_str(&path));
    buf_drop(&path);
    buf_drop(&folder);
}

str fzta_line_command(str line) {
    line = ascii_trim_space(line);
    size_t end = 0;
    while (end < line.len && !ascii_is_space(line.ptr[end])) end++;
    return str_slice(line, 0, end);
}

void fzta_log_failure(str dir, str name, str cwd, const struct fzta_cause *c, struct buf *screen) {
    fzta_log_line_failure(dir, name, name, cwd, c, screen);
}

void fzta_log_line_failure(str dir, str name, str line, str cwd, const struct fzta_cause *c, struct buf *screen) {
    struct buf here = FZTA_BUF;
    if (cwd.len == 0) {
        struct error err;
        if (platform_current_dir(&here, &err) != status_ok) buf_clear(&here);
    } else {
        buf_put(&here, cwd);
    }
    struct buf whole = FZTA_BUF;
    fzta_cause_text(c, &whole);
    struct buf m_name = FZTA_BUF;
    struct buf m_line = FZTA_BUF;
    struct buf m_exit = FZTA_BUF;
    struct buf m_cwd = FZTA_BUF;
    struct buf m_full = FZTA_BUF;
    fzta_masked(name, (size_t)16 * 1024, &m_name);
    fzta_masked(line, (size_t)16 * 1024, &m_line);
    if (c->exited && c->exit.kind == platform_exit_code) buf_format(&m_exit, "%d", (int)c->exit.code);
    else if (c->exited) buf_put(&m_exit, STR("killed"));
    fzta_masked(buf_str(&here), (size_t)16 * 1024, &m_cwd);
    fzta_masked(buf_str(&whole), (size_t)64 * 1024, &m_full);
    struct logline_logger log = {0};
    open_kept_log(&log);
    const struct logline_field kept[] = {
        {STR("name"), buf_str(&m_name)},
        {STR("directory"), buf_str(&m_cwd)},
        {STR("exit"), buf_str(&m_exit)},
    };
    logline_error(&log, STR("command failed"), kept, c->exited ? 3 : 2);
    logline_close(&log);
    open_log(dir, &log);
    const struct logline_field fields[] = {
        {STR("name"), buf_str(&m_line)},
        {STR("directory"), buf_str(&m_cwd)},
        {STR("error"), buf_str(&m_full)},
    };
    logline_error(&log, STR("command failed"), fields, 3);
    logline_close(&log);
    buf_drop(&m_full);
    buf_drop(&m_cwd);
    buf_drop(&m_exit);
    buf_drop(&m_line);
    buf_drop(&m_name);
    buf_drop(&whole);
    buf_drop(&here);
    fzta_on_screen(c, screen);
}

void fzta_log_warn(str dir, str msg, str field, str value) {
    struct logline_logger log = {0};
    open_kept_log(&log);
    logline_warn(&log, msg, nullptr, 0);
    logline_close(&log);
    open_log(dir, &log);
    const struct logline_field fields[] = {{field, value}};
    logline_warn(&log, msg, fields, 1);
    logline_close(&log);
}

struct fzta_picked fzta_picked_row(const struct fzt_item *item, bool typed) {
    struct fzta_picked p = {.row = FZTA_BUF, .ran = FZTA_BUF, .typed = typed, .tab = FZTA_BUF, .runs = FZTA_BUF};
    buf_put(&p.row, buf_str(&item->path));
    struct buf line = FZTA_BUF;
    if (fzta_classify(item, STR(""), false, &line) == fzta_pick_url) buf_put(&p.ran, STR("url"));
    else buf_put(&p.ran, item->path.len > 0 ? buf_str(&line) : fzta_line_command(buf_str(&line)));
    buf_drop(&line);
    return p;
}

struct fzta_picked fzta_picked_command(str name) {
    struct fzta_picked p = {.row = FZTA_BUF, .ran = FZTA_BUF, .tab = FZTA_BUF, .runs = FZTA_BUF};
    buf_format(&p.row, ":%.*s", (int)name.len, name.ptr);
    return p;
}

void fzta_picked_drop(struct fzta_picked *p) {
    buf_drop(&p->row);
    buf_drop(&p->ran);
    buf_drop(&p->tab);
    buf_drop(&p->runs);
}

void fzta_log_pick(struct fzta_picked *p, str ended, const struct fzta_cause *failed) {
    struct buf code = FZTA_BUF;
    if (failed != nullptr && failed->exited && failed->exit.kind == platform_exit_code) {
        buf_format(&code, "%d", (int)failed->exit.code);
    }
    const struct platform_log_field fields[] = {
        {STR("row"), buf_str(&p->row), p->row.len > 0},
        {STR("ran"), buf_str(&p->ran), p->ran.len > 0},
        {STR("typed"), STR("yes"), p->typed},
        {STR("tab"), buf_str(&p->tab), p->tab.len > 0},
        {STR("runs"), buf_str(&p->runs), p->runs.len > 0},
        {STR("ended"), ended, ended.len > 0},
        {STR("exit"), buf_str(&code), code.len > 0},
    };
    platform_log_fields(logline_level_info, STR("a menu row was picked"), fields, sizeof fields / sizeof fields[0]);
    buf_drop(&code);
    fzta_picked_drop(p);
}

// --- The menu frontend's words (frontend/failure.rs) ---------------------------------------------

void fzta_menu_said(const struct fzta_cause *c, str otherwise, struct buf *out) {
    size_t last_at = 0;
    size_t last_len = 0;
    bool any = false;
    for (size_t i = c->len; i > 0; i--) {
        const struct fzta_link *l = &c->links[i - 1];
        if (l->kind != fzta_link_menu) continue;
        str said = buf_str(&l->text);
        if (said.len == 0 || (any && str_eq(str_slice(buf_str(out), last_at, last_len), said))) continue;
        if (any) buf_put(out, STR(": "));
        last_at = out->len;
        last_len = said.len;
        buf_put(out, said);
        any = true;
    }
    if (!any) buf_put(out, otherwise);
}

void fzta_menu_report(str what, const struct fzta_cause *c, struct buf *out) {
    struct buf otherwise = FZTA_BUF;
    buf_format(&otherwise, "%.*s failed", (int)what.len, what.ptr);
    fzta_menu_said(c, buf_str(&otherwise), out);
    buf_drop(&otherwise);
}
