// Command folders (Go: folders.go; the Rust's folders.rs): a menu item whose children come from a
// command, run each time the folder is entered: action "folder:openwindows" runs openwindows. Each
// line the command prints is one child: name, then optionally a tab and a description, then a tab
// and the action run when it is picked. A child whose action is itself "folder:<command>" is a
// folder of that command's lines.
//
// A folder's program is an outsider, started through the outsider door at fzta_folder_program,
// and its output read (kb c-world-outside-doors; c-checker lists the site). A role's output is
// never read (kb c-world-strangers-enforced (2)), so a folder filled by a role (tool:<role>)
// fails clearly (ORD-166). The Rust told the program the popup's pane as ORDOS_PANE, and gave
// the strip's palette --pane and --client; neither crosses here (ORD-412).
#include <platform.h>

#include "fzta.h"

// --- The provider --------------------------------------------------------------------------------

static void lower(str s, struct buf *out) {
    size_t at = 0;
    while (at < s.len) {
        uint32_t c = fzt_utf8_next(s, &at);
        fzt_add_rune(out, fzt_to_lower(c));
    }
}

// The command at path; call with f->lock held.
static const struct buf *command_at(const struct fzta_folders *f, str path) {
    for (size_t i = 0; i < f->paths.len; i++) {
        if (str_eq(buf_str(&f->paths.items[i]), path)) return &f->commands.items[i];
    }
    return nullptr;
}

// Sets path's command; call with f->lock held.
static void set_command(struct fzta_folders *f, str path, str command) {
    for (size_t i = 0; i < f->paths.len; i++) {
        if (str_eq(buf_str(&f->paths.items[i]), path)) {
            fzt_set(&f->commands.items[i], command);
            return;
        }
    }
    fzt_strings_push(&f->paths, path);
    fzt_strings_push(&f->commands, command);
}

static void join2(str a, str b, struct buf *out) {
    struct fzt_strings parts = {0};
    fzt_strings_push(&parts, a);
    fzt_strings_push(&parts, b);
    fzt_path_join(out, &parts, fzt_is_windows());
    fzt_strings_drop(&parts);
}

void fzta_item_path(const struct fzt_items *items, int64_t i, struct buf *out) {
    struct fzt_strings leaf_first = {0};
    while (i >= 0 && (size_t)i < items->len) {
        fzt_strings_push(&leaf_first, fzt_item_name(&items->items[i]));
        i = items->items[i].parent_idx;
    }
    struct fzt_strings parts = {0};
    for (size_t k = leaf_first.len; k-- > 0;) fzt_strings_push(&parts, buf_str(&leaf_first.items[k]));
    fzt_path_join(out, &parts, fzt_is_windows());
    fzt_strings_drop(&parts);
    fzt_strings_drop(&leaf_first);
}

static void load_children(void *self, str parent_path, struct fzt_items *out);
static bool is_volatile(void *self, str parent_path);
static void searched_folders(void *self, struct fzt_strings *out);

void fzta_folders_init(struct fzta_folders *f) {
    *f = (struct fzta_folders){
        .provider = {.self = f,
                     .load_children = load_children,
                     .is_volatile = is_volatile,
                     .searched_folders = searched_folders},
    };
    platform_mutex_init(&f->lock);
}

void fzta_folders_drop(struct fzta_folders *f) {
    fzt_strings_drop(&f->paths);
    fzt_strings_drop(&f->commands);
    fzt_strings_drop(&f->all);
    platform_mutex_finish(&f->lock);
}

void fzta_folders_add(struct fzta_folders *f, str path, str command) {
    platform_mutex_lock(&f->lock);
    set_command(f, path, command);
    platform_mutex_unlock(&f->lock);
}

void fzta_folders_reset(struct fzta_folders *f, struct fzt_items *items) {
    platform_mutex_lock(&f->lock);
    fzt_strings_drop(&f->paths);
    fzt_strings_drop(&f->commands);
    fzt_strings_drop(&f->all);
    for (size_t i = 0; i < items->len; i++) {
        struct buf path = FZTA_BUF;
        fzta_item_path(items, (int64_t)i, &path);
        struct buf low = {0};
        lower(buf_str(&path), &low);
        fzt_strings_push(&f->all, buf_str(&low));
        fzt_text_drop(&low);
        struct fzt_item *it = &items->items[i];
        str target = buf_str(&it->action_target);
        if (it->has_action && str_eq(buf_str(&it->action_kind), STR("command")) &&
            str_starts_with(target, STR(FZTA_FOLDER_PREFIX))) {
            it->has_children = true;
            str command = str_slice(target, sizeof FZTA_FOLDER_PREFIX - 1, target.len - (sizeof FZTA_FOLDER_PREFIX - 1));
            set_command(f, buf_str(&path), command);
        }
        buf_drop(&path);
    }
    platform_mutex_unlock(&f->lock);
}

// Go's filepath.Dir and Base of a path the menu joined.
static void dir_of(str path, struct buf *out) {
    str dir;
    str file;
    fzt_path_split(path, fzt_is_windows(), &dir, &file);
    (void)file;
    fzt_path_clean(out, dir, fzt_is_windows());
}

static str base_of(str path) {
    str dir;
    str file;
    fzt_path_split(path, fzt_is_windows(), &dir, &file);
    (void)dir;
    return file;
}

// The name of the command folder directly under parent whose command is command, the first by
// name when several share it (label_of); call with f->lock held.
static bool label_of(const struct fzta_folders *f, str parent, str command, struct buf *out) {
    bool found = false;
    for (size_t i = 0; i < f->paths.len; i++) {
        if (!str_eq(buf_str(&f->commands.items[i]), command)) continue;
        str path = buf_str(&f->paths.items[i]);
        struct buf dir = FZTA_BUF;
        dir_of(path, &dir);
        bool under = str_eq(buf_str(&dir), parent) || (parent.len == 0 && str_eq(buf_str(&dir), STR(".")));
        buf_drop(&dir);
        if (!under) continue;
        str name = base_of(path);
        if (!found || str_compare(name, buf_str(out)) < 0) {
            buf_clear(out);
            buf_put(out, name);
            found = true;
        }
    }
    return found;
}

void fzta_folders_open(struct fzta_folders *f, const struct fzt_strings *path, struct fzt_strings *out) {
    platform_mutex_lock(&f->lock);
    for (size_t i = 0; i < path->len; i++) {
        struct buf parent = FZTA_BUF;
        fzt_path_join(&parent, out, fzt_is_windows());
        str name = buf_str(&path->items[i]);
        struct buf joined = FZTA_BUF;
        join2(buf_str(&parent), name, &joined);
        struct buf low = {0};
        lower(buf_str(&joined), &low);
        struct buf label = FZTA_BUF;
        if (!fzt_strings_has(&f->all, buf_str(&low)) && label_of(f, buf_str(&parent), name, &label)) {
            fzt_strings_push(out, buf_str(&label));
        } else {
            fzt_strings_push(out, name);
        }
        buf_drop(&label);
        fzt_text_drop(&low);
        buf_drop(&joined);
        buf_drop(&parent);
    }
    platform_mutex_unlock(&f->lock);
}

static void load_children(void *self, str parent_path, struct fzt_items *out) {
    struct fzta_folders *f = self;
    struct buf command = FZTA_BUF;
    platform_mutex_lock(&f->lock);
    const struct buf *c = command_at(f, parent_path);
    bool known = c != nullptr;
    if (known) buf_put(&command, buf_str(c));
    platform_mutex_unlock(&f->lock);
    if (!known) {
        buf_drop(&command);
        return;
    }
    struct fzta_rows rows = {0};
    struct fzta_cause err = {0};
    if (fzta_folder_rows(buf_str(&command), &rows, &err) != status_ok) {
        fzta_said_or(&err, STR("it failed"));
        struct buf name = FZTA_BUF;
        buf_format(&name, "folder %.*s", (int)command.len, command.ptr);
        struct buf text = FZTA_BUF;
        fzta_log_failure(STR(""), buf_str(&name), STR(""), &err, &text);
        struct fzt_item *it = fzt_items_push(out);
        fzt_strings_push(&it->fields, STR("this folder didn't load"));
        fzt_strings_push(&it->fields, buf_str(&text));
        it->property_of = -1;
        buf_drop(&text);
        buf_drop(&name);
    }
    for (size_t i = 0; i < rows.len; i++) {
        const struct fzta_row *r = &rows.items[i];
        // A folder's rows pick something: quick, never a takeover.
        struct fzt_item *it = fzt_items_push(out);
        fzt_strings_push(&it->fields, buf_str(&r->name));
        if (r->description.len > 0) fzt_strings_push(&it->fields, buf_str(&r->description));
        it->property_of = -1;
        it->quick = true;
        str action = buf_str(&r->action);
        if (action.len > 0) {
            fzt_item_set_action(it, STR("command"), action);
            if (str_starts_with(action, STR(FZTA_FOLDER_PREFIX))) {
                it->has_children = true;
                struct buf path = FZTA_BUF;
                join2(parent_path, buf_str(&r->name), &path);
                fzta_folders_add(f, buf_str(&path),
                                 str_slice(action, sizeof FZTA_FOLDER_PREFIX - 1,
                                           action.len - (sizeof FZTA_FOLDER_PREFIX - 1)));
                buf_drop(&path);
            }
        }
    }
    fzta_rows_drop(&rows);
    fzta_cause_drop(&err);
    buf_drop(&command);
}

// A command folder lists live state, so it is read again every time.
static bool is_volatile(void *self, str parent_path) {
    struct fzta_folders *f = self;
    platform_mutex_lock(&f->lock);
    bool known = command_at(f, parent_path) != nullptr;
    platform_mutex_unlock(&f->lock);
    return known;
}

// The command folders whose built-in is searched (the open windows), sorted.
static void searched_folders(void *self, struct fzt_strings *out) {
    struct fzta_folders *f = self;
    struct fzt_strings found = {0};
    platform_mutex_lock(&f->lock);
    for (size_t i = 0; i < f->paths.len; i++) {
        struct fzt_strings words = {0};
        fzt_fields(buf_str(&f->commands.items[i]), &words);
        const struct fzta_builtin *b = words.len > 0 ? fzta_builtin_find(buf_str(&words.items[0])) : nullptr;
        if (b != nullptr && b->searched) fzt_strings_push(&found, buf_str(&f->paths.items[i]));
        fzt_strings_drop(&words);
    }
    platform_mutex_unlock(&f->lock);
    // Sorted by bytes, as the Rust's sort of Strings.
    for (size_t i = 1; i < found.len; i++) {
        for (size_t k = i; k > 0 && str_compare(buf_str(&found.items[k - 1]), buf_str(&found.items[k])) > 0; k--) {
            struct buf t = found.items[k];
            found.items[k] = found.items[k - 1];
            found.items[k - 1] = t;
        }
    }
    for (size_t i = 0; i < found.len; i++) fzt_strings_push(out, buf_str(&found.items[i]));
    fzt_strings_drop(&found);
}

// --- A folder's rows ----------------------------------------------------------------------------

void fzta_rows_from_text(str text, struct fzta_rows *out) {
    while (text.len > 0) {
        size_t nl = str_find(text, STR("\n"));
        str line = str_slice(text, 0, nl);
        text = nl < text.len ? str_slice(text, nl + 1, text.len - nl - 1) : STR("");
        while (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
        if (line.len == 0) continue;
        str f[3] = {STR(""), STR(""), STR("")};
        for (size_t i = 0; i < 3; i++) {
            size_t tab = str_find(line, STR("\t"));
            f[i] = str_slice(line, 0, tab);
            if (tab == line.len) break;
            line = str_slice(line, tab + 1, line.len - tab - 1);
        }
        fzta_rows_push(out, f[0], f[1], f[2]);
    }
}

struct ran {
    struct buf output;
    struct platform_exit_status exit;
};

// Runs the folder's program, an outsider, and gathers what it prints and how it exits: the
// outsider door's site for a command folder (c-checker's outsider_sites).
STATUS static enum status fzta_folder_program(str program, const str *args, size_t count, struct ran *out,
                                              struct error *err) {
    struct platform_queue *q = platform_queue_new(alloc_heap(), sizeof(struct platform_input));
    struct platform_started started = {0};
    struct platform_spawn spawn = {
        .run = platform_run_outsider,
        .outsider = program,
        .args = args,
        .arg_count = count,
        .hidden = true,
    };
    if (platform_process_start(1, &spawn, q, &started, err) != status_ok) {
        platform_queue_unref(q);
        return status_failed;
    }
    if (started.input != nullptr) platform_child_input_close(started.input);
    bool ended = false;
    bool exited = false;
    out->exit = (struct platform_exit_status){platform_exit_code, 0};
    while (!(ended && exited)) {
        struct platform_input in;
        if (!platform_queue_recv(q, &in)) break;
        if (in.kind == platform_input_job_output) {
            const struct platform_bytes *b = platform_input_bytes(&in);
            if (b->len > 0) buf_put(&out->output, (str){(const char *)b->ptr, b->len});
            ended = ended || b->end;
        } else if (in.kind == platform_input_exited && platform_input_exited_pid(&in) == started.pid) {
            out->exit = platform_input_exit_status(&in);
            exited = true;
        }
        platform_input_free(&in);
    }
    if (started.input != nullptr) platform_child_input_free(started.input);
    platform_queue_unref(q);
    return status_ok;
}

static bool exited_well(const struct platform_exit_status *e) {
    return e->kind == platform_exit_code && e->code == 0;
}

STATUS enum status fzta_folder_rows(str command, struct fzta_rows *out, struct fzta_cause *err) {
    struct fzta_step s;
    if (fzta_resolve(command, &s, err) != status_ok) return status_failed;
    enum status st = status_failed;
    struct buf label = FZTA_BUF;
    fzta_step_label(&s, &label);
    if (s.kind == fzta_step_builtin) {
        if (!s.b->lists) {
            fzta_failf(err, "%s doesn't list anything, so it can't fill a folder", s.b->name);
        } else {
            struct fzta_ctx ctx = {STR("")};
            st = fzta_builtin_rows(s.b, &ctx, &s.args, out, err);
        }
    } else if (s.role) {
        fzta_failf(err,
                   "%.*s is a role of the world, whose output is never read: a folder of its rows waits on the role "
                   "answering through the language (ORD-166)",
                   (int)label.len, label.ptr);
    } else {
        struct buf path = FZTA_BUF;
        if (fzta_program_path(buf_str(&s.args.items[0]), &path, err) == status_ok) {
            str *args = fzta_strs_of(&s.args);
            struct ran ran = {.output = FZTA_BUF};
            struct error why;
            if (fzta_folder_program(buf_str(&path), &args[1], s.args.len - 1, &ran, &why) != status_ok) {
                fzta_detail(err, error_text(&why));
                fzta_failf(err, "%.*s failed without saying why", (int)label.len, label.ptr);
            } else if (!exited_well(&ran.exit)) {
                // What it printed, its output and errors together (the Rust's was its standard
                // error alone), is the failure's whole account.
                struct buf exit = FZTA_BUF;
                fzta_exit_text(&ran.exit, &exit);
                fzta_detail(err, buf_str(&exit));
                str said = fzt_trim_space(buf_str(&ran.output));
                if (said.len > 0) {
                    fzta_told(err, said);
                } else {
                    fzta_failf(err, "%.*s failed without saying why", (int)label.len, label.ptr);
                }
                buf_drop(&exit);
            } else {
                fzta_rows_from_text(buf_str(&ran.output), out);
                st = status_ok;
            }
            buf_drop(&ran.output);
            fzta_strs_free(args, s.args.len);
        }
        buf_drop(&path);
    }
    buf_drop(&label);
    fzta_step_drop(&s);
    return st;
}
