// The small built-ins (the Rust's builtin_misc.rs, Go's builtin_apps.go, builtin_reboot.go,
// builtin_fnlock.go and builtin_git.go): restart-fzt-picker, explore, ollama-running,
// reboot, fnlock, gitprune and gitrepo.
//
// What waits on a door: stopping fzt-picker finds its processes by name, which the world doesn't
// do; the folder picker is fzt-picker's (found by tool:), which runs attached to this terminal; and Fn
// lock is set through Windows' HID calls, which only ix/platform may make. Each fails clearly and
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

STATUS enum status fzta_pick_folder(struct buf *out, struct fzta_cause *err) {
    (void)out;
    struct buf picker = FZTA_BUF;
    enum status st = fzta_tool_path(STR("fzt-picker"), STR("fzt-picker-frontend.exe"), &picker, err);
    buf_drop(&picker);
    if (st != status_ok) return st;
    fzta_failf(err,
               "the folder picker didn't run: fzt-picker's picker runs attached to this terminal, which waits on a "
               "door (ORD-166)");
    return status_failed;
}

static void no_tab_folder(struct fzta_cause *err) {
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
    enum status st = fzta_pick_folder(&dir, err);
    if (st == status_ok && dir.len > 0) st = fzta_open_url(buf_str(&dir), err);
    buf_drop(&dir);
    return st;
#else
    if (ctx->dir.len == 0) {
        no_tab_folder(err);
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

// A local branch as git listed it: its name, its commit, and whether a worktree has it checked out.
struct branch {
    str name, commit;
    bool checked_out;
};

// The next of the list's lines, taken off it; false at its end.
static bool next_branch(str *rest, struct branch *out) {
    if (rest->len == 0) return false;
    size_t nl = str_find(*rest, STR("\n"));
    str line = str_slice(*rest, 0, nl);
    *rest = nl < rest->len ? str_slice(*rest, nl + 1, rest->len - nl - 1) : (str){nullptr, 0};
    size_t one = str_find(line, STR(" "));
    str name = str_slice(line, 0, one);
    str after = one < line.len ? str_slice(line, one + 1, line.len - one - 1) : (str){nullptr, 0};
    size_t two = str_find(after, STR(" "));
    *out = (struct branch){.name = name,
                           .commit = fzt_trim_space(str_slice(after, 0, two)),
                           .checked_out = two < after.len && fzt_trim_space(str_slice(after, two, after.len - two)).len > 0};
    return true;
}

// Whether b has a commit that is on no remote, not in main and not in what is checked out: with b it would be gone.
STATUS static enum status only_there(str dir, const struct branch *b, bool has_main, str current, bool *only,
                                     struct fzta_cause *err) {
    struct buf from = FZTA_BUF, checked_out = FZTA_BUF, found = FZTA_BUF;
    buf_format(&from, "refs/heads/%.*s", (int)b->name.len, b->name.ptr);
    buf_format(&checked_out, "refs/heads/%.*s", (int)current.len, current.ptr);
    str args[7] = {STR("rev-list"), STR("--max-count=1"), buf_str(&from), STR("--not"), STR("--remotes")};
    size_t count = 5;
    if (has_main) args[count++] = STR("refs/heads/main");
    if (current.len > 0) args[count++] = buf_str(&checked_out);
    enum status st = fzta_git_text(dir, args, count, &found, err);
    *only = found.len > 0;
    buf_drop(&found);
    buf_drop(&checked_out);
    buf_drop(&from);
    return st;
}

static void said_list(struct buf *said, const char *what, const char *why, const struct fzt_strings *names) {
    if (names->len == 0) return;
    buf_format(said, "%s%s %zu%s: ", said->len > 0 ? "; " : "", what, names->len, why);
    fzt_strings_join(said, names, STR(", "));
}

STATUS enum status fzta_git_prune(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                  const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)out;
    (void)args;
    str dir = ctx->dir;
    if (dir.len == 0) {
        no_tab_folder(err);
        return status_failed;
    }
    struct buf list = FZTA_BUF;
    const str list_args[] = {STR("for-each-ref"), STR("--format=%(refname:lstrip=2) %(objectname:short) %(worktreepath)"),
                             STR("refs/heads")};
    if (fzta_git_text(dir, list_args, 3, &list, err) != status_ok) {
        buf_drop(&list);
        fzta_failf(err, "git couldn't list the branches in %.*s", (int)dir.len, dir.ptr);
        return status_failed;
    }
    struct buf current = FZTA_BUF;
    const str current_args[] = {STR("branch"), STR("--show-current")};
    enum status st = fzta_git_text(dir, current_args, 2, &current, err);
    bool has_main = false, has_current = false;
    struct branch b;
    for (str rest = buf_str(&list); next_branch(&rest, &b);) {
        has_main = has_main || str_eq(b.name, STR("main"));
        has_current = has_current || str_eq(b.name, buf_str(&current));
    }
    struct fzt_strings deleted = {0}, only_here = {0}, elsewhere = {0};
    for (str rest = buf_str(&list); st == status_ok && next_branch(&rest, &b);) {
        if (str_eq(b.name, STR("main")) || str_eq(b.name, buf_str(&current))) continue;
        if (b.checked_out) {
            fzt_strings_push(&elsewhere, b.name); // git wouldn't delete it
            continue;
        }
        bool only = true;
        st = only_there(dir, &b, has_main, has_current ? buf_str(&current) : STR(""), &only, err);
        if (st == status_ok && only) {
            fzt_strings_push(&only_here, b.name);
            continue;
        }
        if (st == status_ok) {
            const str delete_args[] = {STR("branch"), STR("-D"), STR("--"), b.name};
            struct buf ignored_out = FZTA_BUF;
            st = fzta_git_text(dir, delete_args, 4, &ignored_out, err);
            buf_drop(&ignored_out);
        }
        if (st != status_ok) {
            // Those before it are gone, and git names a deleted branch nowhere.
            struct buf gone = FZTA_BUF;
            fzt_strings_join(&gone, &deleted, STR(", "));
            fzta_failf(err, "git couldn't delete %.*s%s%.*s", (int)b.name.len, b.name.ptr,
                       deleted.len == 0 ? "" : "; deleted before it: ", (int)gone.len, gone.ptr);
            buf_drop(&gone);
        } else {
            struct buf went = FZTA_BUF;
            buf_format(&went, "%.*s (%.*s)", (int)b.name.len, b.name.ptr, (int)b.commit.len, b.commit.ptr);
            fzt_strings_push(&deleted, buf_str(&went));
            buf_drop(&went);
        }
    }
    if (st == status_ok) {
        said_list(said, "deleted", "", &deleted);
        said_list(said, "kept", " with commits that are nowhere else", &only_here);
        said_list(said, "kept", " checked out in another worktree", &elsewhere);
        if (said->len == 0) buf_put(said, STR("no branches to delete"));
    }
    fzt_strings_drop(&elsewhere);
    fzt_strings_drop(&only_here);
    fzt_strings_drop(&deleted);
    buf_drop(&current);
    buf_drop(&list);
    return st;
}

// Whether s is one or more characters, none of them in not.
static bool plain(str s, str not) {
    if (s.len == 0) return false;
    for (size_t i = 0; i < s.len; i++) {
        if (memchr(not.ptr, s.ptr[i], not.len) != nullptr) return false;
    }
    return true;
}

void fzta_web_url(str remote, struct buf *out) {
    struct buf r = FZTA_BUF;
    buf_put(&r, remote);
    // ^[^@/]+@([^:/]+):(.+)$
    size_t at = str_find(remote, STR("@"));
    if (at < remote.len) {
        str user = str_slice(remote, 0, at);
        str rest = str_slice(remote, at + 1, remote.len - at - 1);
        size_t colon = str_find(rest, STR(":"));
        if (colon < rest.len) {
            str host = str_slice(rest, 0, colon);
            str path = str_slice(rest, colon + 1, rest.len - colon - 1);
            if (plain(user, STR("@/")) && plain(host, STR(":/")) && path.len > 0) {
                buf_clear(&r);
                buf_format(&r, "https://%.*s/%.*s", (int)host.len, host.ptr, (int)path.len, path.ptr);
            }
        }
    }
    str s = buf_str(&r);
    if (str_starts_with(s, STR("ssh://git@"))) s = str_slice(s, 10, s.len - 10);
    if (str_find(s, STR("://")) == s.len) buf_put(out, STR("https://"));
    if (str_ends_with(s, STR(".git"))) s.len -= 4;
    buf_put(out, s);
    buf_drop(&r);
}

STATUS enum status fzta_git_repo(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                 const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)out;
    (void)args;
    str dir = ctx->dir;
    if (dir.len == 0) {
        no_tab_folder(err);
        return status_failed;
    }
    struct buf remote = FZTA_BUF;
    const str config_args[] = {STR("config"), STR("--get"), STR("remote.origin.url")};
    if (fzta_git_text(dir, config_args, 3, &remote, err) != status_ok) {
        buf_drop(&remote);
        fzta_failf(err, "%.*s has no origin remote", (int)dir.len, dir.ptr);
        return status_failed;
    }
    struct buf u = FZTA_BUF;
    fzta_web_url(buf_str(&remote), &u);
    enum status st = fzta_open_url(buf_str(&u), err);
    if (st == status_ok) buf_format(said, "opened %.*s", (int)u.len, u.ptr);
    buf_drop(&u);
    buf_drop(&remote);
    return st;
}
