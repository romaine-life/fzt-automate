// The launchers' repo picker lists the repos ix has a copy of, as a birth's wad puts them in ix's home (ix/git's
// ixgit_copies), with this PC's checkouts beside them. No host is asked: no token, no door, only the test's folders.
#include <string.h>

#include "../src/fzta.h"
#include "check.h"

// A bare repo at <ix's home>/git/<name>.git with one commit made at made, as a birth puts it there.
static void copy_make(const char *name, int64_t made) {
    struct buf saves = FZTA_BUF;
    struct buf dir = FZTA_BUF;
    struct error err;
    platform_saves_dir(&saves);
    str home = platform_path_parent(buf_str(&saves));
    buf_format(&dir, "%.*s/git/%s.git", (int)home.len, home.ptr, name);
    CHECK(platform_dir_create_all(buf_str(&dir), &err) == status_ok);
    const char *z = alloc_str_z(alloc_heap(), buf_str(&dir));
    git_repository *repo = nullptr;
    git_index *index = nullptr;
    git_tree *tree = nullptr;
    git_signature *who = nullptr;
    git_oid id;
    CHECK(git_repository_init(&repo, z, 1) == 0);
    CHECK(git_repository_set_head(repo, "refs/heads/main") == 0);
    CHECK(git_index_new(&index) == 0);
    CHECK(git_index_write_tree_to(&id, index, repo) == 0);
    CHECK(git_tree_lookup(&tree, repo, &id) == 0);
    CHECK(git_signature_new(&who, "t", "t@t", made, 0) == 0);
    CHECK(git_commit_create(&id, repo, "HEAD", who, who, nullptr, "first\n", tree, 0, nullptr) == 0);
    git_signature_free(who);
    git_tree_free(tree);
    git_index_free(index);
    git_repository_free(repo);
    ALLOC_DROP(alloc_heap(), z, strlen(z) + 1);
    buf_drop(&dir);
    buf_drop(&saves);
}

static void keyed(struct fzta_keyeds *k, const char *key, const char *dir) {
    struct fzta_keyed *e = FZT_PUSH(k);
    *e = (struct fzta_keyed){FZTA_BUF, FZTA_BUF, 0};
    buf_put(&e->key, str_from(key));
    buf_put(&e->dir, str_from(dir));
}

static void the_picker_lists_the_repos_ix_has(void) {
    platform_saves_dir_for_test();
    libgit2_world_start();
    copy_make("genesis-test/one", 1700000000);
    copy_make("genesis-test/two", 1700000900);
    struct ixgit_copies copies = {.a = alloc_heap()};
    struct error err;
    CHECK(ixgit_copies(&copies, &err) == status_ok);
    CHECK(copies.len == 2);
    // A checkout of one ix has, and one of a repo ix has none of.
    struct fzta_keyeds checkouts = {0};
    keyed(&checkouts, "one", "D:\\repos\\one");
    keyed(&checkouts, "notes", "D:\\repos\\notes");
    struct fzta_keyeds recent = {0};
    struct fzta_repo_choices choices = {0};
    fzta_repo_choices(&copies, &checkouts, &recent, &choices);
    CHECK(choices.len == 3);
    if (choices.len == 3) {
        // The latest change first; the other checkout after them.
        CHECK(str_eq(buf_str(&choices.items[0].full_name), STR("genesis-test/two")));
        CHECK(choices.items[0].dir.len == 0);
        CHECK(str_eq(buf_str(&choices.items[1].full_name), STR("genesis-test/one")));
        CHECK(str_eq(buf_str(&choices.items[1].dir), STR("D:\\repos\\one")));
        CHECK(str_eq(buf_str(&choices.items[2].name), STR("notes")));
        CHECK(choices.items[2].full_name.len == 0);
        struct buf about = FZTA_BUF;
        fzta_repo_describe(&choices.items[0], 1700001000, &about);
        CHECK(str_eq(buf_str(&about), STR("not on this PC: clones from ix's copy into " FZTA_REPOS_ROOT
                                          " \xC2\xB7 genesis-test")));
        buf_drop(&about);
    }
    // The picker's rows: its header, the two fixed rows, then each repo by name.
    struct fzt_items items = {0};
    fzta_repo_pick_items(&choices, 1700001000, &items);
    CHECK(items.len == 6);
    if (items.len == 6) CHECK(str_eq(buf_str(&items.items[3].fields.items[0]), STR("two")));
    fzt_items_drop(&items);
    fzta_repo_choices_drop(&choices);
    fzta_keyeds_drop(&recent);
    fzta_keyeds_drop(&checkouts);
    ixgit_copies_drop(&copies);
}

int main(void) {
    the_picker_lists_the_repos_ix_has();
    return check_end("repos_test");
}
