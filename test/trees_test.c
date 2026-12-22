// The menu from fzt-automate's database (trees.c, backend.c), on a house of the test's own: the menu fzt's loader
// reads, its refs read in as fzt-frontend read them, the cache written from them, a tree as text for menu-save, saved
// again on its version only, fzt-frontend's trees put in from a file and ix's own kept.
#include "../src/fzta.h"
#include "check.h"

#include <house.h>
#include <platform.h>
#include <sqlite3.h>

#include "fzta_trees.h"

#include "fzta_records/types.h"

#include <platform/file.h>
#include <retry.h>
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
    CHECK(has(buf_str(&text), "ix has no menu yet") && c.no_menu);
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

// Trees as a birth or a release wrote them into born, loaded: what came of them, in came (made here).
static void born_of(str born, const struct fzta_rec_tree *trees, size_t count, struct wad_born_came *came) {
    struct buf path = FZTA_BUF, part = FZTA_BUF, bytes = FZTA_BUF;
    struct error err;
    platform_path_join(&path, born, STR(WAD_BORN_FZTA_TREE));
    wad_records_write(STR("fzt-automate"), 1, STR(""), &part);
    for (size_t i = 0; i < count; i++) {
        buf_clear(&bytes);
        lang_encode(&fzta_rec_tree_desc, &trees[i], &bytes);
        wad_record_write(trees[i].id, 0, buf_str(&bytes), &part);
    }
    CHECK(platform_file_write(buf_str(&path), buf_str(&part), &err) == status_ok);
    wad_born_came_init(came);
    CHECK(fzta_trees_born(born, came, &err) == status_ok);
    CHECK(came->records == count && !platform_file_exists(buf_str(&path)));
    buf_drop(&bytes);
    buf_drop(&part);
    buf_drop(&path);
}

// fzt-frontend's trees, in the file a birth or a release wrote (ix/wad's wad_born.h): each put where there is none of that
// id, a later one over fzt-frontend's own of before; one saved in ix stays, though the outside one is later, and is said.
static void outside_trees_are_put_and_ixs_own_kept(struct house_host *house, str root) {
    fzta_trees_at(house); // a fresh database
    struct error err;
    int64_t v = 0;
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[{\"name\":\"ix's\"}]"), 0, &v, &err) == status_ok && v == 1);
    struct buf born = FZTA_BUF;
    platform_path_join(&born, root, STR("born"));
    CHECK(platform_dir_create_all(buf_str(&born), &err) == status_ok);
    struct fzta_rec_entry one = {.name = STR("one")}, two = {.name = STR("two")}, three = {.name = STR("three")};
    struct fzta_rec_tree trees[] = {
        {.id = STR("me-old"), .version = 4, .updated_at = STR("2026-11-01T09:00:00.000Z"), .entries = {&one, 1}},
        {.id = STR("me-bookmarks"), .version = 9, .updated_at = STR("2099-01-01T09:00:00.000Z"), .entries = {&one, 1}},
    };
    // me-old is put; the bookmarks saved in ix stay, though the outside ones are later.
    struct wad_born_came came;
    born_of(buf_str(&born), trees, 2, &came);
    CHECK(came.put == 1 && came.same == 0 && came.kept == 1);
    CHECK(str_eq(buf_str(&came.said), STR("kept ix's own: me-bookmarks, the outside one is of 2099-01-01T09:00:00.000Z\n")));
    wad_born_came_drop(&came);
    // The same again puts nothing.
    born_of(buf_str(&born), trees, 2, &came);
    CHECK(came.put == 0 && came.same == 1 && came.kept == 1);
    wad_born_came_drop(&came);
    // Changed outside alone: the later one takes its place.
    trees[0] = (struct fzta_rec_tree){
        .id = STR("me-old"), .version = 5, .updated_at = STR("2026-11-02T09:00:00.000Z"), .entries = {&two, 1}};
    born_of(buf_str(&born), trees, 1, &came);
    CHECK(came.put == 1 && came.kept == 0);
    wad_born_came_drop(&came);
    // Saved in ix, then changed outside later still: ix's stays.
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[{\"name\":\"mine\"}]"), 5, &v, &err) == status_ok && v == 6);
    trees[0] = (struct fzta_rec_tree){
        .id = STR("me-old"), .version = 6, .updated_at = STR("2099-01-02T09:00:00.000Z"), .entries = {&three, 1}};
    born_of(buf_str(&born), trees, 1, &came);
    CHECK(came.put == 0 && came.kept == 1);
    CHECK(has(buf_str(&came.said), "kept ix's own: me-old, the outside one is of 2099-01-02T09:00:00.000Z"));
    wad_born_came_drop(&came);
    // Made the same outside: neither is ix's own any more.
    struct fzta_rec_entry mine = {.name = STR("mine")};
    trees[0] = (struct fzta_rec_tree){
        .id = STR("me-old"), .version = 7, .updated_at = STR("2099-01-03T09:00:00.000Z"), .entries = {&mine, 1}};
    born_of(buf_str(&born), trees, 1, &came);
    CHECK(came.put == 0 && came.same == 1 && came.kept == 0);
    wad_born_came_drop(&came);
    CHECK(fzta_trees_put_id(STR("me-old"), STR("[]"), 6, &v, &err) == status_ok && v == 7); // still ix's version
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR("[]"), 1, &v, &err) == status_ok && v == 2);
    buf_drop(&born);
}

// One entry deleted for good: gone with those in it, the rest as it was, and refused once the tree has moved.
static void an_entry_is_deleted_for_good(struct house_host *house, str dir) {
    fzta_trees_at(house); // a fresh database
    struct error err;
    int64_t v = 0;
    CHECK(fzta_trees_put_id(STR("me-menu"), STR(MENU), 0, &v, &err) == status_ok);
    CHECK(fzta_trees_put_id(STR("me-bookmarks"), STR(BOOKMARKS), 0, &v, &err) == status_ok);
    struct fzta_tree_entries all = {0};
    CHECK(fzta_trees_entries(&all, &err) == status_ok);
    CHECK(all.len == 9); // the menu's six, then the bookmarks'
    if (all.len == 9) {
        CHECK(str_eq(buf_str(&all.items[2].name), STR("Tools")) && all.items[2].inside == 1);
        CHECK(str_eq(buf_str(&all.items[3].name), STR("Tools \xE2\x80\xBA build")) && all.items[3].depth == 2);
        CHECK(str_eq(buf_str(&all.items[6].name), STR("me-bookmarks \xE2\x80\xBA Forgejo")));
        CHECK(fzta_trees_forget(&all.items[3], &err) == status_ok);
        CHECK(fzta_trees_forget(&all.items[2], &err) == status_failed && has(error_text(&err), "changed meanwhile"));
        CHECK(fzta_trees_forget(&all.items[6], &err) == status_ok);
    }
    fzta_tree_entries_drop(&all);
    CHECK(fzta_trees_entries(&all, &err) == status_ok && all.len == 7);
    if (all.len == 7) CHECK(fzta_trees_forget(&all.items[2], &err) == status_ok);
    fzta_tree_entries_drop(&all);
    struct buf json = FZTA_BUF;
    CHECK(fzta_trees_get(fzta_tree_menu, &json, &v, &err) == status_ok && v == 3);
    CHECK(has(buf_str(&json), "\"shows\"") && has(buf_str(&json), "\"links\"") && !has(buf_str(&json), "Tools"));
    struct fzta_cause c = {0};
    size_t count = 0;
    CHECK(fzta_sync_menu(dir, &count, &v, &c) == status_ok && count == 4);
    fzta_cause_drop(&c);
    buf_drop(&json);
}

// The main menu open on a screen of the test's, every frame it drew kept as text.
struct opened {
    struct platform_mutex lock;
    struct retry_ready *drew;
    struct buf drawn;
    size_t last; // where the last frame starts
    const char *wanted;
    struct fzt_served screen;
    struct fzt_served_input input;
    str dir;
    str open;
};

STATUS static enum status opened_draw(void *self, const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown,
                                      struct error *err) {
    (void)err, (void)shown;
    struct opened *o = self;
    platform_mutex_lock(&o->lock);
    o->last = o->drawn.len;
    struct buf text = FZTA_BUF;
    fzt_mem_screen_snapshot(frame, &text);
    buf_put(&o->drawn, buf_str(&text));
    buf_drop(&text);
    platform_mutex_unlock(&o->lock);
    retry_ready_tell(o->drew);
    return status_ok;
}

static bool opened_has(void *self) {
    struct opened *o = self;
    platform_mutex_lock(&o->lock);
    bool there = has(buf_str(&o->drawn), o->wanted);
    platform_mutex_unlock(&o->lock);
    return there;
}

static void opened_run(void *self) {
    struct opened *o = self;
    struct fzta_menu_options options = {.title = STR("at"), .open = o->open};
    struct buf out = FZTA_BUF;
    struct buf errout = FZTA_BUF;
    (void)fzta_main_menu(&options, o->dir, STR("0\tNew tab\t\t\tnew-tab\n"), &o->screen, &out, &errout);
    CHECK(errout.len == 0);
    buf_drop(&errout);
    buf_drop(&out);
}

// Opens the menu of dir at open, waits for each of wanted to be drawn, and closes it with Escape.
static void opens_and_shows(str dir, str open, const char *const *wanted, size_t count) {
    struct opened o = {.drew = retry_ready_new(), .drawn = FZTA_BUF, .dir = dir, .open = open};
    platform_mutex_init(&o.lock);
    fzt_served_open(&o.screen, &o.input, 110, 20, (struct fzt_served_output){.self = &o, .draw = opened_draw});
    struct platform_thread *t = nullptr;
    struct error err;
    CHECK(platform_thread_start(opened_run, &o, 0, "opened menu", &t, &err) == status_ok);
    for (size_t i = 0; i < count; i++) {
        o.wanted = wanted[i];
        if (retry_ready_wait(o.drew, STR("the menu's drawing"), 10'000, nullptr, opened_has, &o, &err) != status_ok) {
            platform_mutex_lock(&o.lock);
            fprintf(stderr, "the menu never showed \"%s\"; it last drew:\n%.*s\n", wanted[i],
                    (int)(o.drawn.len - o.last), &o.drawn.ptr[o.last]);
            platform_mutex_unlock(&o.lock);
            CHECK(false);
        }
    }
    fzt_served_hang_up(&o.input);
    platform_thread_join(t);
    fzt_served_input_drop(&o.input);
    retry_ready_free(o.drew);
    platform_mutex_finish(&o.lock);
    buf_drop(&o.drawn);
}

// The menu as he meets it in an ix whose trees are empty, with a copy from before and without one; and with the trees
// come in, on the menu still showing the old copy.
static void the_menu_says_what_it_shows(struct house_host *house, str root) {
    fzta_trees_at(house); // a fresh database
    struct error err;
    struct buf dir = FZTA_BUF;
    struct buf cache = FZTA_BUF;
    platform_path_join(&dir, root, STR("opened"));
    platform_path_join(&cache, buf_str(&dir), STR(FZTA_MENU_CACHE_FILE));
    CHECK(platform_dir_create_all(buf_str(&dir), &err) == status_ok);
    // Nothing at all: what the world gives is there, the open windows for Alt+Tab too, and it says there is no menu.
    static const char *const bare[] = {"windows", "tmux", "ix has no menu yet: none was brought into it"};
    opens_and_shows(buf_str(&dir), STR(""), bare, 3);
    // A copy says it is one.
    CHECK(platform_file_write(buf_str(&cache), STR("- name: oldentry\n  action: x\n"), &err) == status_ok);
    static const char *const copy[] = {"oldentry", "a copy of the menu, from ", "ix has none of its own yet"};
    opens_and_shows(buf_str(&dir), STR(""), copy, 3);
    // One that can't be read doesn't keep the menu shut.
    CHECK(platform_file_write(buf_str(&cache), STR("- name: \"half"), &err) == status_ok);
    static const char *const torn[] = {"windows", "the saved menu can't be read"};
    opens_and_shows(buf_str(&dir), STR(""), torn, 2);
    // The trees came: the menu that opened on the old copy shows the new one, with no key pressed.
    CHECK(platform_file_write(buf_str(&cache), STR("- name: oldentry\n  action: x\n"), &err) == status_ok);
    int64_t v = 0;
    CHECK(fzta_trees_put_id(STR("me-menu"), STR("[{\"name\":\"newentry\",\"action\":\"x\"}]"), 0, &v, &err) == status_ok);
    static const char *const came[] = {"oldentry", "newentry", "the menu changed: this is the new one"};
    opens_and_shows(buf_str(&dir), STR(""), came, 3);
    buf_drop(&cache);
    buf_drop(&dir);
}

int main(void) {
    platform_saves_dir_for_test();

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
    outside_trees_are_put_and_ixs_own_kept(house, buf_str(&root));
    an_entry_is_deleted_for_good(house, buf_str(&cache));
    the_menu_says_what_it_shows(house, buf_str(&root));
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
