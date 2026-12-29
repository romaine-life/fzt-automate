// The menu's trees, fzt-automate's records (fzt-automate.tree, gen/fzta_records/records.proto), at
// fzt-frontend (ix/outside src/menu_line.c), as text for an editor: menu-save's get and put.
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

// Which tree: the menu (the one tree whose id ends in -menu), or its owner's bookmarks (<owner>-bookmarks).
enum fzta_tree : uint8_t {
    fzta_tree_menu,
    fzta_tree_bookmarks,
};

// What a put says when the tree was saved since base_version was read.
#define FZTA_TREES_CONFLICT "the tree changed since this copy was read: get it again and redo the edit"

// The tree as text, appended to json, and its version (0 and [] for a tree never saved).
STATUS enum status fzta_trees_get(enum fzta_tree which, struct buf *json, int64_t *version, struct error *err);
// Saves json as the tree's next version after base_version, which must be its version now, and sets *version to the
// one saved. A key the records don't hold, a value of the wrong kind, or (the menu's) an action whose quote is never
// closed refuses it whole.
STATUS enum status fzta_trees_put(enum fzta_tree which, str json, int64_t base_version, int64_t *version,
                                  struct error *err);
// fzta_trees_put for the tree of that id.
STATUS enum status fzta_trees_put_id(str id, str json, int64_t base_version, int64_t *version, struct error *err);
// What the trees are asked over (language/line.h): ix/ix's main gives it fzt-frontend (ix/outside's outside_line); until
// then a get or a put fails, saying there is no line.
void fzta_trees_line_set(struct lang_line line);
#endif
