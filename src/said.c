// What a failure says to the person at the screen, and the log it goes to whole (Go: said.go;
// the Rust's said.rs and frontend/failure.rs). The screen shows what failed in words of what the
// person was doing ("the menu didn't sync: can't reach the menu service"); what failed underneath
// goes whole to fzt-automate.log in the config folder, and the screen points there.
#include <stdarg.h>
#include <string.h>

#include <logline.h>
#include <platform.h>

#include "fzta.h"

void fzta_cause_drop(struct fzta_cause *c) {
    for (size_t i = 0; i < c->len; i++) buf_drop(&c->links[i].text);
    if (c->cap > 0) ALLOC_DROP(alloc_heap(), c->links, c->cap);
    *c = (struct fzta_cause){0};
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

static bool is_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
}

// s without Unicode's ASCII white space at either end, as Rust's str::trim leaves a text a
// program printed.
static str trim_space(str s) {
    while (s.len > 0 && is_space(s.ptr[0])) s = str_slice(s, 1, s.len - 1);
    while (s.len > 0 && is_space(s.ptr[s.len - 1])) s.len--;
    return s;
}

void fzta_ran_failed(struct fzta_cause *c, str program, str err, str output) {
    str text = trim_space(output);
    if (text.len == 0) {
        fzta_detailf(c, "%.*s: %.*s", (int)program.len, program.ptr, (int)err.len, err.ptr);
    } else {
        fzta_detailf(c, "%.*s: %.*s: %.*s", (int)program.len, program.ptr, (int)err.len, err.ptr, (int)text.len,
                     text.ptr);
    }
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

void fzta_log_failure(str dir, str name, str cwd, const struct fzta_cause *c, struct buf *screen) {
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
    struct buf m_cwd = FZTA_BUF;
    struct buf m_full = FZTA_BUF;
    fzta_masked(name, (size_t)16 * 1024, &m_name);
    fzta_masked(buf_str(&here), (size_t)16 * 1024, &m_cwd);
    fzta_masked(buf_str(&whole), (size_t)64 * 1024, &m_full);
    struct logline_logger log = {0};
    open_log(dir, &log);
    const struct logline_field fields[] = {
        {STR("name"), buf_str(&m_name)},
        {STR("directory"), buf_str(&m_cwd)},
        {STR("error"), buf_str(&m_full)},
    };
    logline_error(&log, STR("command failed"), fields, 3);
    logline_close(&log);
    buf_drop(&m_full);
    buf_drop(&m_cwd);
    buf_drop(&m_name);
    buf_drop(&whole);
    buf_drop(&here);
    fzta_on_screen(c, screen);
}

void fzta_log_warn(str dir, str msg, str field, str value) {
    struct logline_logger log = {0};
    open_log(dir, &log);
    const struct logline_field fields[] = {{field, value}};
    logline_warn(&log, msg, fields, 1);
    logline_close(&log);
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
