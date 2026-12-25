// The menu as fzt's loader reads it, from ix's records of its trees (trees.c): what stands where a tree names another.
#include "../src/fzta.h"
#include "check.h"

#include <fzta_trees_house.h>
#include <language/test_backend.h>

#include "fzta_trees.h"

static void a_ref_without_a_name_is_no_folder(void) {
    struct lang_alone alone;
    fzta_trees_at(lang_alone_start(&alone, &fzta_rec_records_tables));
    static const struct {
        str id, json;
    } trees[] = {
        {STR("me-menu"), STR("[{\"name\":\"links\",\"ref\":\"me-bookmarks\"}]")},
        {STR("me-bookmarks"),
         STR("[{\"name\":\"news\",\"url\":\"https://a.example\"},{\"ref\":\"google\"},{\"ref\":\"a-tree-ix-has-not\"}]")},
        {STR("google"), STR("[{\"name\":\"Google\",\"children\":[{\"name\":\"maps\",\"url\":\"https://b.example\"}]}]")},
    };
    struct error why;
    int64_t version = 0;
    for (size_t i = 0; i < sizeof trees / sizeof trees[0]; i++) {
        CHECK(fzta_trees_put_id(trees[i].id, trees[i].json, 0, &version, &why) == status_ok);
    }
    struct buf yaml;
    buf_init(&yaml, alloc_heap());
    size_t count = 0;
    struct fzta_cause cause = {0};
    CHECK(fzta_trees_menu_yaml(&yaml, &count, &version, &cause) == status_ok);
    const bool same = str_eq(buf_str(&yaml), STR("- name: \"links\"\n"
                                                 "  children:\n"
                                                 "    - name: \"news\"\n"
                                                 "      url: \"https://a.example\"\n"
                                                 "    - name: \"Google\"\n"
                                                 "      children:\n"
                                                 "        - name: \"maps\"\n"
                                                 "          url: \"https://b.example\"\n"));
    if (!same) fprintf(stderr, "the menu:\n%.*s", (int)yaml.len, yaml.ptr);
    CHECK(same);
    fzta_cause_drop(&cause);
    buf_drop(&yaml);
    fzta_trees_at(nullptr);
    lang_alone_end(&alone);
    lang_test_end(nullptr);
}

int main(void) {
    const size_t live = alloc_live();
    a_ref_without_a_name_is_no_folder();
    CHECK(alloc_live() == live);
    return check_end("trees_test");
}
