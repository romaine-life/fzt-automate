// The menu from fzt-automate's database (trees.c, backend.c), on a house of the test's own: the menu fzt's loader
// reads, its refs read in as fzt-frontend read them, the cache written from them, a tree as text for menu-save, saved
// again on its version only, a birth's trees put in from the file it wrote, and those on the house's log from before
// brought in with nothing having read them, and left there.
#include "../src/brought.h"
#include "../src/fzta.h"
#include "check.h"

#include <house.h>
#include <platform.h>
#include <sqlite3.h>

#include "fzta_trees.h"

#include "fzta_old/records.h"
#include "fzta_records/types.h"

#include <platform/file.h>
#include <wad.h>
#include <wad_born.h>

#define MENU                                                                                                           \
    "[{\"name\":\"shows\",\"action\":\"launch 'Shows' tool:shows/shows-desktop.exe\"},"                               \
    "{\"name\":\"mail\",\"action\":\"system:mail tool:tuimail\",\"tags\":[\"app\"]},"                                 \
    "{\"name\":\"Tools\",\"description\":\"made here\",\"children\":[{\"name\":\"build\",\"quick\":true}]},"          \
    "{\"name\":\"links\",\"ref\":\"me-bookmarks\"},"                                                                    \
    "{\"name\":\"gone\",\"ref\":\"no-such-tree\"}]"
#define BOOKMARKS                                                                                                      \
    "[{\"name\":\"Forgejo\",\"url\":\"https://forgejo.example\"},{\"name\":\"empty\",\"children\":[]},"               \
    "{\"name\":\"back\",\"ref\":\"me-menu\"}]"

static bool has(str text, const char *part) {
    return str_find(text, str_from(part)) < text.len;
}

// The item named name in items, or nullptr.
static const struct fzt_item *item_named(const struct fzt_items *items, const char *name) {
    for (size_t i = 0; i < items->len; i++) {
        const struct fzt_item *it = &items->items[i];
        if (it->fields.len > 0 && str_eq(buf_str(&it->fields.items[0]), str_from(name))) return it;
    }
    return nullptr;
}

static void a_house_with_no_menu_says_so(void) {
    struct buf yaml = FZTA_BUF;
    struct fzta_cause c = {0};
    size_t count = 0;
    int64_t version = 0;
    CHECK(fzta_trees_menu_yaml(&yaml, &count, &version, &c) == status_failed);
    struct buf text = FZTA_BUF;
    fzta_cause_text(&c, &text);
    CHECK(has(buf_str(&text), "ix holds no menu"));
    buf_drop(&text);
    fzta_cause_drop(&c);
    buf_drop(&yaml);
}

static void the_menu_is_read_with_its_refs_read_in(str dir) {
    int64_t v = 0;
    struct error err;
    CHECK(fzta_trees_put_id(STR("me-menu"), STR(MENU), 0, &v, &err) == status_ok && v == 1);
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR(BOOKMARKS), 0, &v, &err) == status_ok && v == 1);
    struct fzta_cause c = {0};
    size_t count = 0;
    int64_t version = 0;
    CHECK(fzta_records_sync_menu(dir, &count, &version, &c) == status_ok);
    CHECK(count == 5 && version == 1);
    struct buf path = FZTA_BUF;
    struct buf yaml = FZTA_BUF;
    platform_path_join(&path, dir, STR(FZTA_MENU_CACHE_FILE));
    CHECK(platform_file_read(buf_str(&path), &yaml, &err) == status_ok);
    struct fzt_items items = {0};
    CHECK(fzt_load_yaml(buf_str(&yaml), &items, &err) == status_ok);
    const struct fzt_item *shows = item_named(&items, "shows");
    CHECK(shows != nullptr && str_eq(buf_str(&shows->action_target), STR("launch 'Shows' tool:shows/shows-desktop.exe")));
    const struct fzt_item *build = item_named(&items, "build");
    CHECK(build != nullptr && build->depth == 1 && build->quick);
    // The ref is the bookmarks tree, its entries in the links folder; the tree's empty folder is left out.
    const struct fzt_item *links = item_named(&items, "links");
    const struct fzt_item *forgejo = item_named(&items, "Forgejo");
    CHECK(links != nullptr && links->has_children);
    CHECK(forgejo != nullptr && forgejo->depth == 1 && str_eq(buf_str(&forgejo->action_kind), STR("url")));
    CHECK(item_named(&items, "empty") == nullptr);
    // The bookmarks' ref back to the menu reads it in once more, and inside that, the links are their label alone.
    CHECK(item_named(&items, "back") != nullptr && item_named(&items, "back")->has_children);
    size_t named_links = 0;
    for (size_t i = 0; i < items.len; i++) {
        const struct fzt_item *it = &items.items[i];
        if (it->fields.len > 0 && str_eq(buf_str(&it->fields.items[0]), STR("links"))) {
            named_links++;
            if (it->depth > 0) CHECK(!it->has_children);
        }
    }
    CHECK(named_links == 2);
    // A ref to a tree ix hasn't is its label alone.
    const struct fzt_item *gone = item_named(&items, "gone");
    CHECK(gone != nullptr && !gone->has_children);
    // The cache is the records' menu, so it isn't behind them.
    bool stale = true;
    CHECK(fzta_check_menu_stale(dir, &stale, &c) == status_ok && !stale);
    fzt_items_drop(&items);
    buf_drop(&yaml);
    buf_drop(&path);
    fzta_cause_drop(&c);
}

static void a_tree_is_text_for_menu_save_and_saved_on_its_version(str dir) {
    struct buf json = FZTA_BUF;
    int64_t version = 0;
    struct error err;
    CHECK(fzta_trees_get(fzta_tree_bookmarks, &json, &version, &err) == status_ok && version == 1);
    // Refs as refs, a folder with nothing in it kept as one.
    CHECK(has(buf_str(&json), "\"ref\":\"me-menu\""));
    CHECK(has(buf_str(&json), "\"children\":[]"));
    int64_t saved = 0;
    CHECK(fzta_trees_put(fzta_tree_bookmarks, buf_str(&json), 0, &saved, &err) == status_failed);
    CHECK(has(error_text(&err), FZTA_TREES_CONFLICT));
    CHECK(fzta_trees_put(fzta_tree_bookmarks, STR("[{\"name\":\"x\",\"colour\":\"red\"}]"), 1, &saved, &err) ==
          status_failed);
    CHECK(has(error_text(&err), "\"colour\" is a key the menu's records don't hold"));
    CHECK(fzta_trees_put(fzta_tree_menu, STR("[{\"name\":\"t\",\"children\":[{\"name\":\"q\",\"action\":\"x 'y\"}]}]"),
                         1, &saved, &err) == status_failed);
    CHECK(has(error_text(&err), "/t/q: a quote in its action is never closed"));
    CHECK(fzta_trees_put(fzta_tree_bookmarks, STR("[{\"name\":\"Forgejo\",\"url\":\"https://forgejo.example\"}]"), 1,
                         &saved, &err) == status_ok);
    CHECK(saved == 2);
    // A bookmarks save is a ref's tree's: the cache is behind it.
    bool stale = false;
    struct fzta_cause c = {0};
    CHECK(fzta_check_menu_stale(dir, &stale, &c) == status_ok && stale);
    fzta_cause_drop(&c);
    buf_drop(&json);
}

// A birth's trees, in the file it wrote as genesis seeds it (ix/wad's wad_born.h): each put where there is none of
// that id or an older one, the file then gone.
static void a_births_trees_are_put_in(struct house_host *house, str root) {
    fzta_trees_at(house); // a fresh database
    struct error err;
    int64_t v = 0;
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 0, &v, &err) == status_ok && v == 1);
    struct buf born = FZTA_BUF, path = FZTA_BUF, part = FZTA_BUF, bytes = FZTA_BUF;
    platform_path_join(&born, root, STR("born"));
    CHECK(platform_dir_create_all(buf_str(&born), &err) == status_ok);
    platform_path_join(&path, buf_str(&born), STR(WAD_BORN_FZTA_TREE));
    wad_records_write(STR("fzt-automate"), 1, STR(""), &part);
    const struct fzta_rec_tree trees[] = {
        {.id = STR("me-old"), .version = 4, .updated_at = STR("2026-11-01T09:00:00.000Z")},
        {.id = STR("me-bookmarks"), .version = 9, .updated_at = STR("2026-11-01T09:00:00.000Z")}, // saved since
    };
    for (size_t i = 0; i < 2; i++) {
        buf_clear(&bytes);
        lang_encode(&fzta_rec_tree_desc, &trees[i], &bytes);
        wad_record_write(trees[i].id, 0, buf_str(&bytes), &part);
    }
    CHECK(platform_file_write(buf_str(&path), buf_str(&part), &err) == status_ok);
    size_t brought = 0;
    CHECK(fzta_trees_born(buf_str(&born), &brought, &err) == status_ok);
    CHECK(brought == 1 && !platform_file_exists(buf_str(&path)));
    // me-old is there at its version; the bookmarks saved since stay as saved.
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[]"), 0, &v, &err) == status_failed);
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[]"), 4, &v, &err) == status_ok && v == 5);
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 1, &v, &err) == status_ok && v == 2);
    CHECK(fzta_trees_born(buf_str(&born), &brought, &err) == status_ok && brought == 0);
    buf_drop(&bytes);
    buf_drop(&part);
    buf_drop(&path);
    buf_drop(&born);
}

// The trees on the house's log from before the database, brought in as ix starts, before anything reads one: each where
// there is none of its id or an older one, and left on the log. The next start's bring puts nothing.
static void the_trees_on_the_log_are_brought_in_unread(struct house_host *house) {
    fzta_trees_at(house); // a fresh database
    struct error err;
    int64_t v = 0;
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 0, &v, &err) == status_ok && v == 1);
    CHECK(fzta_old_records_declare(house, &err) == status_ok);
    const struct fzta_old_tree before[] = {
        {.id = STR("me-old"), .version = 4, .updated_at = STR("2026-11-01T09:00:00.000Z")},
        {.id = STR("me-bookmarks"), .version = 9, .updated_at = STR("2026-11-01T09:00:00.000Z")}, // saved since
    };
    for (size_t i = 0; i < 2; i++) {
        uint64_t at = 0;
        CHECK(fzta_old_tree_put(house, &before[i], &at, nullptr, &err) == status_ok);
    }
    fzta_brought_from(house);
    CHECK(fzta_trees_bring(&err) == status_ok);
    // me-old is there at its version, and the bookmarks saved since are as saved.
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[]"), 4, &v, &err) == status_ok && v == 5);
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 1, &v, &err) == status_ok && v == 2);
    // The next start: both were saved since, and stay so.
    fzta_brought_from(house);
    CHECK(fzta_trees_bring(&err) == status_ok);
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[]"), 5, &v, &err) == status_ok && v == 6);
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 2, &v, &err) == status_ok && v == 3);
    struct fzta_rec_tree same = {.id = STR("me-old"), .version = 4, .updated_at = STR("2026-11-01T09:00:00.000Z")};
    uint32_t put = 9;
    CHECK(fzta_ask_bring(&same, 1, &put, &err) == status_ok && put == 0);
    struct fzta_old_tree left = {};
    uint64_t at = 0;
    CHECK(fzta_old_tree_get(house, alloc_heap(), STR("me-old"), &left, &at, &err) == status_ok && at > 0);
    CHECK(left.version == 4);
    fzta_old_tree_clear(alloc_heap(), &left);
    fzta_brought_from(nullptr);
}

int main(void) {

    struct buf temp = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    struct buf root = FZTA_BUF;
    struct buf home = FZTA_BUF;
    struct buf cache = FZTA_BUF;
    platform_temp_dir(&temp);
    buf_format(&leaf, "fzta-trees-%u", (unsigned)platform_process_id());
    platform_path_join(&root, buf_str(&temp), buf_str(&leaf));
    platform_path_join(&home, buf_str(&root), STR("house"));
    platform_path_join(&cache, buf_str(&root), STR("menu"));
    struct error err;
    (void)platform_dir_remove_all(buf_str(&root), &err);
    CHECK(platform_dir_create_all(buf_str(&cache), &err) == status_ok);
    struct house_host_options opt = {.dir = buf_str(&home)};
    static const uint32_t ids[] = {0};
    house_raft_options_default(&opt.raft, 0, ids, 1);
    opt.raft.heartbeat = 10;
    opt.raft.election_min = 20;
    opt.raft.election_max = 40;
    struct house_host *house = nullptr;
    if (house_host_start(alloc_heap(), &opt, &house, &err) != status_ok) {
        fprintf(stderr, "the house didn't start: %s\n", err.text);
        return 1;
    }
    fzta_trees_at(house);
    a_house_with_no_menu_says_so();
    the_menu_is_read_with_its_refs_read_in(buf_str(&cache));
    a_tree_is_text_for_menu_save_and_saved_on_its_version(buf_str(&cache));
    a_births_trees_are_put_in(house, buf_str(&root));
    the_trees_on_the_log_are_brought_in_unread(house);
    fzta_trees_at(nullptr);
    house_host_stop(house);
    (void)sqlite3_shutdown(); // what SQLite keeps for the process, given back
    (void)platform_dir_remove_all(buf_str(&root), &err);
    buf_drop(&cache);
    buf_drop(&home);
    buf_drop(&root);
    buf_drop(&leaf);
    buf_drop(&temp);
    return check_end("trees_test");
}
