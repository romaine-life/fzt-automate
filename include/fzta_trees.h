// The menu's trees, fzt-automate's records (fzt-automate.tree, gen/fzta_records/records.proto) in its database, which
// ix's backend keeps (backend plan 5.2), as text for an editor: menu-save's get and put. A birth's wad brings them,
// read from fzt-frontend outside ix (kb absorbed-systems-during-genesis), and so does a release with --bring; ix never asks
// fzt-frontend. A tree changed here is kept when fzt-frontend's are brought again (kb keep-ix-changes-across-a-birth).
//
// A tree as text is fzt-frontend's JSON for it: a list of entries, each an object of the keys the records hold (name,
// description, url, action, input, hidden, quick, tags, children, ref), a ref as a ref, never read in.
//
//     struct buf json;            // [{"name":"links","ref":"me-bookmarks"}, ...]
//     int64_t version = 0;
//     fzta_trees_get(fzta_tree_menu, &json, &version, &err);
//     ... edit ...
//     fzta_trees_put(fzta_tree_menu, buf_str(&json), version, &version, &err);  // FZTA_TREES_CONFLICT if it moved
#ifndef FZTA_TREES_H
#define FZTA_TREES_H

#include <base.h>
#include <house.h>
#include <language/line.h>
#include <wad_born.h>

// Which tree: the menu (the one tree whose id ends in -menu), or its owner's bookmarks (<owner>-bookmarks).
enum fzta_tree : uint8_t {
    fzta_tree_menu,
    fzta_tree_bookmarks,
};

// What a put says when the tree was saved since base_version was read.
#define FZTA_TREES_CONFLICT "the tree changed since this copy was read: get it again and redo the edit"

// The tree as text, appended to json, and its version (0 and [] for a tree never saved), from fzt-automate's
// database (backend plan 5.2), asked by its calls.
STATUS enum status fzta_trees_get(enum fzta_tree which, struct buf *json, int64_t *version, struct error *err);
// Saves json as the tree's next version after base_version, which must be its version now, and sets *version to the
// one saved. A key the records don't hold, a value of the wrong kind, or (the menu's) an action whose quote is never
// closed refuses it whole.
STATUS enum status fzta_trees_put(enum fzta_tree which, str json, int64_t base_version, int64_t *version,
                                  struct error *err);
// fzta_trees_put for the tree of that id.
STATUS enum status fzta_trees_put_id(str id, str json, int64_t base_version, int64_t *version, struct error *err);
// What the trees are asked over (language/line.h): ix/ix's main gives it the calls home, as it gives the kb's; until
// then a get or a put fails, saying there is no line.
void fzta_trees_line_set(struct lang_line line);
// The trees a birth, or a release with --bring (ix/wad's wad_bring.h), brought in the file it wrote in born
// (<home>\house\born\fzt-automate.tree, ix/wad's wad_born.h), put over fzt-automate's line, each where there is none of
// its id, or fzt-frontend's own older one that nobody saved in ix since; the file is removed once all of it is in. *came
// counts them, and names each tree changed in ix, which stays. From any PC, which each has its own file; one refused, or
// not reached, stays for the next try.
STATUS enum status fzta_trees_born(str born, struct wad_born_came *came, struct error *err);
// The trees on the house's log from before the database, each put where there is none of its id or one saved before it,
// once a run, and left where they are (src/brought.c): ix/ix's main has it done at every start, once this PC's copy of the
// log is whole, and tried again until it is done; ix.log then says how many lay there and how many were put. Fails, with
// why, while it can't be done.
STATUS enum status fzta_trees_bring(struct error *err);
// A test's own house, the trees' database opened on it in memory and asked there; nullptr: closed again
// (src/backend.c).
void fzta_trees_at(struct house_host *h);

#endif
