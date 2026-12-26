// The small built-ins (the Rust's builtin_misc.rs, Go's builtin_apps.go, builtin_reboot.go and
// builtin_fnlock.go): restart-fzt-picker, explore, ollama-running, reboot and fnlock.
//
// What waits on a door: stopping fzt-picker finds its processes by name, which the world doesn't
// do; and Fn lock is set through Windows' HID calls, which only ix/platform may make. Each fails clearly and
// names ORD-166.
#include "fzta.h"

STATUS enum status fzta_restart_fzt_picker(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                           const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)said;
    if (args->len > 0) return fzta_usage_error(err, "restart-fzt-picker");
    struct buf path = FZTA_BUF;
    enum status st = fzta_tool_path(STR("fzt-picker"), STR(""), &path, err);
    buf_drop(&path);
    if (st != status_ok) return st;
    fzta_failf(err, "fzt-picker can't be stopped: the world finds a process by its role, never by its name, and "
                    "fzt-picker is no role (ORD-166)");
    return status_failed;
}

void fzta_no_tab_folder(struct fzta_cause *err) {
    fzta_failf(err, "the tab you're on hasn't said which folder it's in");
}

STATUS enum status fzta_explore(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)args;
    (void)said;
#ifdef _WIN32
    struct buf dir = FZTA_BUF;
    enum status st = fzta_pick_folder(ctx->dir, &dir, err);
    if (st == status_ok && dir.len > 0) st = fzta_open_url(buf_str(&dir), err);
    buf_drop(&dir);
    return st;
#else
    if (ctx->dir.len == 0) {
        fzta_no_tab_folder(err);
        return status_failed;
    }
    return fzta_open_outside(ctx->dir, nullptr, 0, STR(""), err);
#endif
}

// ollama ps, run through the outsider door at fzta_ollama_rows, one of c-checker's outsider_sites:
// a row for each model running, picking one stops it.
STATUS enum status fzta_ollama_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err) {
    (void)ctx;
    (void)args;
    const str ps[] = {STR("ps")};
    struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_started started = {0};
    struct platform_spawn spawn = {
        .run = platform_run_outsider,
        .outsider = STR("ollama"),
        .args = ps,
        .arg_count = 1,
        .hidden = true,
    };
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    enum status st = platform_process_start(1, &spawn, q, &started, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
    } else {
        fzta_gather(q, &started, &ran);
        if (!fzta_exited_well(&ran.exit)) {
            fzta_exited(err, &ran.exit);
            st = status_failed;
        }
    }
    platform_queue_unref(q);
    if (st != status_ok) {
        fzta_fail(err, STR("ollama couldn't list its running models"));
    } else {
        fzta_ollama_rows_of(buf_str(&ran.output), out);
    }
    buf_drop(&ran.output);
    return st;
}

void fzta_ollama_rows_of(str text, struct fzta_rows *out) {
    text = fzt_trim_space(text);
    bool header = true;
    while (text.len > 0 || header) {
        size_t nl = str_find(text, STR("\n"));
        str line = str_slice(text, 0, nl);
        text = nl < text.len ? str_slice(text, nl + 1, text.len - nl - 1) : (str){nullptr, 0};
        if (header) {
            header = false;
            continue;
        }
        struct fzt_strings fields = {0};
        fzt_fields(line, &fields);
        if (fields.len > 0) {
            struct fzt_strings words = {0};
            fzt_strings_push(&words, STR("ollama"));
            fzt_strings_push(&words, STR("stop"));
            fzt_strings_push(&words, buf_str(&fields.items[0]));
            struct buf action = FZTA_BUF;
            fzta_join_args(&words, &action);
            fzta_rows_push(out, buf_str(&fields.items[0]), STR("stop it"), buf_str(&action));
            buf_drop(&action);
            fzt_strings_drop(&words);
        }
        fzt_strings_drop(&fields);
    }
    if (out->len == 0) fzta_rows_push(out, STR("no models running"), STR(""), STR(""));
}

STATUS enum status fzta_reboot_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err) {
    (void)ctx;
    if (args->len > 0) return fzta_usage_error(err, "reboot");
    struct buf host = FZTA_BUF;
    platform_hostname(&host);
    struct buf name = FZTA_BUF;
    if (host.len == 0) {
        buf_put(&name, STR("this PC"));
    } else {
        uniseg_lowercase(&name, buf_str(&host));
    }
    struct buf about = FZTA_BUF;
    buf_format(&about, "Restart %.*s; your tabs come back when you sign in", (int)name.len, name.ptr);
    fzta_rows_push(out, STR("restart now"), buf_str(&about), STR(FZTA_REBOOT_ACTION));
    buf_drop(&about);
    buf_drop(&name);
    buf_drop(&host);
    return status_ok;
}

STATUS enum status fzta_fn_lock(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    (void)args;
    (void)said;
    fzta_failf(err, "the K400+ receiver is set through Windows' HID calls, which wait on a door in ix/platform "
                    "(ORD-166)");
    return status_failed;
}
