// A menu entry's action read as an argument list, with no shell (Go: args.go), and the words in
// it that name something: ${NAME}, tool:, tool-config:.
#include <platform/file.h>

#include "fzta.h"

STATUS enum status fzta_split_args(str line, struct fzt_strings *out, struct fzta_cause *err) {
    struct buf word = FZTA_BUF;
    bool in_word = false;
    char quote = 0;
    for (size_t i = 0; i < line.len; i++) {
        char r = line.ptr[i];
        if (quote != 0) {
            if (r == quote) {
                if (i + 1 < line.len && line.ptr[i + 1] == quote) {
                    buf_put_byte(&word, r);
                    i++;
                    continue;
                }
                quote = 0;
            } else {
                buf_put_byte(&word, r);
            }
            continue;
        }
        if (r == '\'' || r == '"') {
            quote = r;
            in_word = true;
        } else if (r == ' ' || r == '\t') {
            if (in_word) {
                fzt_strings_push(out, buf_str(&word));
                buf_clear(&word);
                in_word = false;
            }
        } else {
            buf_put_byte(&word, r);
            in_word = true;
        }
    }
    if (quote != 0) {
        buf_drop(&word);
        fzta_failf(err, "a %c quote is never closed", quote);
        return status_failed;
    }
    if (in_word) fzt_strings_push(out, buf_str(&word));
    buf_drop(&word);
    return status_ok;
}

void fzta_quote_arg(str text, struct buf *out) {
    bool plain = text.len > 0;
    for (size_t i = 0; plain && i < text.len; i++) {
        char ch = text.ptr[i];
        if (ch == ' ' || ch == '\t' || ch == '\'' || ch == '"') plain = false;
    }
    if (plain) {
        buf_put(out, text);
        return;
    }
    buf_put_byte(out, '\'');
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] == '\'') buf_put_byte(out, '\'');
        buf_put_byte(out, text.ptr[i]);
    }
    buf_put_byte(out, '\'');
}

void fzta_join_args(const struct fzt_strings *args, struct buf *out) {
    for (size_t i = 0; i < args->len; i++) {
        if (i > 0) buf_put_byte(out, ' ');
        fzta_quote_arg(buf_str(&args->items[i]), out);
    }
}

void fzta_expand_braces(str s, void (*lookup)(void *ctx, str name, struct buf *out), void *ctx,
                        struct buf *out) {
    for (;;) {
        size_t start = str_find(s, STR("${"));
        if (start == s.len) break;
        str after = str_slice(s, start, s.len - start);
        size_t end = str_find(after, STR("}"));
        if (end == after.len) break;
        buf_put(out, str_slice(s, 0, start));
        lookup(ctx, str_slice(s, start + 2, end - 2), out);
        s = str_slice(s, start + end + 1, s.len - start - end - 1);
    }
    buf_put(out, s);
}

struct env_lookup {
    struct buf missing;
};

// A variable's value when it is on the world's fixed list and set (kb c-world-strangers-enforced
// (3)); any other name is not set.
static void env_lookup(void *ctx, str name, struct buf *out) {
    struct env_lookup *l = ctx;
    for (int i = 0; i <= (int)platform_env_codex_home; i++) {
        enum platform_env_name n = (enum platform_env_name)i;
        if (!str_eq(platform_env_name_text(n), name)) continue;
        if (platform_env(n, out)) return;
        break;
    }
    if (l->missing.len > 0) buf_put(&l->missing, STR(", "));
    buf_put(&l->missing, name);
}

STATUS enum status fzta_expand_arg(str arg, struct buf *out, struct fzta_cause *err) {
    struct env_lookup l = {FZTA_BUF};
    struct buf expanded = FZTA_BUF;
    fzta_expand_braces(arg, env_lookup, &l, &expanded);
    if (l.missing.len > 0) {
        fzta_failf(err, "%.*s is not set", (int)l.missing.len, l.missing.ptr);
        buf_drop(&l.missing);
        buf_drop(&expanded);
        return status_failed;
    }
    buf_drop(&l.missing);
    str e = buf_str(&expanded);
    enum status st = status_ok;
    if (str_starts_with(e, STR("tool-config:"))) {
        st = fzta_tool_config_dir(str_slice(e, 12, e.len - 12), out, err);
    } else if (str_starts_with(e, STR("tool:"))) {
        str rest = str_slice(e, 5, e.len - 5);
        size_t slash = str_find(rest, STR("/"));
        str name = str_slice(rest, 0, slash);
        str file = slash < rest.len ? str_slice(rest, slash + 1, rest.len - slash - 1) : STR("");
        st = fzta_tool_path(name, file, out, err);
    } else {
        buf_put(out, e);
    }
    buf_drop(&expanded);
    return st;
}

STATUS enum status fzta_expand_args(const struct buf *args, size_t count, struct fzt_strings *out,
                                    struct fzta_cause *err) {
    for (size_t i = 0; i < count; i++) {
        str arg = buf_str(&args[i]);
        // A role is started by the world, as an action's program; it is never words handed to a
        // program or a built-in, which would put the world's own file in an outsider's hands.
        struct buf role = FZTA_BUF;
        bool is_role = str_starts_with(arg, STR("tool:")) && fzta_tool_role(str_slice(arg, 5, arg.len - 5), &role);
        if (is_role) {
            fzta_failf(err, "%.*s is a role of the world: the world starts it as an action's program, never as a "
                       "program's argument",
                       (int)arg.len, arg.ptr);
            buf_drop(&role);
            return status_failed;
        }
        buf_drop(&role);
        struct buf a = FZTA_BUF;
        if (fzta_expand_arg(arg, &a, err) != status_ok) {
            buf_drop(&a);
            return status_failed;
        }
        fzt_strings_push(out, buf_str(&a));
        buf_drop(&a);
    }
    return status_ok;
}
