// The menu's trees in a database of a test's own (fzta_trees.h), for the tests of whoever reads or puts them: needs
// ix/language's test_backend.h beside it.
#ifndef FZTA_TREES_HOUSE_H
#define FZTA_TREES_HOUSE_H

#include <house.h>
#include <language/database.h>

// The trees' tables, for the database a test opens (language/test_backend.h's lang_alone_start).
extern const struct lang_tables fzta_rec_records_tables;

// The trees' records declared in the database h was opened with, and asked there; nullptr: nobody's (src/backend.c).
void fzta_trees_at(struct house_host *h);

#endif
