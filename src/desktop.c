// The desktop's built-ins (the Rust's builtin_desktop.rs and desktop.rs, Go's
// builtin_desktop.go): open windows, Start-menu programs, and switching to or starting a program.
//
// The Rust read the desktop through Win32 and the shell's COM interfaces (the taskbar's windows,
// their programs and AppUserModelIDs, SetForegroundWindow, the Start menu's AppsFolder): OS calls
// only ix/platform may make, and it has no door for them. So the windows and programs folders and
// focus fail clearly, naming ORD-166, and launch and installed-app no longer switch to a window
// already open: each starts or opens its program, past the fence, as the Rust did when none was.
#include "fzta.h"

STATUS static enum status waits_on_a_door(struct fzta_cause *err, const char *what) {
    fzta_failf(err, "%s through Windows' own calls, which wait on a door in ix/platform (ORD-166)", what);
    return status_failed;
}

STATUS enum status fzta_window_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    (void)out;
    return waits_on_a_door(err, "the desktop's open windows are listed");
}

STATUS enum status fzta_focus(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                              struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    if (args->len != 1) return fzta_usage_error(err, "focus");
    return waits_on_a_door(err, "a window is switched to");
}

STATUS enum status fzta_program_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                     struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    (void)out;
    return waits_on_a_door(err, "the Start menu's programs are listed");
}

// Starts a program with its arguments, in its own folder when it is a path, and returns at once.
STATUS enum status fzta_launch(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len < 2) return fzta_usage_error(err, "launch");
    str name = buf_str(&args->items[0]);
    str program = buf_str(&args->items[1]);
    str dir = platform_path_is_absolute(program) ? platform_path_parent(program) : STR("");
    str *rest = fzta_strs_of(args);
    enum status st = fzta_open_outside(program, &rest[2], args->len - 2, dir, err);
    fzta_strs_free(rest, args->len);
    if (st != status_ok) {
        fzta_failf(err, "%.*s didn't start", (int)name.len, name.ptr);
    } else {
        buf_format(said, "started %.*s", (int)name.len, name.ptr);
    }
    return st;
}

// Opens an app from Windows' installed-apps list by its AppUserModelID.
STATUS enum status fzta_installed_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    if (args->len != 2) return fzta_usage_error(err, "installed-app");
    str name = buf_str(&args->items[0]);
    str app_id = buf_str(&args->items[1]);
    struct buf target = FZTA_BUF;
    buf_format(&target, "shell:AppsFolder\\%.*s", (int)app_id.len, app_id.ptr);
    enum status st = fzta_open_outside(buf_str(&target), nullptr, 0, STR(""), err);
    if (st != status_ok) {
        fzta_failf(err, "%.*s didn't open", (int)name.len, name.ptr);
    } else {
        buf_format(said, "opened %.*s", (int)name.len, name.ptr);
    }
    buf_drop(&target);
    return st;
}
