// An action line resolved to what runs (Go: run.go; the Rust's run.rs): a built-in, or a program
// started directly. The Rust's third kind, an at command not yet moved off PowerShell (a .ps1 on
// AT_SCRIPTS, run through pwsh -Command), goes with the shell (ORD-412): no line resolves as a
// script, and one that names such a command is a program not on PATH, and says so.
#include <platform/reactor.h>

#include "fzta.h"

void fzta_step_drop(struct fzta_step *s) {
    fzt_strings_drop(&s->args);
    buf_drop(&s->dir);
    buf_drop(&s->app);
    *s = (struct fzta_step){0};
}

// Whether arg names a role of this build (tool:<role>), which the world starts by the role call.
static bool names_role(str arg) {
    if (!str_starts_with(arg, STR("tool:"))) return false;
    struct buf role = FZTA_BUF;
    bool is = fzta_tool_role(str_slice(arg, 5, arg.len - 5), &role);
    buf_drop(&role);
    return is;
}

STATUS enum status fzta_resolve(str line, struct fzta_step *out, struct fzta_cause *err) {
    *out = (struct fzta_step){.dir = FZTA_BUF, .app = FZTA_BUF};
    struct fzt_strings args = {0};
    if (fzta_split_args(line, &args, err) != status_ok) {
        fzt_strings_drop(&args);
        return status_failed;
    }
    size_t first = 0;
    bool is_app = false;
    if (args.len > 0 && str_starts_with(buf_str(&args.items[0]), STR(FZTA_SYSTEM_PREFIX))) {
        str a = buf_str(&args.items[0]);
        buf_put(&out->app, str_slice(a, sizeof FZTA_SYSTEM_PREFIX - 1, a.len - (sizeof FZTA_SYSTEM_PREFIX - 1)));
        is_app = true;
        first = 1;
    }
    enum status st = status_ok;
    if (first == args.len) {
        fzta_failf(err, "the entry has no action");
        st = status_failed;
    } else {
        str name = buf_str(&args.items[first]);
        const struct fzta_builtin *b = fzta_builtin_find(name);
        if (b != nullptr) {
            if (is_app) {
                fzta_failf(err, "the %.*s app runs %.*s, a built-in; a system app runs a program", (int)out->app.len,
                           out->app.ptr, (int)name.len, name.ptr);
                st = status_failed;
            } else {
                out->kind = fzta_step_builtin;
                out->b = b;
                st = fzta_expand_args(&args.items[first + 1], args.len - first - 1, &out->args, err);
            }
        } else {
            out->kind = fzta_step_program;
            out->role = names_role(name);
            size_t from = first;
            if (out->role) {
                // The program word alone becomes the role call's words, which the world runs in a pane.
                bool is_role = false;
                st = fzta_role_words(name, &out->args, &is_role, err);
                from++;
            }
            if (st == status_ok) st = fzta_expand_args(&args.items[from], args.len - from, &out->args, err);
        }
    }
    fzt_strings_drop(&args);
    if (st != status_ok) fzta_step_drop(out);
    return st;
}

void fzta_step_label(const struct fzta_step *s, struct buf *out) {
    if (s->app.len > 0) {
        buf_put(out, buf_str(&s->app));
        return;
    }
    if (s->kind == fzta_step_builtin) {
        if (s->b != nullptr) buf_put(out, str_from(s->b->name));
        return;
    }
    if (s->args.len == 0) {
        buf_put(out, STR("it"));
        return;
    }
    str dir;
    str file;
    fzt_path_split(buf_str(&s->args.items[0]), fzt_is_windows(), &dir, &file);
    (void)dir;
    if (str_ends_with(file, STR(".exe"))) file.len -= 4;
    buf_put(out, file);
}

STATUS enum status fzta_program_path(str name, struct buf *out, struct fzta_cause *err) {
    if (fzta_which(name, out)) return status_ok;
    fzta_failf(err, "%.*s isn't installed here (not on PATH)", (int)name.len, name.ptr);
    return status_failed;
}

void fzta_exit_text(const struct platform_exit_status *exit, struct buf *out) {
    if (exit->kind == platform_exit_code) {
        buf_format(out, "exit status %d", (int)exit->code);
    } else {
        buf_put(out, STR("signal: killed"));
    }
}

str *fzta_strs_of(const struct fzt_strings *list) {
    if (list->len == 0) return nullptr;
    str *out = ALLOC(alloc_heap(), str, list->len);
    for (size_t i = 0; i < list->len; i++) out[i] = buf_str(&list->items[i]);
    return out;
}

void fzta_strs_free(str *strs, size_t count) {
    if (strs != nullptr) ALLOC_DROP(alloc_heap(), strs, count);
}
