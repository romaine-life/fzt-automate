// The sessions role's palette rows grafted into the menu (Go: palette.go; the Rust's palette.rs).
#include <sessions/world_shell.h>

#include "fzta.h"

// Go's bufio.Scanner's longest token.
#define MAX_ROW ((size_t)1024 * 1024)

STATUS enum status fzta_read_palette_rows(str text, struct fzt_strings *rows, struct fzta_cause *err) {
    while (text.len > 0) {
        size_t nl = str_find(text, STR("\n"));
        str line = str_slice(text, 0, nl);
        text = nl < text.len ? str_slice(text, nl + 1, text.len - nl - 1) : STR("");
        if (line.len > MAX_ROW) {
            fzta_detail(err, STR("bufio.Scanner: token too long"));
            return status_failed;
        }
        while (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
        if (line.len > 0) fzt_strings_push(rows, line);
    }
    return status_ok;
}

void fzta_palette_fields(str name, str desc, struct fzt_item *item) {
    str raw[2] = {name, desc};
    size_t count = desc.len > 0 ? 2 : 1;
    bool plain = true;
    for (size_t i = 0; i < count; i++) {
        struct buf f = FZTA_BUF;
        fzt_strip_ansi(&f, raw[i]);
        plain = plain && str_eq(buf_str(&f), raw[i]);
        fzt_strings_push(&item->fields, buf_str(&f));
        buf_drop(&f);
    }
    if (plain) return;
    for (size_t i = 0; i < count; i++) fzt_parse_ansi(FZT_PUSH(&item->styled_fields), raw[i]);
}

void fzta_palette_pick(const struct fzt_item *item, str text, bool has_input, struct buf *out) {
    str target = item->has_action ? buf_str(&item->action_target) : STR("");
    buf_put(out, target);
    if (has_input) {
        buf_put_byte(out, '\t');
        buf_put(out, text);
    }
}

// The fields of a tab-separated line, pointing into it.
static size_t split_tabs(str line, str *out, size_t cap) {
    size_t n = 0;
    for (;;) {
        size_t tab = str_find(line, STR("\t"));
        if (n < cap) out[n] = str_slice(line, 0, tab);
        n++;
        if (tab == line.len) break;
        line = str_slice(line, tab + 1, line.len - tab - 1);
    }
    return n;
}

// A depth as Rust's usize parses one: digits, a '+' allowed first.
static bool parse_depth(str s, size_t *out) {
    if (s.len > 0 && s.ptr[0] == '+') s = str_slice(s, 1, s.len - 1);
    if (s.len == 0) return false;
    size_t n = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        size_t d = (size_t)(s.ptr[i] - '0');
        if (n > (SIZE_MAX - d) / 10) return false;
        n = n * 10 + d;
    }
    *out = n;
    return true;
}

static bool tag_separator(uint32_t c) {
    return c == ',' || fzt_is_space(c);
}

static void push_tags(str s, struct fzt_strings *out) {
    size_t at = 0;
    size_t start = 0;
    while (at < s.len) {
        size_t here = at;
        uint32_t c = utf8_next(s, &at);
        if (tag_separator(c)) {
            if (here > start) fzt_strings_push(out, str_slice(s, start, here - start));
            start = at;
        }
    }
    if (s.len > start) fzt_strings_push(out, str_slice(s, start, s.len - start));
}

// Alt+Tab opens the main menu at its open windows, so they are there whatever the menu holds, none at all included.
static void graft_windows(struct fzt_items *items) {
    for (size_t i = 0; i < items->len; i++) {
        const struct fzt_item *it = &items->items[i];
        if (it->parent_idx == -1 && it->has_action && str_eq(buf_str(&it->action_kind), STR("command")) &&
            str_eq(buf_str(&it->action_target), STR(FZTA_FOLDER_PREFIX FZTA_WINDOWS_FOLDER))) {
            return;
        }
    }
    struct fzt_item *f = fzt_items_push(items);
    fzt_strings_push(&f->fields, STR(FZTA_WINDOWS_FOLDER));
    fzt_strings_push(&f->fields, STR("The open windows"));
    f->parent_idx = -1;
    f->property_of = -1;
    fzt_set(&f->path, STR(FZTA_WINDOWS_FOLDER));
    f->injected = true;
    fzt_item_set_action(f, STR("command"), STR(FZTA_FOLDER_PREFIX FZTA_WINDOWS_FOLDER));
}

void fzta_graft_shell(struct fzt_items *items) {
    struct fzt_item *it = fzt_items_push(items);
    fzt_strings_push(&it->fields, STR("shell"));
    fzt_strings_push(&it->fields, STR("A new tab with a shell"));
    it->parent_idx = -1;
    it->property_of = -1;
    fzt_set(&it->path, STR("shell"));
    it->injected = true;
    fzt_item_set_action(it, STR("command"), STR("tool:" SESSIONS_SHELL_ROLE));
}

void fzta_graft_palette(struct fzt_items *items, const struct fzt_strings *rows) {
    if (rows->len == 0) return;
    graft_windows(items);
    size_t folder = items->len;
    for (size_t i = 0; i < items->len; i++) {
        const struct fzt_item *it = &items->items[i];
        if (it->parent_idx == -1 && it->fields.len > 0 && str_eq(fzt_item_name(it), STR(FZTA_SAVED_PALETTE_FOLDER))) {
            folder = i;
            break;
        }
    }
    if (folder == items->len) {
        struct fzt_item *f = fzt_items_push(items);
        fzt_strings_push(&f->fields, STR(FZTA_PALETTE_FOLDER));
        fzt_strings_push(&f->fields, STR("Tabs, windows and the world's own functions"));
        f->parent_idx = -1;
        f->property_of = -1;
        fzt_set(&f->path, STR(FZTA_PALETTE_FOLDER));
        f->injected = true;
    }
    items->items[folder].has_children = true;
    items->items[folder].tag_default = true;
    struct fzt_indexes stack = {0};
    *FZT_PUSH(&stack) = folder;
    for (size_t r = 0; r < rows->len; r++) {
        str f[6];
        size_t n = split_tabs(buf_str(&rows->items[r]), f, 6);
        size_t depth = 0;
        if (n < 5 || !parse_depth(f[0], &depth) || depth >= stack.len) continue;
        stack.len = depth + 1;
        size_t parent = stack.items[depth];
        size_t idx = items->len;
        struct fzt_item *it = fzt_items_push(items);
        fzta_palette_fields(f[1], f[2], it);
        it->depth = (int64_t)depth + 1;
        it->parent_idx = (int64_t)parent;
        it->property_of = -1;
        it->injected = true;
        const struct fzt_item *p = &items->items[parent];
        struct buf path = FZTA_BUF;
        buf_format(&path, "%.*s \xE2\x80\xBA %.*s", (int)p->path.len, p->path.ptr, (int)fzt_item_name(it).len,
                   fzt_item_name(it).ptr);
        fzt_set(&it->path, buf_str(&path));
        buf_drop(&path);
        fzt_set(&it->input, f[3]);
        fzt_item_set_action(it, STR(FZTA_PALETTE_ACTION), f[4]);
        if (n > 5) {
            push_tags(f[5], &it->tags);
            it->has_tags = it->tags.len > 0;
        }
        struct fzt_item *pp = &items->items[parent];
        *FZT_PUSH(&pp->children) = idx;
        if (parent != folder) {
            // A row with rows under it is a sub-menu: entering it is the pick.
            pp->has_children = true;
            pp->has_action = false;
            buf_clear(&pp->action_kind);
            buf_clear(&pp->action_target);
            buf_clear(&pp->input);
        }
        *FZT_PUSH(&stack) = idx;
    }
    FZT_LIST_DROP(&stack);
}
