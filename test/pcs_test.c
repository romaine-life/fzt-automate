// The menu's trees from another PC with the first one off (backend plan 5.2's "done when"): two PCs that hold
// fzt-automate's database and the PC that only votes, a backend of three in this process under ix/house's simulation.
// The first PC leads and menu-save's put keeps a tree. Then the first PC is off, as a power cut leaves it: its member
// ended with no word, its host stopped. The second PC, over its own line, gets the tree as saved, and a put there on
// its version is kept. The backend's members are ix/language's, for tests (language/test_backend.h).
#include "../src/brought.h"
#include "../src/fzta.h"
#include "check.h"

#include <house.h>
#include <house_backend.h>
#include <language/backend.h>
#include <language/test_backend.h>
#include <platform.h>
#include <sqlite3.h>
#include <stdio.h>

#include "fzta_trees.h"

#include "fzta_records/records.h"

// ---- a PC: its house's member, fzt-automate's database open on its copy, and its line

struct pc {
    struct buf dir;
    struct house_host *host; // nullptr once it is off
    struct lang_db *db;
    struct lang_trio *t;
};

static struct pc pcs[LANG_TRIO_COPIES];

static void must(enum status s, const struct error *err) {
    if (s != status_ok) {
        fault("pcs_test: %s", err->text);
    }
}

static void pc_up(struct pc *p, struct lang_trio *t, uint32_t at) {
    *p = (struct pc){.t = t};
    struct buf temp;
    buf_init(&temp, alloc_heap());
    buf_init(&p->dir, alloc_heap());
    platform_temp_dir(&temp);
    char leaf[48];
    (void)snprintf(leaf, sizeof leaf, "fzta-pcs-%u-%u", (unsigned)platform_process_id(), at);
    platform_path_join(&p->dir, buf_str(&temp), str_from(leaf));
    buf_drop(&temp);
    struct error err;
    (void)platform_dir_remove_all(buf_str(&p->dir), &err);
    must(platform_dir_create_all(buf_str(&p->dir), &err), &err);
    struct house_host_options o = {.dir = buf_str(&p->dir)};
    static const uint32_t ids[] = {0};
    house_raft_options_default(&o.raft, 0, ids, 1);
    o.raft.heartbeat = 10;
    o.raft.election_min = 20;
    o.raft.election_max = 40;
    must(house_host_start(alloc_heap(), &o, &p->host, &err), &err);
    const struct lang_db_options options = {.tables = &fzta_rec_records_tables, .backend = &t->of[at].kept};
    must(lang_db_open(p->host, &options, &p->db, &err), &err);
    must(fzta_rec_records_declare(p->host, &err), &err);
}

static void pc_off(struct pc *p) {
    struct error err;
    must(lang_db_close(p->db, &err), &err);
    house_host_stop(p->host);
    p->host = nullptr;
    p->db = nullptr;
}

static void pc_drop(struct pc *p) {
    if (p->host != nullptr) {
        pc_off(p);
    }
    struct error err;
    (void)platform_dir_remove_all(buf_str(&p->dir), &err);
    buf_drop(&p->dir);
}

// As ix/roles' carrier does: the bytes to this PC, then to whichever PC leads, until an answer is given.
STATUS static enum status pc_carry(void *ctx, str ask, struct retry_stop *stop, struct buf *answer, struct error *err) {
    (void)stop;
    struct pc *p = ctx;
    struct pc *to = p;
    for (uint32_t tries = 0; tries < 200; tries++) {
        struct buf why;
        buf_init(&why, alloc_heap());
        enum lang_answer_end end = lang_answer(to->host, ask, answer, &why);
        buf_drop(&why);
        if (end == lang_answer_given) {
            return status_ok;
        }
        if (answer->len > 0) {
            error_set(err, "bytes were given with no answer");
            return status_failed;
        }
        to = &pcs[lang_trio_leads(p->t)];
    }
    error_set(err, "no PC answers");
    return status_failed;
}

STATUS static enum status pc_follow(void *ctx, str follow, bool lost, struct retry_stop *stop, struct buf *told,
                                    struct error *err) {
    struct pc *p = ctx;
    return lost ? status_ok : lang_answer_follow(p->host, follow, stop, told, err);
}

static struct lang_line pc_line(struct pc *p) {
    return lang_line_to((struct lang_carrier){.carry = pc_carry, .follow = pc_follow, .ctx = p});
}

#define BOOKMARKS "[{\"name\":\"Forgejo\",\"url\":\"https://forgejo.example\"},{\"name\":\"back\",\"ref\":\"me-menu\"}]"

static bool has(str text, const char *part) {
    return str_find(text, str_from(part)) < text.len;
}

static void the_trees_are_there_from_another_pc_with_the_first_off(void) {
    struct lang_trio *b = lang_trio_new(53, &fzta_rec_records_tables, true);
    for (uint32_t i = 0; i < LANG_TRIO_COPIES; i++) {
        pc_up(&pcs[i], b, i);
    }
    lang_trio_lead(b, 0); // the first leads, so its end is felt
    struct error err;
    fzta_brought_from(pcs[0].host); // nothing of fzt-automate's from before on it

    // On the first PC: the menu and its bookmarks saved, as menu-save saves them.
    fzta_trees_line_set(pc_line(&pcs[0]));
    int64_t v = 0;
    must(fzta_trees_put_id(STR("me-menu"), STR("[{\"name\":\"links\",\"ref\":\"me-bookmarks\"}]"), 0, &v, &err), &err);
    must(fzta_trees_put_id(STR("me-bookmarks"), STR(BOOKMARKS), 0, &v, &err), &err);
    CHECK(v == 1);

    // The first PC off: its member says nothing to the others.
    pc_off(&pcs[0]);
    lang_trio_off(b, 0);
    CHECK(lang_trio_leads(b) == 1U);

    // On the second PC: the bookmarks are there as saved, and a put there on their version is kept.
    fzta_trees_line_set(pc_line(&pcs[1]));
    struct buf json;
    buf_init(&json, alloc_heap());
    CHECK(fzta_trees_get(fzta_tree_bookmarks, &json, &v, &err) == status_ok && v == 1);
    CHECK(has(buf_str(&json), "\"url\":\"https://forgejo.example\""));
    CHECK(has(buf_str(&json), "\"ref\":\"me-menu\""));
    must(fzta_trees_put(fzta_tree_bookmarks, STR("[]"), 1, &v, &err), &err);
    CHECK(v == 2);
    CHECK(fzta_trees_put(fzta_tree_bookmarks, STR("[]"), 1, &v, &err) == status_failed);
    CHECK(has(error_text(&err), FZTA_TREES_CONFLICT));
    buf_drop(&json);

    fzta_brought_from(nullptr);
    fzta_trees_line_set((struct lang_line){});
    for (uint32_t i = 0; i < LANG_TRIO_COPIES; i++) {
        pc_drop(&pcs[i]);
    }
    lang_trio_drop(b);
    (void)sqlite3_shutdown(); // what SQLite keeps for the process, given back
}

int main(void) {
    the_trees_are_there_from_another_pc_with_the_first_off();
    return check_end("pcs_test");
}
