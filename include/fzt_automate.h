// fzt-automate: the at menu, and the world's menu service (Go: app/fzt-automate). It loads its
// menu cache from a config folder, presents the tree picker, and runs or prints the pick.
//
//     fzt-automate
//     fzt-automate --title "What would you like to do?"
//     fzt-automate --sync    # pull the menu into the cache, without the picker
//     fzt-automate --run     # the menu as a tab's program (Ctrl+T Ctrl+A)
//     fzt-automate --popup --tab @3 --client /dev/pty0 [--open tmux] < rows
//     fzt-automate <built-in> [arguments]
//
// In the world it is the fzt-automate role: fzta_run for `ix fzt-automate ...`, fzta_run_as for a
// built-in reached by its own name (`ix lights off`). Its menu app (fzta_menu_app) runs with the
// world, in the one process, and draws the popups' menus.
#ifndef FZTA_AUTOMATE_H
#define FZTA_AUTOMATE_H

#include <stddef.h>

#include <base.h>
#include <language.h>

// The role's name in the world.
#define FZTA_ROLE "fzt-automate"

// The role: args are the count words that follow the role's name; the exit code.
int fzta_run(const str *args, size_t count);
// A built-in reached by its own name: name is what the process was started by.
int fzta_run_as(str name, const str *args, size_t count);
// The menu app, on its World's thread (entry's with_world app): opens a menu channel on w and draws
// each menu the sessions role sends it, each in its popup, until the core ends the channel. Its
// exit code: 0, or 1 when it couldn't open the channel.
int fzta_menu_app(struct lang_world *w);
// fzt-automate as its own program, for this repo's tests: argv[0] first. A program named for a
// built-in runs it.
int fzta_main_argv(const str *argv, size_t count);

#endif
