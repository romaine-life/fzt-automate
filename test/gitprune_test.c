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

// The file that names a commit, read or written: git started for each took the test over its 5 s on a full PC.
static void ref(const char *name, struct buf *id, bool write) {
    struct buf at = FZTA_BUF, git_dir = FZTA_BUF;
    struct error err;
    platform_path_join(&git_dir, buf_str(&dir), STR(".git/refs"));
    platform_path_join(&at, buf_str(&git_dir), str_from(name));
    CHECK((write ? platform_file_write(buf_str(&at), buf_str(id), &err) : platform_file_read(buf_str(&at), id, &err)) == status_ok);
    buf_drop(&git_dir);
    buf_drop(&at);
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
    struct buf remote = FZTA_BUF;
    platform_path_join(&remote, buf_str(&dir), STR(".git/refs/remotes/origin"));
    git("init", "-q", "--initial-branch=main");
    struct buf ids[3] = {FZTA_BUF, FZTA_BUF, FZTA_BUF};
    static const char *const words[] = {"-mfirst", "-msecond", "-mthird"};
    for (size_t i = 0; i < 3; i++) {
        git("commit", "--allow-empty", words[i]);
        ref("heads/main", &ids[i], false);
    }
    ref("heads/main", &ids[0], true);
    ref("heads/merged", &ids[0], true);
    ref("heads/pushed", &ids[1], true);
    CHECK(platform_dir_create_all(buf_str(&remote), &err) == status_ok);
    ref("remotes/origin/pushed", &ids[1], true);
    ref("heads/mine", &ids[2], true);
    struct fzta_ctx ctx = {.dir = buf_str(&dir)};
    struct fzt_strings none = {0};
    struct fzta_cause why = {0};
    CHECK(fzta_git_prune(&ctx, nullptr, &none, &said, &why) == status_ok);
    CHECK(has(&said, "deleted 2: merged (") && has(&said, "pushed (") && has(&said, "kept 1 with commits that are nowhere else: mine"));
    struct buf still = FZTA_BUF;
    ref("heads/mine", &still, false);
    CHECK(str_eq(buf_str(&still), buf_str(&ids[2])));
    CHECK(platform_dir_remove_all(buf_str(&dir), &err) == status_ok);
    for (size_t i = 0; i < 3; i++) buf_drop(&ids[i]);
    fzta_cause_drop(&why);
    buf_drop(&still);
    buf_drop(&remote);
    buf_drop(&said);
    buf_drop(&at);
    buf_drop(&dir);
    platform_outsider_starts_finish();
    return check_end("gitprune_test");
}
