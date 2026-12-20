// fzt-automate: the at menu, and the world's menu service (Go: app/fzt-automate). It loads its
// menu cache from a config folder, presents the tree picker, and runs or prints the pick.
//
//     fzt-automate
//     fzt-automate --title "What would you like to do?"
//     fzt-automate --sync    # the menu from ix's records into the cache, without the picker
//     fzt-automate <built-in> [arguments]
//
// In the world it is the fzt-automate role: fzta_run for `fzt-automate ...` typed in the shell, fzta_run_as for a
// built-in reached by its own name (`lights off`). Its menu app (fzta_menu_app) runs with the world, in the one
// process, and draws the popups' menus and the main menu. What ix's own code opens of it is a run, typed (an AppRun;
// kb ix-names-concepts-not-words), never its words (fzta_typed_in): the menu in a tab of its own, every pick run there
// (Ctrl+T A), the main menu (Ctrl+B, Alt+Tab, drawn by the menu app), launch-claude, launch-codex and work-on-app.
#ifndef FZTA_AUTOMATE_H
#define FZTA_AUTOMATE_H

#include <stddef.h>

#include <base.h>
#include <language.h>

// The role's name in the world.
#define FZTA_ROLE "fzt-automate"

// Where a run was started in the world's process (ix.exe's entry_start): the native pane it is the
// program of, if any. A role started from another app's pane (by the shell) is in none, though that
// pane is its World's caller, so only this says which pane is the run's own to respawn.
struct fzta_start {
    bool has_pane;
    uint32_t pane;
};

// The role: args are the count words that follow the role's name; the exit code.
int fzta_run(const str *args, size_t count);
// fzta_run started as start says.
int fzta_run_in(const struct fzta_start *start, const str *args, size_t count);
// A built-in reached by its own name: name is what the process was started by.
int fzta_run_as(str name, const str *args, size_t count);
// fzta_run_as started as start says.
int fzta_run_as_in(const struct fzta_start *start, str name, const str *args, size_t count);
// A run of fzt-automate's started typed (FztAutomateMenu, FztAutomateLaunchClaude, FztAutomateLaunchCodex,
// FztAutomateWorkOnApp), as start says: its exit code.
int fzta_typed_in(const struct fzta_start *start, const struct lang_app_run *run);
// A pane a build before ran fzt-automate in by its words (args, after its name: --run, launch-claude [folder],
// launch-codex [folder], work-on-app claude|codex [@N]): their run, read once, as a new run from a; nullptr for any
// other words (Nelson's menu rows', which stay his).
struct lang_app_run *fzta_carry(struct allocator *a, const str *args, size_t count, str cwd);
// The menu app, on its World's thread (entry's with_world app): opens a menu channel on w and draws
// each menu the sessions role sends it, each in its popup, until the core ends the channel. Its
// exit code: 0, or 1 when it couldn't open the channel.
int fzta_menu_app(struct lang_world *w);
// fzt-automate as its own program, for this repo's tests: argv[0] first. A program named for a
// built-in runs it.
int fzta_main_argv(const str *argv, size_t count);

#endif
