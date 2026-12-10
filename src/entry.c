// fzt-automate's command line (Go: entry.go; the Rust's lib.rs, entry.rs and menu.rs's options):
// the menu's sync, its version, its help, and a built-in by name. The menu itself, the popup and
// the resident come with the port's next chunk (ORD-412); until then they say so.
#include <buildinfo.h>
#include <language.h>
#include <platform.h>

#include "fzta.h"

void fzta_print(str text) {
    struct error ignored;
    (void)platform_stdout_write(text, &ignored);
}

void fzta_eprint(str text) {
    struct error ignored;
    (void)platform_stderr_write(text, &ignored);
}

void fzta_config_dir(struct buf *out) {
    platform_fzt_config_dir(out);
}

str fzta_version(void) {
    str tag = buildinfo_tag();
    return tag.len == 0 ? STR("dev") : tag;
}

void fzta_command_name(str arg0, struct buf *out) {
    size_t start = 0;
    for (size_t i = 0; i < arg0.len; i++) {
        if (arg0.ptr[i] == '/' || arg0.ptr[i] == '\\') start = i + 1;
    }
    struct buf name = FZTA_BUF;
    buf_put(&name, str_slice(arg0, start, arg0.len - start));
    for (size_t i = 0; i < name.len; i++) {
        if (name.ptr[i] >= 'A' && name.ptr[i] <= 'Z') name.ptr[i] = (char)(name.ptr[i] - 'A' + 'a');
    }
    str n = buf_str(&name);
    if (str_ends_with(n, STR(".exe"))) n.len -= 4;
    buf_put(out, n);
    buf_drop(&name);
}

// The menu's options from its arguments (menu.rs's MenuOptions and parse_menu_args).
struct menu_options {
    str title;
    str header;
    str tab;
    str client;
    str open;
    bool sync_only;
    bool popup;
    bool run_all;
    bool version;
};

static struct menu_options parse_menu_args(const str *args, size_t count) {
    struct menu_options o = {.title = STR("What would you like to do?"), .header = STR("Name\tDescription")};
    for (size_t i = 0; i < count; i++) {
        str a = args[i];
        if (str_eq(a, STR("--title")) || str_eq(a, STR("--header")) || str_eq(a, STR("--tab")) ||
            str_eq(a, STR("--window")) || str_eq(a, STR("--client")) || str_eq(a, STR("--open"))) {
            if (i + 1 < count) {
                str v = args[i + 1];
                if (str_eq(a, STR("--title"))) o.title = v;
                else if (str_eq(a, STR("--header"))) o.header = v;
                else if (str_eq(a, STR("--tab")) || str_eq(a, STR("--window"))) o.tab = v;
                else if (str_eq(a, STR("--client"))) o.client = v;
                else o.open = v;
                i++;
            }
        } else if (str_eq(a, STR("--sync"))) {
            o.sync_only = true;
        } else if (str_eq(a, STR("--popup"))) {
            o.popup = true;
        } else if (str_eq(a, STR("--run"))) {
            o.run_all = true;
        } else if (str_eq(a, STR("--version"))) {
            o.version = true;
        }
    }
    return o;
}

// What isn't ported yet says so, logged as a failure is.
static int not_ported(str dir, str what) {
    struct fzta_cause c = {0};
    fzta_failf(&c, "%.*s isn't ported to C yet (ORD-412)", (int)what.len, what.ptr);
    struct buf screen = FZTA_BUF;
    fzta_log_failure(dir, STR("menu"), STR(""), &c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
    fzta_cause_drop(&c);
    return 1;
}

int fzta_entry_run(const str *args, size_t count) {
    if (count > 0) {
        if (str_eq(args[0], STR("--serve"))) return not_ported(STR(""), STR("the resident (--serve)"));
        const struct fzta_builtin *b = fzta_builtin_find(args[0]);
        if (b != nullptr) return fzta_run_subcommand(b, &args[1], count - 1);
        if (str_eq(args[0], STR("--help")) || str_eq(args[0], STR("-h"))) {
            struct buf text = FZTA_BUF;
            buf_put(&text, STR("fzt-automate: the at menu. Its built-in commands:\n\n"));
            fzta_builtin_list(&text);
            fzta_print(buf_str(&text));
            buf_drop(&text);
            return 0;
        }
    }
    struct menu_options o = parse_menu_args(args, count);
    if (o.version) {
        struct buf line = FZTA_BUF;
        buf_format(&line, "%.*s\n", (int)fzta_version().len, fzta_version().ptr);
        fzta_print(buf_str(&line));
        buf_drop(&line);
        return 0;
    }
    struct buf cfg = FZTA_BUF;
    fzta_config_dir(&cfg);
    struct error why;
    if (platform_dir_create_all(buf_str(&cfg), &why) != status_ok) {
        struct fzta_cause c = {0};
        fzta_detail(&c, error_text(&why));
        fzta_failf(&c, "the at menu couldn't make its folder %.*s", (int)cfg.len, cfg.ptr);
        struct buf screen = FZTA_BUF;
        fzta_on_screen(&c, &screen);
        buf_put_byte(&screen, '\n');
        fzta_eprint(buf_str(&screen));
        buf_drop(&screen);
        fzta_cause_drop(&c);
        buf_drop(&cfg);
        return 1;
    }
    int code = 0;
    if (o.sync_only) {
        struct fzta_cause c = {0};
        size_t n = 0;
        int64_t version = 0;
        struct buf text = FZTA_BUF;
        if (fzta_sync_menu(buf_str(&cfg), &n, &version, &c) != status_ok) {
            fzta_fail(&c, STR("the menu didn't sync"));
            fzta_log_failure(buf_str(&cfg), STR("menu sync"), STR(""), &c, &text);
            buf_put_byte(&text, '\n');
            fzta_eprint(buf_str(&text));
            code = 1;
        } else {
            buf_format(&text, "synced the menu: %zu entries\n", n);
            fzta_print(buf_str(&text));
        }
        buf_drop(&text);
        fzta_cause_drop(&c);
    } else if (o.popup) {
        code = not_ported(buf_str(&cfg), STR("the popup menu (--popup)"));
    } else {
        code = not_ported(buf_str(&cfg), STR("the menu in a terminal"));
    }
    buf_drop(&cfg);
    return code;
}

// The role's own file, to start itself by (lib.rs's as_role): checked once at the start, as the
// Rust kept it for the menu's takeovers.
static bool as_role(void) {
    struct buf exe = FZTA_BUF;
    struct buf file = FZTA_BUF;
    struct error why;
    enum status st = platform_current_exe(&exe, &why);
    if (st == status_ok) st = lang_self_command(STR(FZTA_ROLE), buf_str(&exe), &file, &why);
    buf_drop(&file);
    buf_drop(&exe);
    if (st == status_ok) return true;
    struct fzta_cause c = {0};
    fzta_detailf(&c, "starting " FZTA_ROLE ": %.*s", (int)error_text(&why).len, error_text(&why).ptr);
    fzta_fail(&c, STR("fzt-automate can't find this build's ix to start itself by"));
    struct buf screen = FZTA_BUF;
    fzta_log_failure(STR(""), STR(FZTA_ROLE), STR(""), &c, &screen);
    buf_put_byte(&screen, '\n');
    fzta_eprint(buf_str(&screen));
    buf_drop(&screen);
    fzta_cause_drop(&c);
    return false;
}

int fzta_run(const str *args, size_t count) {
    if (!as_role()) return 1;
    return fzta_entry_run(args, count);
}

int fzta_run_as(str name, const str *args, size_t count) {
    if (!as_role()) return 1;
    struct buf command = FZTA_BUF;
    fzta_command_name(name, &command);
    const struct fzta_builtin *b = fzta_builtin_bare(buf_str(&command));
    buf_drop(&command);
    if (b != nullptr) return fzta_run_subcommand(b, args, count);
    struct buf line = FZTA_BUF;
    buf_format(&line, "fzt-automate: %.*s is not one of its commands\n", (int)name.len, name.ptr);
    fzta_eprint(buf_str(&line));
    buf_drop(&line);
    return 2;
}

int fzta_main_argv(const str *argv, size_t count) {
    if (count > 0) {
        struct buf command = FZTA_BUF;
        fzta_command_name(argv[0], &command);
        const struct fzta_builtin *b = fzta_builtin_bare(buf_str(&command));
        buf_drop(&command);
        if (b != nullptr) return fzta_run_subcommand(b, &argv[1], count - 1);
        return fzta_entry_run(&argv[1], count - 1);
    }
    return fzta_entry_run(argv, 0);
}
