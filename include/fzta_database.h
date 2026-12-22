// fzt-automate's database (backend plan 5.2): the menu's trees, kept by ix's backend on the PCs that hold its
// databases. Opened as ix starts, as the kb's is (ix/kb's kb_database.h); every PC asks it by its named calls
// alone (fzta_trees.h's fzta_trees_line_set).
#ifndef FZTA_DATABASE_H
#define FZTA_DATABASE_H

#include <base.h>
#include <house.h>
#include <language/backend.h>
#include <language/database.h>

// fzt-automate's database declared for the backend, on every one of its PCs alike: kept->database goes in the list the
// PC's member is started with (ix/house's house_backend_pc_config). kept is the caller's, and stays where it is.
STATUS enum status fzta_database_init(struct lang_backend *kept, struct error *err);

// Opens this PC's copy of it at host's member, once the backend serves (house_backend_pc_serves): from then on
// fzt-automate's calls are answered here. *out is lang_db_close's, before the host is stopped.
STATUS enum status fzta_database_open(struct house_host *host, struct lang_backend *kept, struct lang_db **out,
                                      struct error *err);

#endif
