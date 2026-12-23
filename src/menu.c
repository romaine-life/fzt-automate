// The menu as fzt-automate opens it (Go: menu.go; the Rust's menu.rs and entry.rs's load_menu):
// from its arguments, in the terminal it was started in, or on a screen the sessions role draws.
// The Rust put AT_SCRIPTS first on PATH for the shell's at commands; that went with the shell
// (ORD-412).
#include <platform/file.h>

#include "fzta.h"

struct fzta_menu_options fzta_parse_menu_args(const str *args, size_t count) {
    struct fzta_menu_options o = {.title = STR("What would you like to do?"), .header = STR("Name\tDescription")};
    for (size_t i = 0; i < count; i++) {
        str a = args[i];
        if (str_eq(a, STR("--title")) || str_eq(a, STR("--header"))) {
            if (i + 1 < count) {
                str v = args[i + 1];
                if (str_eq(a, STR("--title"))) {
                    o.title = v;
                } else {
                    o.header = v;
                }
                i++;
            }
        } else if (str_eq(a, STR("--sync"))) {
            o.sync_only = true;
        } else if (str_eq(a, STR("--version"))) {
            o.version = true;
        }
    }
    return o;
}

struct fzta_menu_options fzta_menu_options_of(const struct lang_fzt_automate_menu *menu, struct buf *tab) {
    struct fzta_menu_options o = fzta_parse_menu_args(nullptr, 0);
    if (menu->has_tab) buf_format(tab, "@%u", (unsigned)menu->tab);
    o.tab = buf_str(tab);
    o.client = menu->client;
    o.open = menu->open;
    o.main = menu->main;
    o.run_all = menu->run_all;
    return o;
}

int fzta_closed_code(const struct fzta_menu_options *o) {
    return o->run_all ? 0 : 130;
}

static void command_item(struct fzt_config *cfg, str name, str description, str action) {
    struct fzt_command_item *c = FZT_PUSH(&cfg->frontend_commands);
    *c = (struct fzt_command_item){0};
    fzt_set(&c->name, name);
    fzt_set(&c->description, description);
    fzt_set(&c->action, action);
}

void fzta_menu_config(const struct fzta_menu_options *o, str config_dir, struct fzta_folders *folders,
                      struct fzt_config *out) {
    *out = (struct fzt_config){
        .border = true,
        .tiered = true,
        .depth_penalty = 5,
        .header_lines = 1,
        .provider = &folders->provider,
        .initial_menu_version = fzta_read_menu_version(config_dir),
        .frontend = &fzta_menu_frontend,
    };
    *FZT_PUSH(&out->nth) = 1;
    *FZT_PUSH(&out->accept_nth) = 1;
    fzt_set(&out->title, o->title);
    fzt_strings_push(&out->env_tags, STR("terminal"));
    fzt_set(&out->frontend_name, STR("automate"));
    fzt_set(&out->frontend_version, fzta_version());
    fzt_set(&out->config_dir, config_dir);
    // No edit or save commands: menu-save changes ix's copy of the menu, and a birth brings fzt-frontend's (HOMECFG-213).
    // Deleting an entry for good is menu-delete's (forget.c), in a tab of its own.
    command_item(out, STR("unload"), STR("Clear local menu cache"), STR("unload"));
    command_item(out, STR("sync"), STR("Sync menu from ix's records"), STR("sync"));
    command_item(out, STR("delete"), STR("Delete a menu entry for good, from every PC and the backups"), STR("delete"));
    command_item(out, STR("states"), STR("Toggle state inspector banner (suppresses action execution)"),
                 STR("toggle-states"));
}

void fzta_name_work_rows(struct fzt_items *items, str app) {
    if (app.len == 0) return;
    static const char *const agents[] = {"claude", "codex"};
    for (size_t i = 0; i < items->len; i++) {
        struct fzt_item *it = &items->items[i];
        if (!it->has_action || it->fields.len == 0) continue;
        str target = fzt_trim_space(buf_str(&it->action_target));
        if (!str_starts_with(target, STR("work-on-app "))) continue;
        str agent = fzt_trim_space(str_slice(target, 12, target.len - 12));
        for (size_t k = 0; k < sizeof agents / sizeof agents[0]; k++) {
            if (!str_eq(agent, str_from(agents[k]))) continue;
            buf_clear(&it->fields.items[0]);
            buf_format(&it->fields.items[0], "%s for %.*s", agents[k], (int)app.len, app.ptr);
        }
    }
}

STATUS enum status fzta_load_menu(str cache_file, str header, const struct fzt_strings *palette_rows,
                                  struct fzta_folders *folders, struct fzt_items *out, struct fzta_cause *err) {
    struct fzt_items items = {0};
    if (platform_is_file(cache_file) || platform_is_dir(cache_file)) {
        struct buf text = FZTA_BUF;
        struct error why;
        enum status st = platform_file_read(cache_file, &text, &why);
        if (st == status_ok) st = fzt_load_yaml(buf_str(&text), &items, &why);
        buf_drop(&text);
        if (st != status_ok) {
            fzt_items_drop(&items);
            fzta_detail(err, error_text(&why));
            fzta_fail(err, STR("the saved menu can't be read; :sync fetches it again"));
            return status_failed;
        }
    }
    fzta_graft_palette(&items, palette_rows);
    fzta_folders_reset(folders, &items);
    if (header.len > 0) {
        struct fzt_item *h = fzt_items_push(out);
        h->depth = -1;
        for (;;) {
            size_t tab = str_find(header, STR("\t"));
            fzt_strings_push(&h->fields, str_slice(header, 0, tab));
            if (tab == header.len) break;
            header = str_slice(header, tab + 1, header.len - tab - 1);
        }
    }
    for (size_t i = 0; i < items.len; i++) *fzt_items_push(out) = items.items[i];
    FZT_LIST_DROP(&items);
    return status_ok;
}

// Go's strconv.Atoi: a sign, then decimal digits that fit.
bool fzta_atoi(str s, int64_t *out) {
    bool negative = false;
    if (s.len > 0 && (s.ptr[0] == '+' || s.ptr[0] == '-')) {
        negative = s.ptr[0] == '-';
        s = str_slice(s, 1, s.len - 1);
    }
    if (s.len == 0) return false;
    uint64_t n = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        n = n * 10 + (uint64_t)(s.ptr[i] - '0');
        if (n > (uint64_t)INT64_MAX + (negative ? 1 : 0)) return false;
    }
    *out = negative ? (int64_t)(0 - n) : (int64_t)n;
    return true;
}

int64_t fzta_read_menu_version(str config_dir) {
    struct buf path = FZTA_BUF;
    struct buf text = FZTA_BUF;
    struct error why;
    platform_path_join(&path, config_dir, STR(FZTA_MENU_VERSION_FILE));
    int64_t v = 0;
    if (platform_file_read(buf_str(&path), &text, &why) == status_ok &&
        !fzta_atoi(fzt_trim_space(buf_str(&text)), &v)) {
        v = 0;
    }
    buf_drop(&text);
    buf_drop(&path);
    return v;
}

void fzta_start_folder(str open, struct fzt_strings *out) {
    if (open.len == 0) return;
    for (;;) {
        size_t slash = str_find(open, STR("/"));
        fzt_strings_push(out, str_slice(open, 0, slash));
        if (slash == open.len) return;
        open = str_slice(open, slash + 1, open.len - slash - 1);
    }
}
