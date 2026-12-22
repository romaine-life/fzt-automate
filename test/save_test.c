// fzt-automate's save (kept.c): ix/save's kit on it, and the entries that printed past the panel
// kept for each config folder across a restart, as overruns.json in it kept them.
#include "../src/fzta.h"
#include "check.h"

#include <platform.h>

#include "fzta_save/save.h"
#include "save/kit.h"

static void the_kit(void) {
    str paths[] = {STR("Tools/build"), STR("Tools/test")};
    struct fzta_kept_overruns lists[] = {{STR("D:\\home\\.fzt-automate"), {paths, 2}}};
    struct fzta_kept_save one = {.overruns = {lists, 1}, .no_menu_said = true};
    const void *samples[] = {&one};
    struct save_kit kit = {&fzta_kept_save_desc, fzta_kept_save_declaration, samples, 1, nullptr, nullptr};
    struct error err;
    bool passed = save_kit_check(&kit, &err) == status_ok;
    if (!passed) fprintf(stderr, "the kit: %s\n", err.text);
    CHECK(passed);
}

static size_t read_count(str dir) {
    struct fzt_strings got = {0};
    fzta_overruns_read(dir, &got);
    size_t n = got.len;
    fzt_strings_drop(&got);
    return n;
}

static void each_folder_keeps_its_own_marks(void) {
    CHECK(read_count(STR("one")) == 0);
    struct fzt_strings two = {0};
    fzt_strings_push(&two, STR("a"));
    fzt_strings_push(&two, STR("b"));
    fzta_overruns_keep(STR("one"), &two);
    struct fzt_strings single = {0};
    fzt_strings_push(&single, STR("c"));
    fzta_overruns_keep(STR("two"), &single);
    CHECK(read_count(STR("one")) == 2);
    CHECK(read_count(STR("two")) == 1);
    struct fzt_strings got = {0};
    fzta_overruns_read(STR("two"), &got);
    CHECK(got.len == 1 && str_eq(buf_str(&got.items[0]), STR("c")));
    fzt_strings_drop(&got);
    // A folder's marks all cleared leaves the others.
    struct fzt_strings none = {0};
    fzta_overruns_keep(STR("one"), &none);
    CHECK(read_count(STR("one")) == 0);
    CHECK(read_count(STR("two")) == 1);
    fzt_strings_drop(&two);
    fzt_strings_drop(&single);
}

static void what_the_sync_said_is_kept_beside_the_marks(void) {
    CHECK(!fzta_no_menu_said());
    fzta_no_menu_say(true);
    CHECK(fzta_no_menu_said() && read_count(STR("two")) == 1);
    struct fzt_strings none = {0};
    fzta_overruns_keep(STR("two"), &none);
    CHECK(fzta_no_menu_said());
    fzta_no_menu_say(false);
    CHECK(!fzta_no_menu_said());
}

int main(void) {
    platform_saves_dir_for_test();
    the_kit();
    each_folder_keeps_its_own_marks();
    what_the_sync_said_is_kept_beside_the_marks();
    return check_end("save_test");
}
