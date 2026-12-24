// gitprune deletes no branch whose commits are nowhere else, and says the commit of each it deletes.
#include "../src/fzta.h"
#include "check.h"

#include <platform/file.h>
#include <platform/process.h>
#include <platform/system.h>

static struct buf dir;

static void git(const char *a, const char *b, const char *c) {
    const str args[] = {STR("-c"),     STR("user.name=made up"), STR("-c"),     STR("user.email=made@up"),
                        str_from(a),   str_from(b),              str_from(c)};
    struct fzta_ran ran = {.output = FZTA_BUF};
    struct error err;
    CHECK(fzta_git(buf_str(&dir), args, 7, &ran, &err) == status_ok && fzta_exited_well(&ran.exit));
    buf_drop(&ran.output);
}

static void prune(struct buf *said) {
    struct fzta_ctx ctx = {.dir = buf_str(&dir)};
    struct fzt_strings none = {0};
    struct fzta_cause err = {0};
    buf_clear(said);
    CHECK(fzta_git_prune(&ctx, nullptr, &none, said, &err) == status_ok);
    fzta_cause_drop(&err);
}

static bool has(const struct buf *in, const char *text) { return str_find(buf_str(in), str_from(text)) < in->len; }

int main(void) {
    dir = FZTA_BUF;
    struct buf at = FZTA_BUF, said = FZTA_BUF;
    struct error err;
    fzta_config_dir(&at);
    platform_path_join(&dir, buf_str(&at), STR("gitprune-try"));
    (void)platform_dir_remove_all(buf_str(&dir), &err); // a run that died before its end may have left it
    CHECK(platform_dir_create_all(buf_str(&dir), &err) == status_ok);
    git("init", "-q", "--initial-branch=main");
    git("commit", "--allow-empty", "-mfirst");
    git("branch", "merged", "main");
    git("checkout", "-q", "-bpushed");
    git("commit", "--allow-empty", "-msecond");
    git("update-ref", "refs/remotes/origin/pushed", "HEAD");
    git("checkout", "-q", "-bmine");
    git("commit", "--allow-empty", "-mthird");
    git("checkout", "-q", "main");
    prune(&said);
    CHECK(has(&said, "deleted 2: merged (") && has(&said, "pushed (") && has(&said, "kept 1 with commits that are nowhere else: mine"));
    git("rev-parse", "--verify", "refs/heads/mine");
    prune(&said);
    CHECK(!has(&said, "deleted") && has(&said, "mine"));
    CHECK(platform_dir_remove_all(buf_str(&dir), &err) == status_ok);
    buf_drop(&said);
    buf_drop(&at);
    buf_drop(&dir);
    platform_outsider_starts_finish();
    return check_end("gitprune_test");
}
