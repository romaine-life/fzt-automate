// Where a tool's program and settings are (Go: tools.go), and an installed tool's start.
//
// A tool:<name> that names no role of this build is a package installed on this PC, a program Nelson uses by hand
// (kb no-outside-packages-embed-them): its folder is where the old at-update laid every package out and package-tool
// still does, <Program Files>\packages\<name>\current, the current junction leading to the release installed
// (package-tool's pt_pc_folders: %ProgramFiles%, or C:\Program Files when it isn't set). tool:<name> is the program
// named for the package, <name>.exe there; tool:<name>/<file> another file in that folder. The folder is the whole
// answer: nothing asks package-tool or reads its records. A name with no such program fails in one line.
//
// On Linux no package has a folder of its own: tool:<name> is the program of that name on PATH, where the PC's package
// manager puts it, and stays that name; tool:<name>/<file> fails and says so.
//
// launch starts an installed tool's program through the outsider door (fzta_tool_start, one of c-checker's
// outsider_sites), its words typed with no shell, and says so with a ! before it, as every outsider start is shown
// (kb claude-acts-through-ix): a program from outside the world, to be replaced in time.
#include <platform/file.h>
#include <platform/process.h>
#include <platform/reactor.h>
#include <platform/thread.h>

#include "base/ascii.h"
#include "fzta.h"

#ifdef _WIN32

// The packages folder, appended to out.
static void packages_root(struct buf *out) {
    struct buf program_files = FZTA_BUF;
    if (!platform_env(platform_env_program_files, &program_files) || program_files.len == 0) {
        buf_clear(&program_files);
        buf_put(&program_files, STR("C:\\Program Files"));
    }
    platform_path_join(out, buf_str(&program_files), STR("packages"));
    buf_drop(&program_files);
}

#endif

// A word that names one thing in the folder it is joined to: no folder of its own, no way up, no drive.
static bool plain_name(str s) {
    if (s.len == 0 || str_eq(s, STR(".")) || str_eq(s, STR(".."))) return false;
    for (size_t i = 0; i < s.len; i++) {
        if (s.ptr[i] == '/' || s.ptr[i] == '\\' || s.ptr[i] == ':') return false;
    }
    return true;
}

STATUS enum status fzta_tool_path(str name, str file, struct buf *out, struct fzta_cause *err) {
    if (!plain_name(name) || (file.len > 0 && !plain_name(file))) {
        fzta_failf(err, "tool:%.*s%s%.*s names no installed tool: a package's name, then at most one file in it",
                   (int)name.len, name.ptr, file.len > 0 ? "/" : "", (int)file.len, file.ptr);
        return status_failed;
    }
#ifdef _WIN32
    struct buf root = FZTA_BUF;
    packages_root(&root);
    struct buf package = FZTA_BUF;
    struct buf current = FZTA_BUF;
    struct buf leaf = FZTA_BUF;
    struct buf path = FZTA_BUF;
    platform_path_join(&package, buf_str(&root), name);
    platform_path_join(&current, buf_str(&package), STR("current"));
    if (file.len > 0) {
        buf_put(&leaf, file);
    } else {
        buf_format(&leaf, "%.*s.exe", (int)name.len, name.ptr);
    }
    platform_path_join(&path, buf_str(&current), buf_str(&leaf));
    enum status st = status_ok;
    if (platform_is_file(buf_str(&path))) {
        buf_put(out, buf_str(&path));
    } else {
        fzta_failf(err, "tool:%.*s%s%.*s isn't installed here: there is no %.*s", (int)name.len, name.ptr,
                   file.len > 0 ? "/" : "", (int)file.len, file.ptr, (int)path.len, path.ptr);
        st = status_failed;
    }
    buf_drop(&path);
    buf_drop(&leaf);
    buf_drop(&current);
    buf_drop(&package);
    buf_drop(&root);
    return st;
#else
    if (file.len > 0) {
        fzta_failf(err, "tool:%.*s/%.*s: on Linux a package has no folder of its own to find a file in; name the file by "
                        "its path",
                   (int)name.len, name.ptr, (int)file.len, file.ptr);
        return status_failed;
    }
    struct buf path = FZTA_BUF;
    bool there = fzta_which(name, &path);
    buf_drop(&path);
    if (there) {
        buf_put(out, name); // its name, not its path: the PC opens a file it is given the path of, and never runs it
        return status_ok;
    }
    fzta_failf(err, "tool:%.*s isn't installed here: no folder on PATH has it", (int)name.len, name.ptr);
    return status_failed;
#endif
}

bool fzta_tool_program(str path) {
#ifdef _WIN32
    struct buf root = FZTA_BUF;
    packages_root(&root);
    bool in = path.len > root.len + 1 &&
              ascii_same_fold(str_slice(path, 0, root.len), buf_str(&root)) && platform_is_separator(path.ptr[root.len]);
    buf_drop(&root);
    return in;
#else
    (void)path; // there is no such folder: an installed program is started by its name, by the PC
    return false;
#endif
}

void fzta_gather(struct platform_queue *q, const struct platform_started *started, struct fzta_ran *out) {
    if (started->input != nullptr) platform_child_input_close(started->input);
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
        } else if (in.kind == platform_input_exited && platform_input_exited_pid(&in) == started->pid) {
            out->exit = platform_input_exit_status(&in);
            exited = true;
        }
        platform_input_free(&in);
    }
    if (started->input != nullptr) platform_child_input_free(started->input);
}

bool fzta_exited_well(const struct platform_exit_status *e) { return e->kind == platform_exit_code && e->code == 0; }

// What a started tool prints is read and let go until it exits, as Windows gives a program it opens no output to
// fill: a pipe nobody read would stop it once full.
struct tool_started {
    struct platform_queue *q;
    struct platform_started started;
};

static void tool_drain(void *arg) {
    struct tool_started *t = arg;
    struct fzta_ran ran = {.output = FZTA_BUF};
    fzta_gather(t->q, &t->started, &ran);
    buf_drop(&ran.output);
    platform_queue_unref(t->q);
    ALLOC_DROP(alloc_heap(), t, 1);
}

STATUS enum status fzta_tool_start(str program, const str *args, size_t count, str dir, struct error *err) {
    struct tool_started *t = ALLOC(alloc_heap(), struct tool_started, 1);
    *t = (struct tool_started){.q = platform_queue_new(alloc_heap(), sizeof(struct platform_input))};
    struct platform_spawn spawn = {
        .run = platform_run_outsider,
        .outsider = program,
        .args = args,
        .arg_count = count,
        .cwd = dir,
        .front = true,
    };
    if (platform_process_start(1, &spawn, t->q, &t->started, err) != status_ok) {
        platform_queue_unref(t->q);
        ALLOC_DROP(alloc_heap(), t, 1);
        return status_failed;
    }
    struct platform_thread *thread = nullptr;
    struct error why;
    if (platform_thread_start(tool_drain, t, 0, "at-menu-tool", &thread, &why) == status_ok) {
        platform_thread_detach(thread);
        return status_ok;
    }
    // No thread to read it on: it is ended, and its end read here, rather than left to stop on a full pipe.
    platform_job_kill(t->started.job);
    tool_drain(t);
    error_set(err, "%.*s was ended at once: nothing could read what it prints (%.*s)", (int)program.len, program.ptr,
              (int)error_text(&why).len, error_text(&why).ptr);
    return status_failed;
}

// A tool's config folder, tools/<name>/config in his home folder, on this PC alone: a tool with none there has none.
STATUS enum status fzta_tool_config_dir(str name, struct buf *out, struct fzta_cause *err) {
    struct buf profile = FZTA_BUF;
    struct buf tools = FZTA_BUF;
    struct buf named = FZTA_BUF;
    struct buf local = FZTA_BUF;
    (void)platform_home(&profile);
    platform_path_join(&tools, buf_str(&profile), STR("tools"));
    platform_path_join(&named, buf_str(&tools), name);
    platform_path_join(&local, buf_str(&named), STR("config"));
    enum status st = status_failed;
    if (platform_is_dir(buf_str(&local))) {
        buf_put(out, buf_str(&local));
        st = status_ok;
    } else {
        fzta_failf(err, "tool %.*s has no config folder %.*s", (int)name.len, name.ptr, (int)local.len, local.ptr);
    }
    buf_drop(&local);
    buf_drop(&named);
    buf_drop(&tools);
    buf_drop(&profile);
    return st;
}

// A regular file at base with one of exts after it, in out.
static bool found(str base, const str *exts, size_t count, struct buf *out) {
    for (size_t i = 0; i < count; i++) {
        struct buf c = FZTA_BUF;
        buf_put(&c, base);
        buf_put(&c, exts[i]);
        if (platform_is_file(buf_str(&c))) {
            buf_put(out, buf_str(&c));
            buf_drop(&c);
            return true;
        }
        buf_drop(&c);
    }
    return false;
}

static bool has_folder(str name) {
    for (size_t i = 0; i < name.len; i++) {
        if (name.ptr[i] == '/' || name.ptr[i] == '\\') return true;
    }
    return false;
}

bool fzta_which(str name, struct buf *out) {
#ifdef _WIN32
    // PATHEXT isn't one of the variables the world reads (ORD-412): Windows' default stands.
    str exts[5] = {STR(""), STR(".com"), STR(".exe"), STR(".bat"), STR(".cmd")};
    size_t first = 1;
    // The name's extension, as Path::extension reads it, already one of them: the name as it is
    // comes first.
    size_t dot = name.len;
    for (size_t i = name.len; i > 0 && name.ptr[i - 1] != '/' && name.ptr[i - 1] != '\\'; i--) {
        if (name.ptr[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    if (dot < name.len && dot > 0 && name.ptr[dot - 1] != '/' && name.ptr[dot - 1] != '\\') {
        str ext = str_slice(name, dot, name.len - dot);
        for (size_t i = 1; i < 5; i++) {
            bool same = ext.len == exts[i].len;
            for (size_t k = 0; same && k < ext.len; k++) {
                char ch = ext.ptr[k];
                if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                same = ch == exts[i].ptr[k];
            }
            if (same) first = 0;
        }
    }
    const str *e = &exts[first];
    size_t count = 5 - first;
    char sep = ';';
#else
    str exts[1] = {STR("")};
    const str *e = exts;
    size_t count = 1;
    char sep = ':';
#endif
    if (has_folder(name)) return found(name, e, count, out);
    struct buf path = FZTA_BUF;
    if (!platform_env(platform_env_path, &path)) {
        buf_drop(&path);
        return false;
    }
    str rest = buf_str(&path);
    bool hit = false;
    while (!hit) {
        size_t at = 0;
        while (at < rest.len && rest.ptr[at] != sep) at++;
        str dir = str_slice(rest, 0, at);
#ifdef _WIN32
        // split_paths takes a folder's quotes off.
        if (dir.len >= 2 && dir.ptr[0] == '"' && dir.ptr[dir.len - 1] == '"') dir = str_slice(dir, 1, dir.len - 2);
#endif
        struct buf c = FZTA_BUF;
        platform_path_join(&c, dir, name);
        hit = found(buf_str(&c), e, count, out);
        buf_drop(&c);
        if (at == rest.len) break;
        rest = str_slice(rest, at + 1, rest.len - at - 1);
    }
    buf_drop(&path);
    return hit;
}
