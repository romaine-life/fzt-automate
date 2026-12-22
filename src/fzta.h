// fzt-automate's own declarations, shared by its files (the Rust's crate-private items).
#ifndef FZTA_INTERNAL_H
#define FZTA_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include <authclient.h>
#include <platform.h>
#include <base.h>
#include <base/codec.h>
#include <base/dates.h>
#include <base/utf8.h>
#include <claude_call_transcripts.h>
#include <fzt.h>
#include <ixgit.h>
#include <language.h>
#include <netclient.h>
#include <tui_event.h>
#include <uniseg.h>
#include <yyjson.h>

#include <sessions/door.h>

#include "fzt_automate.h"

// A request out through the door its URL is at (doors.h), or to a test's stand-in on loopback: any other URL is
// refused (net.c).
STATUS enum status fzta_doors_send(struct netclient_client *c, const struct netclient_request *req,
                                   struct netclient_response **out, struct netclient_error *err);

#define FZTA_BUF ((struct buf){.a = alloc_heap()})

// --- Failures (the Rust's said.rs and frontend/failure.rs) --------------------------------------
//
// The Rust's Box<dyn Error> chains: a failure says what failed in words of what the person was
// doing, over the cause under it. Here a chain is its links, innermost first; its text is every
// link's, outermost first, joined by ": ", as the Rust's Display wrote it.

enum fzta_link_kind : uint8_t {
    fzta_link_detail,  // a plain error's text (the Rust's detail and plain; any other error)
    fzta_link_failure, // said.rs's Failure
    fzta_link_told,    // said.rs's Failure that is the whole account (told)
    fzta_link_menu,    // the menu frontend's Failure (frontend/failure.rs)
};

struct fzta_link {
    enum fzta_link_kind kind;
    struct buf text;
};

struct fzta_cause {
    struct fzta_link *links;
    size_t len;
    size_t cap;
    // How the outsider under it exited, once fzta_exited says so.
    bool exited;
    struct platform_exit_status exit;
    // ix has no menu of its own yet: nothing is broken, and nothing was brought.
    bool no_menu;
};

void fzta_cause_drop(struct fzta_cause *c);
bool fzta_cause_empty(const struct fzta_cause *c);
// The innermost cause, a plain error's text; c must be empty.
void fzta_detail(struct fzta_cause *c, str text);
[[gnu::format(printf, 2, 3)]] void fzta_detailf(struct fzta_cause *c, const char *format, ...);
// The innermost cause, an outsider's exit that wasn't well: its text, and the exit for the kept log.
void fzta_exited(struct fzta_cause *c, const struct platform_exit_status *exit);
// Says said over what c holds (fail), or alone when c is empty (failf).
void fzta_fail(struct fzta_cause *c, str said);
[[gnu::format(printf, 2, 3)]] void fzta_failf(struct fzta_cause *c, const char *format, ...);
// A failure whose words are the whole account: the screen shows nothing under it (told).
void fzta_told(struct fzta_cause *c, str text);
// The menu frontend's failure over c.
void fzta_menu_fail(struct fzta_cause *c, str said);
// The innermost cause's text alone, as c holds it.
str fzta_cause_root(const struct fzta_cause *c);
// The whole chain, for a log: appended to out.
void fzta_cause_text(const struct fzta_cause *c, struct buf *out);

// Go's http.StatusText for the answers the world's services give.
str fzta_status_text(uint16_t status);
// A program that ran and failed: its name, the failure, and what it printed (ran_failed). A program's output can hold
// anything of his, so it is only ever in a cause's text, never in the kept log.
void fzta_ran_failed(struct fzta_cause *c, str program, str err, str output);
// A service's answer that isn't a success, said by what it means (answered).
void fzta_answered(struct fzta_cause *c, str service, uint16_t status, str body);
// This PC's sign-in to service failed, said by its kind (sign_in_failed).
void fzta_sign_in_failed(struct fzta_cause *c, str service, const struct authclient_error *e);

// This PC's own file in the config folder, a failure whole in each line: what a program printed can hold a password, so
// this is never the kept log.
#define FZTA_FAILURE_LOG_NAME "fzt-automate.log"
// " (more in fzt-automate.log)".
void fzta_log_pointer(struct buf *out);
// What the screen shows for c (on_screen), appended to out.
void fzta_on_screen(const struct fzta_cause *c, struct buf *out);
bool fzta_has_failure(const struct fzta_cause *c);
// c as it is when it says something, else said as otherwise over it (said_or).
void fzta_said_or(struct fzta_cause *c, str otherwise);
// text with secrets redacted and cut at n bytes, appended to out.
void fzta_masked(str text, size_t n, struct buf *out);
// Writes that name failed, run in cwd (this process's folder when empty), and gives what the screen shows. The log the
// world has every app's in, kept for good, gets the name, the folder and the exit; c whole goes to dir's failure log
// alone (the config folder when dir is empty).
void fzta_log_failure(str dir, str name, str cwd, const struct fzta_cause *c, struct buf *screen);
// The same for a line that was run, which can hold what he typed: the kept log gets name, dir's failure log line.
void fzta_log_line_failure(str dir, str name, str line, str cwd, const struct fzta_cause *c, struct buf *screen);
// A line's first word, the command it runs.
str fzta_line_command(str line);
// A warning: msg in the kept log, and with its field in dir's failure log.
void fzta_log_warn(str dir, str msg, str field, str value);

// The menu frontend's words: the menu failures' said along c, or otherwise (frontend's said).
void fzta_menu_said(const struct fzta_cause *c, str otherwise, struct buf *out);
// What the screen shows for a failure of what (report).
void fzta_menu_report(str what, const struct fzta_cause *c, struct buf *out);

// --- JSON ------------------------------------------------------------------------------------------

// text read with yyjson, its memory from the heap allocator: nullptr with why on failure. The
// caller frees the document with yyjson_doc_free.
yyjson_doc *fzta_json_read(str text, yyjson_read_err *why);
// One value as compact JSON, appended to out.
void fzta_json_write(yyjson_val *v, struct buf *out);
// The heap allocator as yyjson takes one.
yyjson_alc fzta_json_alc(void);
void fzta_json_write_flags(yyjson_val *v, yyjson_write_flag flags, struct buf *out);

// --- Arguments (args.rs) ------------------------------------------------------------------------

STATUS enum status fzta_split_args(str line, struct fzt_strings *out, struct fzta_cause *err);
void fzta_quote_arg(str text, struct buf *out);
void fzta_join_args(const struct fzt_strings *args, struct buf *out);
// ${NAME} replaced by lookup's answer, appended to out.
void fzta_expand_braces(str s, void (*lookup)(void *ctx, str name, struct buf *out), void *ctx,
                        struct buf *out);
STATUS enum status fzta_expand_arg(str arg, struct buf *out, struct fzta_cause *err);
// Each word expanded; a tool:<role> among them is refused, since a role is never a program's argument.
STATUS enum status fzta_expand_args(const struct buf *args, size_t count, struct fzt_strings *out,
                                    struct fzta_cause *err);

// --- Roles (roles.rs) ---------------------------------------------------------------------------

// The role a tool:<reference> names in this build: its name in role, and whether it is one.
bool fzta_tool_role(str reference, struct buf *role);
// tool:<role> as the app itself, typed ([role]; never the world's file), for an action's program word only
// (the world runs them in a pane): true with them pushed to out, false when arg names no role.
STATUS enum status fzta_role_words(str arg, struct fzt_strings *out, bool *is_role, struct fzta_cause *err);
// The first argument after the program in a Windows command line.
void fzta_first_argument(str command_line, struct buf *out);

// --- Tools (tools.rs) ---------------------------------------------------------------------------

// tool:<name> for a name that is no role: the installed package's program, <name>.exe in
// <Program Files>\packages\<name>\current, or with file that file there, appended to out; a name with none fails in
// one line.
STATUS enum status fzta_tool_path(str name, str file, struct buf *out, struct fzta_cause *err);
// Whether path is a file in the packages folder: an installed tool's, as fzta_tool_path finds it.
bool fzta_tool_program(str path);
// Starts an installed tool's program, an outsider, with its words typed and no shell, in dir, and returns at once;
// what it prints is read and let go on a thread of its own until it exits: the outsider door's site for launch
// (c-checker's outsider_sites).
STATUS enum status fzta_tool_start(str program, const str *args, size_t count, str dir, struct error *err);
STATUS enum status fzta_tool_config_dir(str name, struct buf *out, struct fzta_cause *err);

// --- The menu, from ix's records of it (trees.c, frontend.c) -------------------------------------

#define FZTA_MENU_CACHE_FILE "menu-cache.yaml"
#define FZTA_MENU_VERSION_FILE ".menu-version"

// The menu as fzt's loader reads it, from fzt-automate's records (trees.c): appended to yaml, with how many entries
// its top holds and its version. Waits for this PC's house while ix starts.
STATUS enum status fzta_trees_menu_yaml(struct buf *yaml, size_t *count, int64_t *version, struct fzta_cause *err);
// One entry of a tree, and where it is there: what he picks one to delete from.
enum : size_t { FZTA_ENTRY_DEPTH = 32 };
struct fzta_tree_entry {
    struct buf tree;  // its tree's id
    struct buf name;  // with the folders it is in: Tools › build
    struct buf about; // what it opens or runs
    int64_t version;  // the tree's, as it was read
    size_t inside;    // how many entries are in it
    size_t depth;     // of at
    uint32_t at[FZTA_ENTRY_DEPTH];
};
struct fzta_tree_entries {
    struct fzta_tree_entry *items;
    size_t len, cap;
};
// Every entry of every tree, the menu's first, added to out (fzta_tree_entries_drop's, also when it fails).
STATUS enum status fzta_trees_entries(struct fzta_tree_entries *out, struct error *err);
void fzta_tree_entries_drop(struct fzta_tree_entries *e);
// Deletes it for good, with those in it: its tree is saved without it, and no copy keeps the tree as it was. Refused
// when the tree was saved since it was read.
STATUS enum status fzta_trees_forget(const struct fzta_tree_entry *e, struct error *err);
// The menu from the records written into config_dir's cache files.
STATUS enum status fzta_records_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err);
// Whether the cache in config_dir is behind the records.
STATUS enum status fzta_check_menu_stale(str config_dir, bool *stale, struct fzta_cause *err);
// The menu frontend as fzt's config takes it.
extern const struct fzt_frontend fzta_menu_frontend;
// The main menu's: it syncs as it opens (popup.c), so nothing checks beside that.
extern const struct fzt_frontend fzta_main_menu_frontend;
// unix_secs as a moment in this PC's zone, for date_format (Go's time.Unix(secs, 0) in time.Local).
static inline struct date_moment fzta_local_moment(int64_t unix_secs) {
    return (struct date_moment){.unix = unix_secs, .offset = platform_utc_offset(unix_secs)};
}

// --- The cache's sync (handoff.rs) --------------------------------------------------------------

STATUS enum status fzta_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err);
// Why the menu on screen is only the copy in config_dir, in a line: the copy's date when there is one, and what is
// missing (c is the sync's failure).
void fzta_sync_said(const struct fzta_cause *c, str config_dir, struct buf *out);

// --- Built-ins (builtins.rs) --------------------------------------------------------------------

// What a built-in runs with: the folder of the tab it acts on, empty when unknown (Ctx).
struct fzta_ctx {
    str dir;
};

// Where a built-in writes as it goes (the Rust's &mut dyn Write).
struct fzta_writer {
    void *self;
    void (*write)(void *self, str bytes);
};

// One child of a command folder (FolderRow).
struct fzta_row {
    struct buf name;
    struct buf description;
    struct buf action;
};

struct fzta_rows {
    struct fzta_row *items;
    size_t len;
    size_t cap;
};

void fzta_rows_drop(struct fzta_rows *rows);
// A row of the three texts, appended.
void fzta_rows_push(struct fzta_rows *rows, str name, str description, str action);

// Does the command and gives the sentence it ends with in said (RunFn).
typedef enum status (*fzta_run_fn)(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                   const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
// Fills a command folder (RowsFn).
typedef enum status (*fzta_rows_fn)(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                    struct fzta_rows *out, struct fzta_cause *err);

struct fzta_builtin {
    const char *name;
    const char *usage;
    const char *about;
    bool terminal;
    bool runs;  // it has a run (the Rust's run: Some)
    bool lists; // it lists a folder's rows (rows: Some)
    bool searched;
    // Its last word is the tab it was started from (@N), which a takeover of it adds: work-on-app's
    // origin (FZTA_ORIGIN_TAB_OPTION is the same tab, kept for the Ctrl+T chord).
    bool origin;
    // Its body; launch-codex and resume-codex, which aren't ported, say so when run.
    fzta_run_fn run;
    fzta_rows_fn rows;
};

const struct fzta_builtin *fzta_builtin_find(str name);
// A built-in reached by its bare name.
const struct fzta_builtin *fzta_builtin_bare(str name);
void fzta_builtin_list(struct buf *out);
// A built-in given the wrong arguments: usage: <name> <usage>; always status_failed.
STATUS enum status fzta_usage_error(struct fzta_cause *err, const char *name);
int fzta_run_subcommand(const struct fzta_builtin *b, const str *args, size_t count);
// A built-in's body handed its run's values (an AppRun's, typed; kb ix-names-concepts-not-words), as a run_fn is handed
// its words.
typedef enum status (*fzta_typed_fn)(const struct fzta_ctx *ctx, const struct fzta_writer *out, const void *values,
                                     struct buf *said, struct fzta_cause *err);
// The built-in named name run typed: body handed values (nullptr: not ported), in this process's folder, as
// fzta_run_subcommand runs one by its words: its output on standard output, a failure logged and said. Its exit code.
int fzta_run_typed(const char *name, fzta_typed_fn body, const void *values);
// A built-in's run and its rows, b->runs and b->lists said which it has.
STATUS enum status fzta_builtin_run(const struct fzta_builtin *b, const struct fzta_ctx *ctx,
                                    const struct fzta_writer *out, const struct fzt_strings *args, struct buf *said,
                                    struct fzta_cause *err);
STATUS enum status fzta_builtin_rows(const struct fzta_builtin *b, const struct fzta_ctx *ctx,
                                     const struct fzt_strings *args, struct fzta_rows *out, struct fzta_cause *err);

// --- What an action line runs (run.rs) ----------------------------------------------------------

enum fzta_step_kind : uint8_t {
    fzta_step_builtin, // run inside fzt-automate
    fzta_step_program, // a program and its arguments, started directly
};

// An action line resolved to what runs (Step). The Rust's third kind, an at command not yet moved
// off PowerShell (AT_SCRIPTS' .ps1), goes with the shell (ORD-412): such a line is a program.
struct fzta_step {
    enum fzta_step_kind kind;
    const struct fzta_builtin *b;
    // The built-in's arguments, or the program and its arguments.
    struct fzt_strings args;
    // The folder it runs in, when known.
    struct buf dir;
    // A system app's name (system:<name>), else empty.
    struct buf app;
    // The program is a role of this build (tool:<role>): the world starts it; its output is
    // never read.
    bool role;
};

#define FZTA_SYSTEM_PREFIX "system:"

void fzta_step_drop(struct fzta_step *s);
// Reads an action line: its first word a built-in, else a program (tool:, tool-config: and
// ${NAME} resolved); system:<name> first makes it a system app (resolve).
STATUS enum status fzta_resolve(str line, struct fzta_step *out, struct fzta_cause *err);
// How a message names what runs (label), appended to out.
void fzta_step_label(const struct fzta_step *s, struct buf *out);
// A program's file found on PATH (program_command's which): fails "isn't installed here".
STATUS enum status fzta_program_path(str name, struct buf *out, struct fzta_cause *err);
// A program's exit as Go's exec.ExitError says it (exit_text).
void fzta_exit_text(const struct platform_exit_status *exit, struct buf *out);
// The step's args as a list of str, the caller's to free with fzta_strs_free.
str *fzta_strs_of(const struct fzt_strings *list);
void fzta_strs_free(str *strs, size_t count);

// --- Tools' PATH (tools.rs) ---------------------------------------------------------------------

// The file name names on PATH, or name itself when it holds a folder (which); false when none.
bool fzta_which(str name, struct buf *out);

// --- An ask that may be slow ---------------------------------------------------------------------

// Runs an ask of home, which may be slow or away, with a screen that says title once it takes longer than a glance;
// Escape leaves it (fzt.h's fzt_terminal_wait). False when it was left: self is then the ask's, dropped by drop once it
// ends, so self holds all the ask uses. An ask reaches by no World and no line of the run's.
bool fzta_waited(str title, void *self, void (*run)(void *self), void (*drop)(void *self));
#define FZTA_WAIT_LEFT "stopped waiting: ix's home hadn't answered yet"
// A delete is left the same way, and goes on unless home never has it or ix ends first: its screen says so, as its tab
// closes with it.
#define FZTA_DELETE_WAIT "deleting it for good (Escape stops waiting: look later if it is gone)"
#define FZTA_DELETE_LEFT "stopped waiting: it may not be deleted yet; look again, and delete it again if it is there"
// How a delete that was left ended, when it failed: in the logs, as nobody waits for it.
void fzta_delete_left(const char *name, const struct fzta_cause *err);

// --- The world (world.rs, tabdir.rs, handoff.rs) -----------------------------------------------

// What a thread reaches the world by: its World (the menu channel; a native pane's drawing) and its line to the core,
// which it calls the core through (sessions_core_run). An app's run thread has both from ix's entry; a thread the run
// starts is given its starter's, as it has none of its own.
//
// Both end with the app's run, and a thread it started may not: a built-in left with Escape runs on. So a reach is
// held, by fzta_reach_here until fzta_reach_let_go, and the run's end waits a short while for those still held; one
// held past that reaches nothing: a call by it isn't made, and says so.
struct fzta_reaching;
struct fzta_reach {
    struct lang_world *world;
    struct sessions_door_line *line;
    struct fzta_reaching *run; // nullptr where no run was begun (a test, a run with no such threads)
};
struct fzta_reach fzta_reach_here(void);
// The thread reaches by r, which whoever holds it keeps while the thread may.
void fzta_reach_give(struct fzta_reach r);
void fzta_reach_let_go(struct fzta_reach *r);
// The app's run on this thread begins, and ends within FZTA_REACH_END_MS.
#define FZTA_REACH_END_MS 2000U
void fzta_reach_begin(void);
void fzta_reach_end(void);
// Around each use of the World or the line: false once this thread's run has ended, and then not left.
bool fzta_reach_enter(void);
void fzta_reach_leave(void);
// The World this thread has (its app's, or the one it was given), or nullptr.
struct lang_world *fzta_world_here(void);
// A World's failure (its channel's), as it said it.
void fzta_world_failed(struct fzta_cause *c, const struct lang_world_error *e);

// --- The core, by calls (core.c) ---------------------------------------------------------------
//
// Inside ix an app calls the core; it doesn't ask it in a request (kb ix-is-functions-commands-only-in-the-shell).
// Each of these runs its work on the core's thread through this thread's line and waits for it, which is as long as
// the work takes: nothing is queued behind other commands and nothing is printed. Outside ix (a thread with no line)
// each fails, saying so.

// A record of fields of what target names (the caller: this run's pane; or a tab), its values the core's now, made
// from this thread's heap and freed with lang_free; the caller's failure is fzta_not_in_pane's.
STATUS enum status fzta_core_record(const struct lang_target *target, const struct lang_field_ref *fields,
                                    size_t count, struct lang_record **out, struct fzta_cause *err);
// A global session option's value (`@claude-app`), appended to out; nothing when it isn't set.
STATUS enum status fzta_core_global_option(str name, struct buf *out, struct fzta_cause *err);
// The server option name set to value, or unset when unset (the menu's `@at-menu-done`).
void fzta_core_server_option(str name, str value, bool unset);
// text on client's status line (by its name) for ms.
void fzta_core_tell(str client, str text, uint32_t ms);
// The system session made whole: nothing when it is there.
STATUS enum status fzta_core_system_session(struct fzta_cause *err);
// The processes running in pane, by the world's record of its jobs, made from this thread's heap (lang_free).
STATUS enum status fzta_core_pane_processes(uint32_t pane, struct lang_processes **out, struct fzta_cause *err);
// pane's program ended and started again as program (natively or on a terminal). When pane is this run's own, the
// run is asked to end by it.
STATUS enum status fzta_core_respawn(uint32_t pane, const struct lang_program *program, bool native,
                                     struct fzta_cause *err);
// The pane started again holding run, typed (an AppRun: its app found by run's case), in its own folder.
STATUS enum status fzta_core_respawn_run(uint32_t pane, const struct lang_app_run *run, struct fzta_cause *err);
struct fzta_tab_request;
// The tab req says opened (fzta_tab_request).
STATUS enum status fzta_core_open_tab(const struct fzta_tab_request *req, struct fzta_cause *err);

// A tab as the sessions role names one to a program it starts (`@3`).
bool fzta_parse_tab(str s, uint32_t *id);

#define FZTA_NOT_IN_PANE "not in a pane of the world: run it from the at menu"
// A launcher's answer outside a pane of the world (not_in_pane).
void fzta_not_in_pane(struct fzta_cause *c);

// The pane this process runs in, its tab, and whether this process is that pane's own program
// rather than something run from the pane's shell (caller_pane). In the world's process an app's
// pane has no pid, so it is its own when this run was started in it (fzta_run_in's start).
struct fzta_caller {
    uint32_t pane;
    uint32_t tab;
    bool has_tab;
    bool own;
};

// This thread's run's start (fzta_run_in), kept while it runs: cleared with an empty start.
void fzta_start_set(const struct fzta_start *start);
// Whether pane is the native pane this thread's run was started in.
bool fzta_own_pane(uint32_t pane);

STATUS enum status fzta_caller_pane(struct fzta_caller *out, struct fzta_cause *err);
// The client showing the pane this process runs in (caller_client), appended to out.
STATUS enum status fzta_caller_client(struct buf *out, struct fzta_cause *err);
// The caller's user option name (no @), appended to out; nothing when the world doesn't say.
void fzta_caller_option(str name, struct buf *out);
// The active pane of tab (`@3`), by the world's record; its failure is a detail in err.
STATUS enum status fzta_tab_pane(str tab, uint32_t *pane, struct fzta_cause *err);
// The folder of the active pane in tab (`@3`), as it last said: Codex's, Claude Code's, then the
// shell's OSC 7 (tab_folder); nothing when the world doesn't say.
void fzta_tab_folder(str tab, struct buf *out);
// tab's name (`@3`), the app it runs when the world opened it for one, appended to out; nothing when the world
// doesn't say.
void fzta_tab_name(str tab, struct buf *out);
// The first folder reported, in the order asked: a file:// URL in OSC 7's form, doubled slashes
// collapsed (clean_tab_folder).
void fzta_clean_tab_folder(const str *reports, size_t count, struct buf *out);
// Hands a link, file, folder or program (with its arguments, started in dir) past the fence to
// the PC (open_outside).
STATUS enum status fzta_open_outside(str target, const str *args, size_t count, str dir, struct fzta_cause *err);
// A URL, or any registered protocol, handed to the PC; https:// added when it has no scheme.
STATUS enum status fzta_open_url(str target, struct fzta_cause *err);
// A bookmark saved without a scheme ("photos.google.com") gets https (with_scheme).
void fzta_with_scheme(str target, struct buf *out);

// --- The palette's rows (palette.rs) ------------------------------------------------------------

#define FZTA_PALETTE_FOLDER "tmux"
#define FZTA_SAVED_PALETTE_FOLDER "tmux"
// The action type of a row the sessions role supplied: its target the row's id.
#define FZTA_PALETTE_ACTION "palette"

// The palette's rows from text, a line each, empty lines and a CR before the newline left out
// (read_palette_rows). Fails on a line over a mebibyte, as Go's Scanner did.
STATUS enum status fzta_read_palette_rows(str text, struct fzt_strings *rows, struct fzta_cause *err);
// Appends the palette rows to items as its palette folder (graft_palette).
void fzta_graft_palette(struct fzt_items *items, const struct fzt_strings *rows);
// A row's name and description: plain for search, styled when either has colours (palette_fields).
void fzta_palette_fields(str name, str desc, struct fzt_item *item);
// What `palette open` reads back for a palette row: its id, then a tab and the text typed for a
// row that asks for it (palette_pick).
void fzta_palette_pick(const struct fzt_item *item, str text, bool has_input, struct buf *out);

// --- Command folders (folders.rs) ---------------------------------------------------------------

#define FZTA_FOLDER_PREFIX "folder:"
// The built-in that fills the folder Alt+Tab opens the main menu at (entry's at-menu-windows).
#define FZTA_WINDOWS_FOLDER "windows"

// The tree provider for command folders (CommandFolders).
struct fzta_folders {
    struct fzt_provider provider;
    struct platform_mutex lock;
    // A folder's path (as fzt joins one) and its command, side by side.
    struct fzt_strings paths;
    struct fzt_strings commands;
    // Every menu item's path, lowercased.
    struct fzt_strings all;
};

void fzta_folders_init(struct fzta_folders *f);
void fzta_folders_drop(struct fzta_folders *f);
// One folder, at path, filled by command.
void fzta_folders_add(struct fzta_folders *f, str path, str command);
// Points the provider at a new menu: every "folder:" item becomes a folder with no children yet.
void fzta_folders_reset(struct fzta_folders *f, struct fzt_items *items);
// Where --open opens the menu: each name a folder's name, or the command behind a command folder
// at that level (open), appended to out.
void fzta_folders_open(struct fzta_folders *f, const struct fzt_strings *path, struct fzt_strings *out);
// A menu item's path as fzt's item_full_path joins menu names.
void fzta_item_path(const struct fzt_items *items, int64_t i, struct buf *out);
// A command folder's children: a built-in's rows, or the lines a program prints (folder_rows).
STATUS enum status fzta_folder_rows(str command, struct fzta_rows *out, struct fzta_cause *err);

// --- Outsiders' output and git (git.c) ----------------------------------------------------------

// What an outsider printed (its standard output and error, merged) and how it exited.
struct fzta_ran {
    struct buf output;
    struct platform_exit_status exit;
};
// Reads a started outsider's output until it has ended and exited; closes its input first.
void fzta_gather(struct platform_queue *q, const struct platform_started *started, struct fzta_ran *out);
bool fzta_exited_well(const struct platform_exit_status *e);
// git -C dir args...: the outsider door's site for git.
STATUS enum status fzta_git(str dir, const str *args, size_t count, struct fzta_ran *out, struct error *err);
// git's output trimmed, or its failure with its output as the cause (the Rust's git()).
STATUS enum status fzta_git_text(str dir, const str *args, size_t count, struct buf *out, struct fzta_cause *err);

// --- The built-ins' bodies (misc.c, net.c, desktop.c) -------------------------------------------

STATUS enum status fzta_restart_fzt_picker(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                           const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_explore(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_ollama_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err);
STATUS enum status fzta_reboot_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err);
STATUS enum status fzta_fn_lock(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_git_prune(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                  const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_git_repo(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                 const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_lights(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_hubitat_device(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                       const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_window_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                    struct fzta_cause *err);
STATUS enum status fzta_focus(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                              struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_program_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args, struct fzta_rows *out,
                                     struct fzta_cause *err);
STATUS enum status fzta_launch(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_installed_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);

// One window the taskbar shows (desktop.rs's DesktopWindow), as desktop.c copies it from the door.
struct fzta_window {
    uint64_t handle;
    uint32_t pid;
    struct buf title;
    struct buf program; // its process's image path; empty when it can't be read
    struct buf app_id;  // its AppUserModelID, else its process's
};

struct fzta_windows {
    struct fzta_window *items;
    size_t len;
    size_t cap;
};

void fzta_windows_push(struct fzta_windows *ws, uint64_t handle, uint32_t pid, str title, str program, str app_id);
void fzta_windows_drop(struct fzta_windows *ws);
// A program's file name, lowercased, without its extension or a trailing 64 or 32 after a letter:
// chrome, obs, windowsterminal (short_program_name). Appended to out; nothing for an empty path.
void fzta_short_program_name(str path, struct buf *out);
// A window handle as the focus row names it.
void fzta_window_id(uint64_t handle, struct buf *out);
// The windows folder's rows: each window named by its program's short name, its title beside it;
// one whose program can't be read named by its title, with its pid (window_rows_of). Not the windows of process own,
// ix's: he is in it as he looks.
void fzta_window_rows_of(const struct fzta_windows *ws, uint32_t own, struct fzta_rows *out);
// Web links, uninstallers, and the help files and documents some installers add to the Start menu
// are not programs (is_program).
bool fzta_is_program(str name, str app_id);
// The programs folder's rows from the Start menu's names and ids, filtered by fzta_is_program.
void fzta_program_rows_of(const struct fzt_strings *names, const struct fzt_strings *ids, struct fzta_rows *out);
// A program's description appended to out (file_description), as the window_for match reads it.
typedef bool (*fzta_describe_fn)(str path, struct buf *out);
// The newest window of a program: one its own process shows (an absolute path of paths, either
// case), else one titled name or whose program describes itself as name (window_for).
const struct fzta_window *fzta_window_for(const struct fzta_windows *ws, str name, const str *paths, size_t count,
                                          fzta_describe_fn describe);
// A focus row's window: Go's strconv.ParseUint(s, 0, 64), not 0 (parse_window_id).
STATUS enum status fzta_parse_window_id(str s, uint64_t *out, struct fzta_cause *err);

// fzt-picker's folder picker: the folder picked, empty when closed without one (pick_folder).
STATUS enum status fzta_pick_folder(struct buf *out, struct fzta_cause *err);
// ollama ps's output as the ollama-running folder's rows.
void fzta_ollama_rows_of(str text, struct fzta_rows *out);
// Restarts the PC the way Start's Restart does: no delay, and an app with unsaved work can hold it.
#define FZTA_REBOOT_ACTION "shutdown /r /t 0"
// A remote's address in a browser: an ssh remote becomes https, and .git goes (web_url).
void fzta_web_url(str remote, struct buf *out);
// Go's strconv.Atoi: a sign, then decimal digits that fit.
bool fzta_atoi(str s, int64_t *out);
// The request lights sends home-hub for its arguments (JSON, in the Rust's key order), and the
// minutes it names; or the usage error.
STATUS enum status fzta_lights_request(const struct fzt_strings *args, struct buf *body, int64_t *minutes_said,
                                       struct fzta_cause *err);
// hubitat-device's payload (JSON, in the Rust's key order) and the app's operation; or the usage error.
STATUS enum status fzta_hubitat_payload(const struct fzt_strings *args, struct buf *body, const char **op,
                                        struct fzta_cause *err);
// A JSON value as Go's %v prints what encoding/json decoded into any (go_v).
void fzta_go_v(yyjson_val *v, struct buf *out);
// A program's printed lines as rows: name, then optionally a tab and a description, then a tab and
// the action.
void fzta_rows_from_text(str text, struct fzta_rows *out);

// --- The agents (claude_app.rs, builtin_agents.rs, builtin_workonapp.rs, builtin_claude_resume.rs)

#ifdef _WIN32
#define FZTA_REPOS_ROOT "D:\\repos"
#else
#define FZTA_REPOS_ROOT "/d/repos"
#endif
#define FZTA_APP_CLAUDE_HARNESS "claude-harness"
STATUS enum status fzta_launch_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_resume_claude(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_work_on_app(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
// launch-claude and work-on-app started typed, values their runs' (lang_fzt_automate_launch_claude's,
// lang_fzt_automate_work_on_app's), as ix's own code opens them (ix/entry's Ctrl+T C, R and E).
STATUS enum status fzta_launch_claude_typed(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                            const void *values, struct buf *said, struct fzta_cause *err);
STATUS enum status fzta_work_on_app_typed(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                          const void *values, struct buf *said, struct fzta_cause *err);

// What a built-in writes on its terminal, when it has one.
void fzta_write_out(const struct fzta_writer *out, str text);
// The string obj holds at key, "" when it isn't one or obj isn't an object.
str fzta_json_text(yyjson_val *obj, const char *key);
// qsort's order for struct buf: by their bytes.
int fzta_compare_bufs(const void *a, const void *b);
// Go's filepath.Base.
str fzta_go_base(str p);
// s with Unicode whitespace trimmed from both ends (str::trim).
str fzta_trim(str s);
// Text on one line, its whitespace runs one space, cut to width characters (one_line), appended.
void fzta_one_line(str text, size_t width, struct buf *out);
// How long ago then was at now (unix seconds): minutes, hours, days, else then's local date (ago).
void fzta_ago(int64_t then, int64_t now, struct buf *out);
// A session's folder: its last part, or the repo and "(worktree)" for a worktree (folder_label).
void fzta_folder_label(str folder, struct buf *out);
// The text of a prompt Nelson typed in a transcript's user line's message, or nothing for a tool
// result or a command's output (typed_prompt); message may be null.
void fzta_typed_prompt(yyjson_val *message, struct buf *out);
// A recorded image's file name (image_name).
str fzta_image_name(str image);

// One Claude Code session on this PC (ClaudeSession).
struct fzta_claude_session {
    struct buf id;
    struct buf name;
    struct buf folder;
    struct buf prompt;
    int64_t active; // its transcript's last change, unix seconds
};

struct fzta_claude_sessions {
    struct fzta_claude_session *items;
    size_t len;
    size_t cap;
};

void fzta_claude_sessions_drop(struct fzta_claude_sessions *s);
// The sessions in projects that can be resumed, named, newest first (claude_sessions); titles is
// claude-pane's folder of tab names.
void fzta_claude_sessions(str projects, str titles, struct fzta_claude_sessions *out);
// The folder Claude session id was working in, as the picker reads it (the cwd on its transcript's
// first user line), appended to out; false when projects has no transcript of that id naming one.
bool fzta_claude_session_folder(str projects, str id, struct buf *out);

// Starts the Claude app the world's @claude-app names (claude-harness) in this tab, in dir, continuing session_id when
// set (start_claude): claude-harness's window, typed (ClaudeHarnessWindow), never its name and words. The pane restarts
// holding it when this process is the pane's own program; typed in a shell it opens as a tab after this one; outside a
// pane of the world it fails.
STATUS enum status fzta_start_claude(str dir, str session_id, struct fzta_cause *err);

// One running program in a tab (Process).
struct fzta_process {
    uint32_t pid;
    uint32_t parent;
    struct buf exe;
    uint64_t started;
    struct buf repo;
};

struct fzta_processes {
    struct fzta_process *items;
    size_t len;
    size_t cap;
};

void fzta_processes_drop(struct fzta_processes *p);
// The app the processes under root run: the first known program walking down from root, newest
// child first, root itself only when nothing below is known; exes[i] (lower case) is repos[i]'s.
// repo gets its owner/name, or running names what runs when none is known (find_app).
void fzta_find_app(const struct fzta_processes *procs, uint32_t root, const struct fzt_strings *exes,
                   const struct fzt_strings *repos, struct buf *repo, struct buf *running);
// The local checkout of an owner/name repo under root, cloned when this PC has none
// (repo_checkout).
STATUS enum status fzta_repo_checkout(const struct fzta_writer *out, str root, str repo, struct buf *dir,
                                      struct fzta_cause *err);

// --- The repo picker (repo_picker.rs) -----------------------------------------------------------

// A name (lower case) and a folder or a time: a checkout or a recent session (the Rust's maps).
struct fzta_keyed {
    struct buf key;
    struct buf dir;
    int64_t when;
};

struct fzta_keyeds {
    struct fzta_keyed *items;
    size_t len;
    size_t cap;
};

void fzta_keyeds_drop(struct fzta_keyeds *k);
const struct fzta_keyed *fzta_keyed_find(const struct fzta_keyeds *k, str key);

// A row of the picker: a repo ix has a copy of (full_name, owner/name), a checkout on this PC (dir), or both.
struct fzta_repo_choice {
    struct buf name;
    struct buf full_name; // "" for a checkout of a repo ix has none of
    struct buf dir;       // "" when this PC has no checkout
    bool has_recent;
    int64_t recent;  // unix seconds
    int64_t updated; // unix nanoseconds: when its HEAD's commit was made; 0 when unknown
};

struct fzta_repo_choices {
    struct fzta_repo_choice *items;
    size_t len;
    size_t cap;
};

void fzta_repo_choices_drop(struct fzta_repo_choices *c);
// The repo name in a git remote URL: https, ssh or scp form (remote_name).
str fzta_remote_name(str url);
// The origin remote's URL in a git config (origin_url): false when it has none.
bool fzta_origin_url(str config, str *url);
// The folder name Claude Code files a working folder's sessions under (claude_project_key).
void fzta_claude_project_key(str dir, struct buf *out);
// Whether folder is the checkout dir or one of its worktrees (in_checkout).
bool fzta_in_checkout(str folder, str dir);
// The repos ix has a copy of (ix/git's) merged with this PC's checkouts and sessions, in picker order (repo_choices):
// recent first, then the rest by last change; a checkout of a repo ix has none of is a row of its own.
void fzta_repo_choices(const struct ixgit_copies *copies, const struct fzta_keyeds *checkouts,
                       const struct fzta_keyeds *recent, struct fzta_repo_choices *out);
// A choice's description (RepoChoice::describe), appended.
void fzta_repo_describe(const struct fzta_repo_choice *c, int64_t now, struct buf *out);
// The picker's rows: the header, the two fixed rows, then one row per repo (pick_items).
void fzta_repo_pick_items(const struct fzta_repo_choices *choices, int64_t now, struct fzt_items *out);
// The folder a launcher starts agent in, empty when the picker was closed (launch_folder): the folder picker with a
// folder named (named not empty), else ix's repos.
STATUS enum status fzta_launch_folder(const struct fzta_writer *out, str agent, str browse_start, str named,
                                      struct buf *dir, struct fzta_cause *err);
// Shows items (a header row first) in a bordered picker titled title (both taken): true in *picked
// with the row's action target, false when it was closed.
STATUS enum status fzta_pick_row(struct fzt_items *items, str title, struct buf *target, bool *picked,
                                 struct fzta_cause *err);

// --- The workspace (builtin_workspace.rs) -------------------------------------------------------

STATUS enum status fzta_workspace_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                       struct fzta_rows *out, struct fzta_cause *err);
STATUS enum status fzta_ws_entry_rows(const struct fzta_ctx *ctx, const struct fzt_strings *args,
                                      struct fzta_rows *out, struct fzta_cause *err);
STATUS enum status fzta_workspace(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                  const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);

// VS Code's own program (code_program), appended.
void fzta_code_program(struct buf *out);
// A .code-workspace file, its keys kept in their order so an edit changes only its folders.
struct fzta_workspace_file {
    yyjson_doc *doc;
    // Each folder: the file's own object, or a path added (obj null).
    struct fzta_ws_folder {
        yyjson_val *obj;
        struct buf path;
    } *items;
    size_t len;
    size_t cap;
};

void fzta_workspace_drop(struct fzta_workspace_file *ws);
// Reads text as a workspace file, VS Code's trailing commas dropped; path names it in a failure.
STATUS enum status fzta_workspace_parse(str text, str path, struct fzta_workspace_file *out, struct fzta_cause *err);
// A folder's path ("" when it has none).
str fzta_workspace_path(const struct fzta_workspace_file *ws, size_t i);
// Adds a folder at p unless one has it already, \ and / alike (add_path).
bool fzta_workspace_add(struct fzta_workspace_file *ws, str p);
// Keeps the folders up to and including the first (anchor).
void fzta_workspace_anchor(struct fzta_workspace_file *ws);
// Removes the folders after the first whose path is p, \ and / alike.
void fzta_workspace_remove(struct fzta_workspace_file *ws, str p);
// The file as it is written back: its keys in their order, the folders in place, each one's keys
// sorted, indented two spaces, with a newline at the end.
void fzta_workspace_text(const struct fzta_workspace_file *ws, struct buf *out);
// A comma before a closing bracket dropped, anywhere in data (drop_trailing_commas), appended.
void fzta_drop_trailing_commas(str data, struct buf *out);
// A JSON value written as serde_json's pretty printer writes it: indent a level, keys sorted when
// sorted, and with html <, >, &, U+2028 and U+2029 escaped as Go's encoding/json does. Numbers are
// written as read (a document read with YYJSON_READ_NUMBER_AS_RAW).
void fzta_json_pretty(yyjson_val *v, str indent, bool sorted, bool html, struct buf *out);
// text read with flags (fzta_json_read with yyjson's read flags).
yyjson_doc *fzta_json_read_flags(str text, yyjson_read_flag flags, yyjson_read_err *why);

// --- Claude search (builtin_claude_search.rs) ---------------------------------------------------

STATUS enum status fzta_claude_search(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                      const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
// What of Claude's sessions Nelson can delete for good there: the line picked, or its whole session.
struct fzta_forget {
    str session;
    str transcript;
    uint64_t place; // 0: the whole session
    struct claude_call_session_size size; // the session's
};
// The second asking, in the picker's rows: what goes and what stays, as it is, and yes and no.
#define FZTA_FORGET_YES "yes"
void fzta_forget_items(const struct fzta_forget *f, str line, struct fzt_items *items);
// The asking's rows: what it is about, a row with its target, and the rows of what goes and what stays, no answers.
void fzta_ask_head(struct fzt_items *items, str text);
void fzta_ask_row(struct fzt_items *items, str text, str target);
// Whether it is Nelson at a terminal who deletes, not a session of Claude's; err says so when not.
bool fzta_nelson_here(struct fzta_cause *err);

// --- Deleting a menu entry (forget.c) ------------------------------------------------------------

STATUS enum status fzta_menu_delete(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                    const struct fzt_strings *args, struct buf *said, struct fzta_cause *err);
#define FZTA_MENU_DELETE "menu-delete"
// Deletes it, and this PC's Markdown copies of the session; *left when the person left the wait (FZTA_DELETE_LEFT).
// Refused, nothing asked of the database, but for a person at a terminal: a session of Claude's that runs ix's apps has
// none.
STATUS enum status fzta_forget(const struct fzta_forget *f, int64_t until_ms, uint64_t *lines, bool *left,
                               struct fzta_cause *err);

// --- The menu (menu.rs, entry.rs) ---------------------------------------------------------------

struct fzta_menu_options {
    str title;
    str header;
    str tab;
    str client;
    str open;
    bool sync_only;
    bool main;
    bool run_all; // the one-shot menu runs every pick itself (its run's run_all)
    bool version;
};

// A menu typed in the shell: --title, --header, --sync, --version.
struct fzta_menu_options fzta_parse_menu_args(const str *args, size_t count);
// The menu its run says (FztAutomateMenu: Ctrl+T A's tab, or the main menu), the tab it is for written into tab, which
// the options point into: it outlives them, unchanged.
struct fzta_menu_options fzta_menu_options_of(const struct lang_fzt_automate_menu *menu, struct buf *tab);
// The exit of a menu closed without a pick: 130 for the shell wrapper, 0 for the --run tab.
int fzta_closed_code(const struct fzta_menu_options *o);
// The menu cache (none yet is an empty menu), the palette rows grafted in, the folders pointed at
// it, and the header in front (load_menu).
// The work-on-app rows named for app, the app of the tab the menu is over: "claude for <app>", "codex for <app>".
// Nothing when app is empty: the rows keep their own names.
void fzta_name_work_rows(struct fzt_items *items, str app);
STATUS enum status fzta_load_menu(str cache_file, str header, const struct fzt_strings *palette_rows,
                                  struct fzta_folders *folders, struct fzt_items *out, struct fzta_cause *err);
// The menu version saved by the last sync (read_menu_version).
int64_t fzta_read_menu_version(str config_dir);
// The menu's fzt configuration (menu_config); folders outlive it.
void fzta_menu_config(const struct fzta_menu_options *o, str config_dir, struct fzta_folders *folders,
                      struct fzt_config *out);
// Where --open opens the menu: names separated by "/" (start_folder).
void fzta_start_folder(str open, struct fzt_strings *out);
// The main menu (--main) for a tab, its palette rows in rows, on screen (taken). Its palette picks go to out, its
// failures to errout.
int fzta_main_menu(const struct fzta_menu_options *o, str config_dir, str rows, struct fzt_served *screen,
                   struct buf *out, struct buf *errout);

// --- The main menu (popup.c) -----------------------------------------------------------------------

#define FZTA_LAST_OUTPUT_FILE "last-output.txt"
#define FZTA_DONE_OPTION "@at-menu-done"
#define FZTA_ORIGIN_TAB_OPTION "@at-origin-tab"
#define FZTA_SYSTEM_SESSION "system"

enum fzta_pick_kind : uint8_t { fzta_pick_none, fzta_pick_url, fzta_pick_command };

// The URL or the action line a pick runs; text is what was typed for an entry that declares an
// input, added as one argument (classify).
enum fzta_pick_kind fzta_classify(const struct fzt_item *item, str text, bool has_input, struct buf *line);
// Whether a resolved pick opens as its own tab (is_takeover).
bool fzta_is_takeover(const struct fzta_step *s, const struct fzt_item *item);
// Whether s starts in a native pane (-N): a built-in or a role of this build, whose words are the app
// itself, typed ([app, words]) the world runs in its process; an outsider's program keeps a
// terminal (kb c-world-native-panes-now, ORD-1050).
bool fzta_step_native(const struct fzta_step *s);
// What a takeover tab runs: a built-in as this fzt-automate's subcommand, a program as itself.
STATUS enum status fzta_takeover_program(const struct fzta_step *s, struct fzt_strings *out, struct fzta_cause *err);
// A pick's name: its first field, else "command" (item_name).
str fzta_item_name(const struct fzt_item *item);
// What the kept log calls a pick that ran line: an item of the menu by its name. A folder's row (a window, a chat, a
// session, a file) can be named by a title of his, so it goes by line's command.
str fzta_kept_name(const struct fzt_item *item, str line);
// A tab to open (fzta_core_open_tab) and the words it points to: filled in place, never moved after, dropped with
// fzta_tab_request_drop. It opens out of view, and show_to switches to it once its pane has drawn.
struct fzta_tab_request {
    bool beside;      // right after the tab `tab`, else in the session named `session`
    uint32_t tab;
    str session;
    str app;          // "" or an app with one place, whose tab moves here when it is open
    bool native;
    str show_to;      // the client (by name) that switches to it
    struct lang_program program;
    const struct lang_app_run *run; // its app's run, typed, in place of program's words (program its folder); nullptr
    struct lang_pair option; // a tab option it is given, when has_option
    bool has_option;
    struct fzt_strings texts; // the request's words
    str *argv;
    size_t argc;
};

void fzta_tab_request_drop(struct fzta_tab_request *r);
// The request that opens a takeover after tab for client (takeover_request).
STATUS enum status fzta_takeover_request(str tab, str client, const struct fzta_step *s, struct fzta_tab_request *out,
                                         struct fzta_cause *err);
// The request that brings a system app's one tab to client (app_request).
void fzta_app_request(str client, const struct fzta_step *s, struct fzta_tab_request *out);
// Makes the system session whole (open_system_session).
STATUS enum status fzta_open_system_session(struct fzta_cause *err);
// The entries config_dir's menu marks as printing past the panel, from the save (kept.c), appended.
void fzta_overruns_read(str config_dir, struct fzt_strings *out);
// Keeps paths as config_dir's marks in the save; nothing when the save can't be had.
// Whether the start's sync has said that ix has no menu yet, and that it has now, or no longer.
bool fzta_no_menu_said(void);
void fzta_no_menu_say(bool said);
void fzta_overruns_keep(str config_dir, const struct fzt_strings *paths);

// --- The command line (lib.rs, entry.rs) --------------------------------------------------------

void fzta_config_dir(struct buf *out);
str fzta_version(void);
void fzta_command_name(str arg0, struct buf *out);
int fzta_entry_run(const str *args, size_t count);
// A folder built-in typed at a prompt: its folder, as the menu shows it, and the row picked run as
// the menu would (run_folder).
int fzta_run_folder(str command);
// Runs a one-shot pick here when it is a built-in or a program (run_here): true with its exit in
// *code, false when it is for the at wrapper to print.
bool fzta_run_here(str line, bool run_all, int *code);
// The line the at wrapper runs for a pick (pick_line), appended to out.
void fzta_pick_line(const struct fzt_terminal_pick *pick, struct buf *out);
// A batch that restarts a pane, and what it points to: filled in place, never moved after.
struct fzta_respawn_request {
    uint32_t pane;
    bool native;
    struct lang_program program;
    struct fzt_strings texts;
    str *argv;
    size_t argc;
};

void fzta_respawn_request_drop(struct fzta_respawn_request *r);
// Sends a respawn's batch; a refusal is said as the world couldn't start name in this tab.
STATUS enum status fzta_respawn_here(struct fzta_respawn_request *req, str name, struct fzta_cause *err);
// Asks the world to open req; its failure is said as the world couldn't open name.
STATUS enum status fzta_open_tab(struct fzta_tab_request *req, str name, struct fzta_cause *err);
// Opens s as a tab right after the caller's, for the terminal showing it, started in dir and kept
// as hold says; outside a pane of the world it fails clearly (ORD-166).
STATUS enum status fzta_open_after_here(str dir, struct fzta_step *s, enum lang_keep hold, struct fzta_cause *err);
// Starts s in this tab (the Rust's respawn_here): the pane restarts as it when this process is the
// pane's own program, and otherwise (typed in a shell) it opens as a tab after this one.
STATUS enum status fzta_start_here(str dir, struct fzta_step *s, enum lang_keep hold, struct fzta_cause *err);
// Restarts pane as the pick in dir, in one run of the sessions role's queue (respawn_pick_request).
STATUS enum status fzta_respawn_pick_request(uint32_t pane, str dir, const struct fzta_step *s,
                                             struct fzta_respawn_request *out, struct fzta_cause *err);
// Writes text to standard output or standard error.
void fzta_print(str text);
void fzta_eprint(str text);

// --- The menu app (serve.c) ----------------------------------------------------------------------

#define FZTA_PICK_ARG "pick"

// One menu the app draws (serve.rs's OpenRequest and MenuIo).
struct fzta_menu_io {
    const struct lang_menu_start *start;
    // Its rows as the picker's lines (fzta_picker_rows).
    str rows;
    // Where it draws; the run takes it (and sets this to nullptr), or it is dropped after.
    struct fzt_served *screen;
    // What it prints and its errors, appended.
    struct buf *out;
    struct buf *errout;
};

// Draws a menu; its exit code.
typedef int (*fzta_menu_run)(struct fzta_menu_io *io);

// Opens a menu channel on w (in process) and serves its menus until the core ends it, each drawn by
// run on a thread of its own whose World (lang_world_current) is w. The calling thread waits only
// in lang_channel_recv. At the end every menu ends as cancelled and is waited for: past ten
// seconds the wait is logged and goes on, since the menus use the channel and w. Fails only when
// the channel can't be opened.
STATUS enum status fzta_serve(struct lang_world *w, fzta_menu_run run, struct lang_world_error *err);
// What the menu app draws: a picker (FztAutomatePick, or `pick` typed) is fzt's, the main menu its
// own; anything else is a failure (exit 2), as the Rust's serve_menu.
int fzta_serve_menu(struct fzta_menu_io *io);
// A picker's typed rows as lines, as the sessions role writes them for a picker:
// depth, name, description, hint, id and the tags joined by spaces, tab-separated.
void fzta_picker_rows(const struct lang_row *rows, size_t count, struct buf *out);
// The picker's output read as the sessions role reads it: the first line's first field is the
// row's number, the rest its text. False (cancelled) for a code other than 0 or no number.
bool fzta_picker_output(int code, str out, uint32_t *row, struct buf *text);
// A key as the events a terminal's key would make (a text key's every character), up to cap.
size_t fzta_key_events(const struct lang_key *k, struct tui_event *out, size_t cap);
// A click, a drag or the wheel as a terminal's mouse event; false for what a menu takes no
// event for.
bool fzta_mouse_event(const struct lang_mouse *m, struct tui_event *out);
// The rows of frame that differ from shown (all of it, after a clear, when shown is nullptr or
// another size) as runs of cells, and the cursor when it moved.
void fzta_frame_draw(const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown, struct lang_draw *d);


// ---- the trees' calls, asked (src/asks.c)

struct fzta_rec_tree;
struct fzta_rec_trees_answer;
// Every tree, into *out, made from a.
STATUS enum status fzta_ask_trees(struct allocator *a, struct fzta_rec_trees_answer *out, struct error *err);
// tree saved as its next version, only while its version is base_version: *moved, nothing saved, when it isn't.
STATUS enum status fzta_ask_save(const struct fzta_rec_tree *tree, int64_t base_version, bool *moved,
                                 struct error *err);
STATUS enum status fzta_ask_forget(str id, const uint32_t *at, size_t depth, int64_t base_version, str updated_at,
                                   bool *moved, struct error *err);
// fzt-frontend's trees, put as calls.proto's BringOutside says. *out, zero before the first, is lang_clear's after, also
// when it fails.
struct fzta_rec_brought_outside;
STATUS enum status fzta_ask_bring_outside(struct fzta_rec_tree *trees, size_t len, struct fzta_rec_brought_outside *out,
                                          struct error *err);

#endif
