// The roles of the build this process runs from (Go: roles.go). A menu action's tool:<name> that
// names one runs it from this build's own file with the role first. Which names are roles the
// launcher records once per process (lang_self_is_name), where the Rust read the build's
// roles.json.
#include <language.h>
#include <platform.h>

#include "fzta.h"

static bool ascii_eq_fold(str a, str b) {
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

bool fzta_tool_role(str reference, struct buf *role) {
    size_t slash = str_find(reference, STR("/"));
    str name = str_slice(reference, 0, slash);
    if (slash < reference.len) {
        str file = str_slice(reference, slash + 1, reference.len - slash - 1);
        // The file's extension, as Path::extension: after the last dot of the last component,
        // none for a dot-file.
        size_t dot = file.len;
        for (size_t i = file.len; i > 0; i--) {
            if (file.ptr[i - 1] == '.') {
                dot = i - 1;
                break;
            }
        }
        size_t base_at = 0;
        for (size_t i = file.len; i > 0; i--) {
            if (file.ptr[i - 1] == '/' || file.ptr[i - 1] == '\\') {
                base_at = i;
                break;
            }
        }
        bool has_ext = dot < file.len && dot > base_at;
        str ext = has_ext ? str_slice(file, dot + 1, file.len - dot - 1) : STR("");
        if (!ascii_eq_fold(ext, STR("exe")) || str_find(file, STR("/")) < file.len) {
            buf_clear(role);
            return false;
        }
        name = str_slice(file, 0, dot);
    }
    buf_clear(role);
    buf_put(role, name);
    return lang_self_is_name(name);
}

STATUS enum status fzta_role_words(str arg, struct fzt_strings *out, bool *is_role, struct fzta_cause *err) {
    *is_role = false;
    if (!str_starts_with(arg, STR("tool:"))) return status_ok;
    struct buf role = FZTA_BUF;
    if (!fzta_tool_role(str_slice(arg, 5, arg.len - 5), &role)) {
        buf_drop(&role);
        return status_ok;
    }
    struct buf exe = FZTA_BUF;
    struct buf file = FZTA_BUF;
    struct error why;
    enum status st = platform_current_exe(&exe, &why);
    if (st == status_ok) st = lang_self_command(buf_str(&role), buf_str(&exe), &file, &why);
    if (st != status_ok) {
        fzta_detailf(err, "starting %.*s: %.*s", (int)role.len, role.ptr, (int)error_text(&why).len,
                     error_text(&why).ptr);
    } else {
        fzt_strings_push(out, buf_str(&file));
        fzt_strings_push(out, buf_str(&role));
        *is_role = true;
    }
    buf_drop(&file);
    buf_drop(&exe);
    buf_drop(&role);
    return st;
}

static str trim_blanks_start(str s) {
    while (s.len > 0 && (s.ptr[0] == ' ' || s.ptr[0] == '\t')) s = str_slice(s, 1, s.len - 1);
    return s;
}

static size_t find_blank(str s) {
    for (size_t i = 0; i < s.len; i++) {
        if (s.ptr[i] == ' ' || s.ptr[i] == '\t') return i;
    }
    return s.len;
}

void fzta_first_argument(str command_line, struct buf *out) {
    str rest = trim_blanks_start(command_line);
    if (rest.len > 0 && rest.ptr[0] == '"') {
        str after = str_slice(rest, 1, rest.len - 1);
        size_t q = str_find(after, STR("\""));
        if (q == after.len) return;
        rest = str_slice(after, q + 1, after.len - q - 1);
    } else {
        size_t i = find_blank(rest);
        if (i == rest.len) return;
        rest = str_slice(rest, i, rest.len - i);
    }
    rest = trim_blanks_start(rest);
    rest.len = find_blank(rest);
    while (rest.len > 0 && rest.ptr[0] == '"') rest = str_slice(rest, 1, rest.len - 1);
    while (rest.len > 0 && rest.ptr[rest.len - 1] == '"') rest.len--;
    buf_put(out, rest);
}
