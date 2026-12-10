// fzt-automate's own declarations, shared by its files (the Rust's crate-private items).
#ifndef FZTA_INTERNAL_H
#define FZTA_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include <authclient.h>
#include <base.h>
#include <fzt.h>
#include <yyjson.h>

#include "fzt_automate.h"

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
};

void fzta_cause_drop(struct fzta_cause *c);
bool fzta_cause_empty(const struct fzta_cause *c);
// The innermost cause, a plain error's text; c must be empty.
void fzta_detail(struct fzta_cause *c, str text);
[[gnu::format(printf, 2, 3)]] void fzta_detailf(struct fzta_cause *c, const char *format, ...);
// Says said over what c holds (fail), or alone when c is empty (failf).
void fzta_fail(struct fzta_cause *c, str said);
[[gnu::format(printf, 2, 3)]] void fzta_failf(struct fzta_cause *c, const char *format, ...);
// A failure whose words are the whole account: the screen shows nothing under it (told).
void fzta_told(struct fzta_cause *c, str text);
// The menu frontend's failure over c.
void fzta_menu_fail(struct fzta_cause *c, str said);
// The whole chain, for a log: appended to out.
void fzta_cause_text(const struct fzta_cause *c, struct buf *out);

// Go's http.StatusText for the answers the world's services give.
str fzta_status_text(uint16_t status);
// A program that ran and failed: its name, the failure, and what it printed (ran_failed).
void fzta_ran_failed(struct fzta_cause *c, str program, str err, str output);
// A service's answer that isn't a success, said by what it means (answered).
void fzta_answered(struct fzta_cause *c, str service, uint16_t status, str body);
// This PC's sign-in to service failed, said by its kind (sign_in_failed).
void fzta_sign_in_failed(struct fzta_cause *c, str service, const struct authclient_error *e);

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
// Writes c whole to dir's failure log (the config folder when dir is empty) as the failure of
// name, run in cwd (this process's folder when empty), and gives what the screen shows.
void fzta_log_failure(str dir, str name, str cwd, const struct fzta_cause *c, struct buf *screen);
// A warning line in dir's failure log.
void fzta_log_warn(str dir, str msg, str field, str value);

// The menu frontend's words: the menu failures' said along c, or otherwise (frontend's said).
void fzta_menu_said(const struct fzta_cause *c, str otherwise, struct buf *out);
// What the screen shows for a failure of what (report).
void fzta_menu_report(str what, const struct fzta_cause *c, struct buf *out);
void fzta_menu_answered(struct fzta_cause *c, uint16_t status);
void fzta_menu_sign_in_failed(struct fzta_cause *c, const struct authclient_error *e);

// --- JSON ------------------------------------------------------------------------------------------

// text read with yyjson, its memory from the heap allocator: nullptr with why on failure. The
// caller frees the document with yyjson_doc_free.
yyjson_doc *fzta_json_read(str text, yyjson_read_err *why);
// One value as compact JSON, appended to out.
void fzta_json_write(yyjson_val *v, struct buf *out);

// --- Arguments (args.rs) ------------------------------------------------------------------------

STATUS enum status fzta_split_args(str line, struct fzt_strings *out, struct fzta_cause *err);
void fzta_quote_arg(str text, struct buf *out);
void fzta_join_args(const struct fzt_strings *args, struct buf *out);
// ${NAME} replaced by lookup's answer, appended to out.
void fzta_expand_braces(str s, void (*lookup)(void *ctx, str name, struct buf *out), void *ctx,
                        struct buf *out);
STATUS enum status fzta_expand_arg(str arg, struct buf *out, struct fzta_cause *err);
STATUS enum status fzta_expand_args(const struct buf *args, size_t count, struct fzt_strings *out,
                                    struct fzta_cause *err);

// --- Roles (roles.rs) ---------------------------------------------------------------------------

// The role a tool:<reference> names in this build: its name in role, and whether it is one.
bool fzta_tool_role(str reference, struct buf *role);
// tool:<role> as the words that run the role from this build's own file: true with them pushed to
// out, false when arg names no role.
STATUS enum status fzta_role_words(str arg, struct fzt_strings *out, bool *is_role, struct fzta_cause *err);
// The first argument after the program in a Windows command line.
void fzta_first_argument(str command_line, struct buf *out);

// --- Tools (tools.rs) ---------------------------------------------------------------------------

struct fzta_installed_tool {
    struct buf tool;
    struct buf repo;
    struct buf entry;
};

struct fzta_installed {
    struct fzta_installed_tool *items;
    size_t len;
    size_t cap;
};

void fzta_installed_drop(struct fzta_installed *list);
STATUS enum status fzta_parse_list(str text, struct fzta_installed *out, struct fzta_cause *err);
STATUS enum status fzta_read_installed(struct fzta_installed *out, struct fzta_cause *err);
void fzta_installed_folder(str name, struct buf *out);
STATUS enum status fzta_tool_path(str name, str file, struct buf *out, struct fzta_cause *err);
STATUS enum status fzta_tool_config_dir(str name, struct buf *out, struct fzta_cause *err);
bool fzta_which(str name, struct buf *out);

// --- The menu service (frontend/) ---------------------------------------------------------------

#define FZTA_API_BASE "https://fzt-frontend.home.romaine.life/fzt"
#define FZTA_MENU_CACHE_FILE "menu-cache.yaml"
#define FZTA_MENU_VERSION_FILE ".menu-version"

struct fzta_fetched {
    struct buf tree; // the tree's JSON array, or empty for none
    int64_t version;
    struct buf updated_at;
};

void fzta_fetched_drop(struct fzta_fetched *f);
STATUS enum status fzta_read_answer(str body, struct fzta_fetched *out, struct fzta_cause *err);
// A save's body: the tree (a JSON array; empty for none) and the version it replaces.
void fzta_save_body(str tree, int64_t base_version, struct buf *out);
// The menu as YAML fzt's loader reads; tree is a JSON array.
void fzta_menu_to_yaml(str tree, struct buf *out);
STATUS enum status fzta_menu_newer_than_cache(str config_dir, str updated_at, bool *newer, struct fzta_cause *err);
STATUS enum status fzta_frontend_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err);
STATUS enum status fzta_save_menu(str config_dir, str menu, int64_t base_version, int64_t *version,
                                  struct fzta_cause *err);
STATUS enum status fzta_check_menu_stale(str config_dir, bool *stale, struct fzta_cause *err);
// The menu frontend as fzt's config takes it.
extern const struct fzt_frontend fzta_menu_frontend;
// Go's time.Duration's String for d nanoseconds.
void fzta_go_duration(int64_t d, struct buf *out);
// An RFC 3339 time with any fraction (Go's RFC3339Nano layout): unix seconds and nanoseconds.
bool fzta_parse_rfc3339(str s, int64_t *unix_secs, int32_t *nanos);

// --- The cache's sync (handoff.rs) --------------------------------------------------------------

STATUS enum status fzta_sync_menu(str config_dir, size_t *count, int64_t *version, struct fzta_cause *err);
void fzta_sync_on_open(str config_dir);

// --- Built-ins (builtins.rs) --------------------------------------------------------------------

struct fzta_builtin {
    const char *name;
    const char *usage;
    const char *about;
    bool terminal;
    bool runs;  // it has a run (the Rust's run: Some)
    bool lists; // it lists a folder's rows (rows: Some)
    bool prefixed;
    bool searched;
};

const struct fzta_builtin *fzta_builtin_find(str name);
// A built-in reached by its bare name (not a prefixed one).
const struct fzta_builtin *fzta_builtin_bare(str name);
void fzta_builtin_list(struct buf *out);
int fzta_run_subcommand(const struct fzta_builtin *b, const str *args, size_t count);

// --- The command line (lib.rs, entry.rs, tabdir.rs) ---------------------------------------------

void fzta_config_dir(struct buf *out);
str fzta_version(void);
void fzta_command_name(str arg0, struct buf *out);
int fzta_entry_run(const str *args, size_t count);
// Writes text to standard output or standard error.
void fzta_print(str text);
void fzta_eprint(str text);

#endif
