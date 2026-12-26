// gitprune deletes no branch whose commits are nowhere else, nor one that another working folder is on, and says the commit
// of each it deletes. The repo is written as git's own files.
#include "../src/fzta.h"
#include "check.h"

#include <base/codec.h>
#include <platform/file.h>
#include <platform/system.h>

// Three empty commits of a made-up person, each on the one before, as git keeps them.
#define FIRST "3386f18a177b791b28357581c007bb51683158ce"
#define SECOND "09f6ae6482bbf7737e478dcb4324926270c0ed06"
#define THIRD "859bfce5816b01ed8b6c96286d67cc81564fb8a3"
static const char *const commits[][2] = {
    {FIRST, "78da7d8c310ec3200c0033f30aef5d886510485595af60300a0322a2e6ff4dfb80de74c3e9f2e8bd29ec889b4e11200ee84af68499bd704cd6"
            "5b71c435141f3184ca22142d99b4f41c137a2a02eb82e7578e75bd608787bd31f97756f9d798dae65bcd07819627dc"},
    {SECOND, "78da7d8eb90dc3300c00536b0af66944bd1410185945a46824852cc391f7cf3340aebae28a93d1fb730266bccc431502938b4d5270c249b954"
             "9bacc6c02bb5541cd1caaaa1d860f67ae836c17b4a2b52c59c391764473ee64828d666e688893c461235f59c8f7140af4de1dce1f695fbb92f"
             "8070b51f8cfc4ea6fe6bcc4b656ccdbc01cad934c2"},
    {THIRD, "78da7d8e310ec3200c003bf30aef5d1cc731205555bf82c12819d24408fe9fb60fe84d37dc70f9d8f7adc3e4f1d69b19b0065a4a16a6ac621a13"
            "0adac25a439148215435e388ecced4ecdd01639564c28154abf7b337f6a164e599389290c78c56505c1a7d3d1aeca9188c131e5f798df30913"
            "dcf183cbbf936eff1ad7d7ad157701e69d3521"},
};

static struct buf dir;

static void file(str at, str contents) {
    struct buf path = FZTA_BUF, folder = FZTA_BUF;
    struct error err;
    platform_path_join(&path, buf_str(&dir), at);
    buf_put(&folder, platform_path_parent(buf_str(&path)));
    CHECK(platform_dir_create_all(buf_str(&folder), &err) == status_ok);
    CHECK(platform_file_write(buf_str(&path), contents, &err) == status_ok);
    buf_drop(&folder);
    buf_drop(&path);
}

static bool there(const char *at) {
    struct buf path = FZTA_BUF;
    platform_path_join(&path, buf_str(&dir), str_from(at));
    const bool found = platform_file_exists(buf_str(&path));
    buf_drop(&path);
    return found;
}

static bool has(const struct buf *in, const char *text) { return str_find(buf_str(in), str_from(text)) < in->len; }

int main(void) {
    dir = FZTA_BUF;
    struct buf at = FZTA_BUF, said = FZTA_BUF;
    struct error err;
    fzta_config_dir(&at);
    platform_path_join(&dir, buf_str(&at), STR("gitprune-try"));
    (void)platform_dir_remove_all(buf_str(&dir), &err); // a run that died before its end may have left it
    for (size_t i = 0; i < sizeof commits / sizeof commits[0]; i++) {
        struct buf name = FZTA_BUF, object = FZTA_BUF;
        const str id = str_from(commits[i][0]);
        buf_put(&name, STR(".git/objects/"));
        buf_put(&name, str_slice(id, 0, 2));
        buf_put_byte(&name, '/');
        buf_put(&name, str_slice(id, 2, id.len - 2));
        CHECK(hex_decode(&object, str_from(commits[i][1])));
        file(buf_str(&name), buf_str(&object));
        buf_drop(&object);
        buf_drop(&name);
    }
    file(STR(".git/refs/heads/main"), STR(FIRST "\n"));
    file(STR(".git/refs/heads/merged"), STR(FIRST "\n"));
    file(STR(".git/refs/heads/pushed"), STR(SECOND "\n"));
    file(STR(".git/refs/remotes/origin/pushed"), STR(SECOND "\n"));
    file(STR(".git/refs/heads/mine"), STR(THIRD "\n"));
    file(STR(".git/refs/heads/away"), STR(FIRST "\n"));
    file(STR(".git/worktrees/away/HEAD"), STR("ref: refs/heads/away\n")); // its folder is on a drive that isn't there
    file(STR(".git/HEAD"), STR("ref: refs/heads/main\n"));
    struct fzta_ctx ctx = {.dir = buf_str(&dir)};
    struct fzt_strings none = {0};
    struct fzta_cause why = {0};
    CHECK(fzta_git_prune(&ctx, nullptr, &none, &said, &why) == status_ok);
    CHECK(has(&said, "deleted 2: merged (") && has(&said, "pushed (") &&
          has(&said, "kept 1 with commits that are nowhere else: mine") &&
          has(&said, "kept 1 checked out in another worktree: away"));
    CHECK(there(".git/refs/heads/mine") && there(".git/refs/heads/away"));
    CHECK(!there(".git/refs/heads/merged") && !there(".git/refs/heads/pushed"));
    fzta_cause_drop(&why);
    CHECK(platform_dir_remove_all(buf_str(&dir), &err) == status_ok);
    buf_drop(&said);
    buf_drop(&at);
    buf_drop(&dir);
    return check_end("gitprune_test");
}
