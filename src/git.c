// gitprune and gitrepo, for the repo the tab is in: files in ix's memory are ix/git's, a folder on the drive is read and
// changed through libgit2. ix starts no git program (kb c-world-git-is-calls).
#include <ixgit.h>
#include <stdlib.h>
#include <string.h>
#include <wad_leads.h>

#include "fzta.h"

// Where the page of a repo is that has a name alone, <owner>/<repo>: ix's copy, or what ix checked out of it.
#define FZTA_REPOS_WEB "https://forgejo.romaine.life/"

struct tab_repo {
    struct ixgit_work *work; // whose files in ix's memory the folder is in, its turn taken; nullptr on the drive
    git_repository *git;
    struct fzt_strings names; // its local branches, in order
    git_oid *tips;            // where each is
    bool *alone;              // whether that commit is on local branches alone, main and the one checked out aside
    struct fzt_strings used;  // those a working folder has checked out, or a rebase or bisect of its goes back to
    struct buf current;       // the one checked out here; empty for none
};

static bool repo_open(str dir, struct tab_repo *r) {
    libgit2_world_start();
    *r = (struct tab_repo){.work = ixgit_at(dir, nullptr), .current = FZTA_BUF};
    if (r->work != nullptr) {
        ixgit_turn_take(r->work);
        r->git = ixgit_repository(r->work);
        return true;
    }
    char *z = (char *)alloc_str_z(alloc_heap(), dir);
    const bool open = git_repository_open_ext(&r->git, z, 0, nullptr) == 0;
    ALLOC_DROP(alloc_heap(), z, strlen(z) + 1);
    return open;
}

static void repo_close(struct tab_repo *r) {
    if (r->work != nullptr) {
        ixgit_turn_give(r->work);
        ixgit_keep(r->work);
        ixgit_release(r->work);
    } else {
        git_repository_free(r->git);
    }
    if (r->tips != nullptr) {
        ALLOC_DROP(alloc_heap(), r->tips, r->names.len);
        ALLOC_DROP(alloc_heap(), r->alone, r->names.len);
    }
    fzt_strings_drop(&r->names);
    fzt_strings_drop(&r->used);
    buf_drop(&r->current);
}

// The branch a ref's whole name names.
static str branch_of(str ref) {
    const str heads = STR("refs/heads/");
    return str_starts_with(ref, heads) ? str_slice(ref, heads.len, ref.len - heads.len) : ref;
}

// The branch one working folder is on, as git's own files of it, in at, say. The working folder itself may be gone, or on a
// drive that isn't there now: its branch is kept all the same.
static void used_in(struct tab_repo *r, str at) {
    static const char *const files[] = {"HEAD", "rebase-merge/head-name", "rebase-apply/head-name", "BISECT_START"};
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        struct buf path = FZTA_BUF, text = FZTA_BUF;
        struct error ignored;
        platform_path_join(&path, at, str_from(files[i]));
        if (platform_file_read(buf_str(&path), &text, &ignored) == status_ok) {
            str on = buf_str(&text);
            if (str_starts_with(on, STR("ref:"))) on = str_slice(on, 4, on.len - 4);
            fzt_strings_push(&r->used, branch_of(fzt_trim_space(on)));
        }
        buf_drop(&text);
        buf_drop(&path);
    }
}

static void used_all(struct tab_repo *r) {
    if (r->work != nullptr) {
        fzt_strings_push(&r->used, buf_str(&ixgit_state(r->work)->branch));
        return;
    }
    const str at = str_from(git_repository_commondir(r->git));
    used_in(r, at);
    struct buf folder = FZTA_BUF;
    struct platform_buf_list others;
    struct error ignored; // there is no such folder without another working folder
    platform_buf_list_init(&others, alloc_heap());
    platform_path_join(&folder, at, STR("worktrees"));
    (void)platform_dir_list(buf_str(&folder), &others, &ignored);
    for (size_t i = 0; i < others.len; i++) {
        struct buf other = FZTA_BUF;
        platform_path_join(&other, buf_str(&folder), buf_str(&others.items[i]));
        used_in(r, buf_str(&other));
        buf_drop(&other);
    }
    platform_buf_list_drop(&others);
    buf_drop(&folder);
}

// Which branches' last commit is nowhere else: on no remote as of the last fetch, not in main and not in what is checked
// out. With such a branch it would be gone. A branch that can't be read is a failure.
static int look_alone(struct tab_repo *r) {
    git_revwalk *walk = nullptr;
    int rc = git_revwalk_new(&walk, r->git);
    for (size_t i = 0; rc == 0 && i < r->names.len; i++) {
        struct buf name = FZTA_BUF;
        buf_format(&name, "refs/heads/%.*s", (int)r->names.items[i].len, r->names.items[i].ptr);
        buf_put_byte(&name, 0);
        rc = git_reference_name_to_id(&r->tips[i], r->git, name.ptr);
        rc = rc != 0 ? rc : git_revwalk_push(walk, &r->tips[i]);
        buf_drop(&name);
    }
    rc = rc != 0 ? rc : git_revwalk_hide_glob(walk, "refs/remotes/*");
    for (size_t i = 0; rc == 0 && i < r->names.len; i++) {
        const str name = buf_str(&r->names.items[i]);
        if (str_eq(name, STR("main")) || str_eq(name, buf_str(&r->current))) rc = git_revwalk_hide(walk, &r->tips[i]);
    }
    git_oid id;
    while (rc == 0 && (rc = git_revwalk_next(&id, walk)) == 0) {
        for (size_t i = 0; i < r->names.len; i++) r->alone[i] = r->alone[i] || git_oid_equal(&id, &r->tips[i]);
    }
    git_revwalk_free(walk);
    return rc == GIT_ITEROVER ? 0 : rc;
}

static int look_at_branches(struct tab_repo *r) {
    git_branch_iterator *it = nullptr;
    git_reference *ref = nullptr;
    git_branch_t type;
    int rc = git_branch_iterator_new(&it, r->git, GIT_BRANCH_LOCAL);
    while (rc == 0 && (rc = git_branch_next(&ref, &type, it)) == 0) {
        fzt_strings_push(&r->names, branch_of(str_from(git_reference_name(ref))));
        git_reference_free(ref);
    }
    git_branch_iterator_free(it);
    if (rc != GIT_ITEROVER) return rc;
    if (r->names.len == 0) return 0;
    qsort(r->names.items, r->names.len, sizeof r->names.items[0], fzta_compare_bufs);
    r->tips = ALLOC_ZEROED(alloc_heap(), git_oid, r->names.len);
    r->alone = ALLOC_ZEROED(alloc_heap(), bool, r->names.len);
    rc = git_reference_lookup(&ref, r->git, "HEAD");
    if (rc != 0) return rc;
    if (git_reference_symbolic_target(ref) != nullptr) {
        buf_put(&r->current, branch_of(str_from(git_reference_symbolic_target(ref))));
    }
    git_reference_free(ref);
    used_all(r);
    return look_alone(r);
}

// The branch deleted, while it is still where it was looked at; went gets its name and that commit.
static int branch_drop(const struct tab_repo *r, size_t i, struct buf *went, bool *moved) {
    const str name = buf_str(&r->names.items[i]);
    char *z = (char *)alloc_str_z(alloc_heap(), name);
    git_reference *ref = nullptr;
    git_object *tip = nullptr;
    git_buf digits = {0};
    int rc = git_branch_lookup(&ref, r->git, z, GIT_BRANCH_LOCAL);
    rc = rc != 0 ? rc : git_reference_peel(&tip, ref, GIT_OBJECT_COMMIT);
    *moved = rc == 0 && !git_oid_equal(git_object_id(tip), &r->tips[i]);
    if (rc == 0 && !*moved) {
        rc = git_object_short_id(&digits, tip);
        if (rc == 0) buf_format(went, "%.*s (%.*s)", (int)name.len, name.ptr, (int)digits.size, digits.ptr);
        rc = rc != 0 ? rc : git_branch_delete(ref);
    }
    git_buf_dispose(&digits);
    git_object_free(tip);
    git_reference_free(ref);
    ALLOC_DROP(alloc_heap(), z, strlen(z) + 1);
    return rc;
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
    const str dir = ctx->dir;
    if (dir.len == 0) {
        fzta_no_tab_folder(err);
        return status_failed;
    }
    struct tab_repo r;
    if (!repo_open(dir, &r) || look_at_branches(&r) != 0) {
        fzta_detail(err, libgit2_world_last_error());
        fzta_failf(err, "git couldn't list the branches in %.*s", (int)dir.len, dir.ptr);
        repo_close(&r);
        return status_failed;
    }
    enum status st = status_ok;
    struct fzt_strings deleted = {0}, only_here = {0}, elsewhere = {0};
    for (size_t i = 0; i < r.names.len && st == status_ok; i++) {
        const str name = buf_str(&r.names.items[i]);
        if (str_eq(name, STR("main")) || str_eq(name, buf_str(&r.current))) continue;
        if (fzt_strings_has(&r.used, name)) {
            fzt_strings_push(&elsewhere, name);
            continue;
        }
        struct buf went = FZTA_BUF;
        bool moved = false;
        if (!r.alone[i] && branch_drop(&r, i, &went, &moved) != 0) {
            // Those before it are gone, and git names a deleted branch nowhere.
            struct buf gone = FZTA_BUF;
            fzt_strings_join(&gone, &deleted, STR(", "));
            fzta_detail(err, libgit2_world_last_error());
            fzta_failf(err, "git couldn't delete %.*s%s%.*s", (int)name.len, name.ptr,
                       deleted.len == 0 ? "" : "; deleted before it: ", (int)gone.len, gone.ptr);
            buf_drop(&gone);
            st = status_failed;
        } else if (r.alone[i] || moved) {
            fzt_strings_push(&only_here, name);
        } else {
            fzt_strings_push(&deleted, buf_str(&went));
        }
        buf_drop(&went);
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
    repo_close(&r);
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
    if (str_ends_with(s, STR(".git"))) s.len -= 4;
    if (str_find(s, STR("://")) == s.len) {
        str repo = s;
        const str owner = str_cut(&repo, STR("/"));
        const bool named = owner.len > 0 && repo.len > 0 && str_find(repo, STR("/")) == repo.len;
        buf_put(out, named ? STR(FZTA_REPOS_WEB) : STR("https://"));
    }
    buf_put(out, s);
    buf_drop(&r);
}

// The view of ix's repo in a tab after this one; *has is whether ix has it, and nothing is opened when not.
STATUS static enum status repo_in_ix(str remote, str dir, bool *has, struct fzta_cause *err) {
    struct buf name = FZTA_BUF, client = FZTA_BUF;
    struct ixgit_repo *copy = nullptr;
    struct error why;
    enum status st = status_ok;
    *has = ixgit_repo_name(remote, &name);
    if (*has && ixgit_repo_open(buf_str(&name), &copy, &why) != status_ok) {
        *has = false;
        if (!ixgit_repo_lacks(&why)) {
            fzta_failf(err, "%.*s", (int)error_text(&why).len, error_text(&why).ptr);
            st = status_failed;
        }
    }
    if (*has) {
        ixgit_repo_close(copy);
        struct lang_repo_view view = {.repo = buf_str(&name)};
        struct lang_app_run run = {0};
        lang_app_run_set_repo_view(&run, &view);
        struct fzta_caller caller;
        st = fzta_caller_pane(&caller, err);
        if (st == status_ok && !caller.has_tab) {
            fzta_failf(err, "the world didn't say which tab this is");
            st = status_failed;
        }
        st = st == status_ok ? fzta_caller_client(&client, err) : st;
        if (st == status_ok) {
            struct fzta_tab_request req = {
                .beside = true,
                .tab = caller.tab,
                .native = true,
                .show_to = buf_str(&client),
                .program = {.working_directory = dir, .keep = lang_keep_none},
                .run = &run,
            };
            st = fzta_open_tab(&req, STR("repo"), err);
        }
    }
    buf_drop(&client);
    buf_drop(&name);
    return st;
}

STATUS enum status fzta_git_repo(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                 const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)out;
    (void)args;
    const str dir = ctx->dir;
    if (dir.len == 0) {
        fzta_no_tab_folder(err);
        return status_failed;
    }
    struct buf remote = FZTA_BUF, u = FZTA_BUF;
    struct ixgit_work *held = ixgit_at(dir, nullptr);
    enum status st = status_ok;
    if (held != nullptr) {
        buf_put(&remote, ixgit_url(held));
        ixgit_release(held);
    } else if (!ixgit_url_of(dir, &remote)) {
        fzta_detail(err, libgit2_world_last_error());
        fzta_failf(err, "%.*s has no origin remote", (int)dir.len, dir.ptr);
        st = status_failed;
    }
    bool in_ix = false;
    if (st == status_ok && wad_ix_leads) st = repo_in_ix(buf_str(&remote), dir, &in_ix, err);
    if (st == status_ok && !in_ix) {
        fzta_web_url(buf_str(&remote), &u);
        st = fzta_open_url(buf_str(&u), err);
    }
    if (st == status_ok && !in_ix) buf_format(said, "opened %.*s", (int)u.len, u.ptr);
    buf_drop(&u);
    buf_drop(&remote);
    return st;
}
