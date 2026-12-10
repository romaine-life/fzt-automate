// git, which the built-ins run in a tab's repo (gitprune, gitrepo) and to clone a repo to work on
// (the Rust's builtin_misc git()), through the outsider door at fzta_git, one of c-checker's
// outsider_sites; and fzta_gather, which reads what an outsider prints until it exits.
#include "fzta.h"

void fzta_gather(struct platform_queue *q, const struct platform_started *started, struct fzta_ran *out) {
    if (started->input != nullptr) platform_child_input_close(started->input);
    bool ended = false;
    bool exited = false;
    out->exit = (struct platform_exit_status){platform_exit_code, 0};
    while (!(ended && exited)) {
        struct platform_input in;
        if (!platform_queue_recv(q, &in)) break;
        if (in.kind == platform_input_job_output) {
            const struct platform_bytes *b = platform_input_bytes(&in);
            if (b->len > 0) buf_put(&out->output, (str){(const char *)b->ptr, b->len});
            ended = ended || b->end;
        } else if (in.kind == platform_input_exited && platform_input_exited_pid(&in) == started->pid) {
            out->exit = platform_input_exit_status(&in);
            exited = true;
        }
        platform_input_free(&in);
    }
    if (started->input != nullptr) platform_child_input_free(started->input);
}

bool fzta_exited_well(const struct platform_exit_status *e) { return e->kind == platform_exit_code && e->code == 0; }

STATUS enum status fzta_git(str dir, const str *args, size_t count, const struct platform_env_var *env,
                            size_t env_count, str input, struct fzta_ran *out, struct error *err) {
    str *argv = ALLOC(alloc_heap(), str, count + 2);
    argv[0] = STR("-C");
    argv[1] = dir;
    for (size_t i = 0; i < count; i++) argv[i + 2] = args[i];
    struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_started started = {0};
    struct platform_spawn spawn = {
        .run = platform_run_outsider,
        .outsider = STR("git"),
        .args = argv,
        .arg_count = count + 2,
        .env = env,
        .env_count = env_count,
        .env_adds = env_count > 0,
        .hidden = true,
    };
    enum status st = platform_process_start(1, &spawn, q, &started, err);
    if (st == status_ok) {
        if (input.len > 0 && started.input != nullptr) platform_child_input_write(started.input, input);
        fzta_gather(q, &started, out);
    }
    platform_queue_unref(q);
    ALLOC_DROP(alloc_heap(), argv, count + 2);
    return st;
}

STATUS enum status fzta_git_text(str dir, const str *args, size_t count, struct buf *out, struct fzta_cause *err) {
    struct buf label = FZTA_BUF;
    buf_format(&label, "git %.*s", (int)args[0].len, args[0].ptr);
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error why;
    enum status st = fzta_git(dir, args, count, nullptr, 0, STR(""), &ran, &why);
    if (st != status_ok) {
        fzta_ran_failed(err, buf_str(&label), error_text(&why), STR(""));
    } else if (!fzta_exited_well(&ran.exit)) {
        struct buf exit = FZTA_BUF;
        fzta_exit_text(&ran.exit, &exit);
        fzta_ran_failed(err, buf_str(&label), buf_str(&exit), buf_str(&ran.output));
        buf_drop(&exit);
        st = status_failed;
    } else {
        buf_put(out, fzt_trim_space(buf_str(&ran.output)));
    }
    buf_drop(&ran.output);
    buf_drop(&label);
    return st;
}
