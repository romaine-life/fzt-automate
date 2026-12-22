// The trees on the house's log from before fzt-automate's database, and where they are read from (src/brought.c):
// apart from fzta.h, which the screens' files have, as ix/house is the backend's.
#ifndef FZTA_BROUGHT_H
#define FZTA_BROUGHT_H

#include <house.h>

// The house the trees from before are read from: a test's own (fzta_trees_at); nullptr, this PC's member. The bring
// is made again after it.
void fzta_brought_from(struct house_host *h);

#endif
