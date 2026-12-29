// The menu's trees as fzt-automate's records (fzt-automate.tree, gen/fzta_records/records.proto; include/fzta_trees.h),
// read and saved through its calls (src/asks.c), which the line's end answers: fzt-frontend, by ix/outside, or the
// database here where `settings reads menu ix` says so. A birth's wad and a release with --bring fill the database.
//
// - The menu is the one tree whose id ends in -menu (fzt-frontend's <owner>-menu); its owner's bookmarks are
//   <owner>-bookmarks. Any other tree is one a ref names.
// - The menu as fzt's loader reads it (fzta_trees_menu_yaml) is read here as fzt-frontend's GET read it out: an entry
//   that is a ref and its labels alone (name, description, tags) is the tree it names, the tree's entries its children
//   and its labels kept, the tree's empty folders left out; a ref to a tree ix hasn't, back to one it is inside, or
//   past ten deep, is its labels alone. A ref with no name isn't a folder: the tree's entries stand in its place (the
//   bookmarks name the google tree so, whose one entry is its folder).
#include "fzta.h"
#include "fzta_trees.h"

#include "fzta_records/types.h"
#include "platform/core.h"

#include <wad_born.h>

// How deep refs are read in, as fzt-frontend's MAX_REF_DEPTH.
#define TREES_REF_DEPTH 10U

// ---- every tree, read at once

struct tree_got {
    const struct fzta_rec_tree *tree; // the arena's copy
};

struct tree_set {
    struct alloc_arena arena;
    struct tree_got *items; // the arena's
    size_t len;
};

STATUS static enum status trees_read(struct tree_set *s, struct error *err) {
    *s = (struct tree_set){0};
    alloc_arena_init(&s->arena, alloc_heap());
    struct fzta_rec_trees_answer answer;
    if (fzta_ask_trees(&s->arena.allocator, &answer, err) != status_ok) {
        return status_failed;
    }
    s->items = ALLOC(&s->arena.allocator, struct tree_got, answer.trees.len + 1);
    for (size_t i = 0; i < answer.trees.len; i++) {
        s->items[s->len++] = (struct tree_got){&answer.trees.items[i]};
    }
    return status_ok;
}

static void trees_drop(struct tree_set *s) {
    alloc_arena_finish(&s->arena);
}

static const struct tree_got *tree_find(const struct tree_set *s, str id) {
    for (size_t i = 0; i < s->len; i++) {
        if (str_eq(s->items[i].tree->id, id)) return &s->items[i];
    }
    return nullptr;
}

#define TREES_MENU_SUFFIX "-menu"

static bool is_menu_id(str id) {
    return id.len > sizeof TREES_MENU_SUFFIX - 1 && str_ends_with(id, STR(TREES_MENU_SUFFIX));
}

// The menu: the one tree whose id ends in -menu.
STATUS static enum status tree_menu(const struct tree_set *s, const struct fzta_rec_tree **out, struct error *err) {
    *out = nullptr;
    size_t menus = 0;
    struct buf names = FZTA_BUF;
    for (size_t i = 0; i < s->len; i++) {
        str id = s->items[i].tree->id;
        if (!is_menu_id(id)) continue;
        *out = s->items[i].tree;
        buf_format(&names, "%s%.*s", menus++ > 0 ? ", " : "", (int)id.len, id.ptr);
    }
    enum status st = status_ok;
    if (menus == 0) {
        error_set(err, "ix has no menu yet: none was brought into it");
        st = status_failed;
    } else if (menus > 1) {
        error_set(err, "ix holds %zu menus (%.*s), where a wad brings one", menus, (int)names.len, names.ptr);
        *out = nullptr;
        st = status_failed;
    }
    buf_drop(&names);
    return st;
}

// The id of the tree which names, appended to id.
STATUS static enum status tree_id(const struct tree_set *s, enum fzta_tree which, struct buf *id, struct error *err) {
    const struct fzta_rec_tree *menu = nullptr;
    if (tree_menu(s, &menu, err) != status_ok) return status_failed;
    if (which == fzta_tree_menu) {
        buf_put(id, menu->id);
    } else {
        buf_put(id, str_slice(menu->id, 0, menu->id.len - (sizeof TREES_MENU_SUFFIX - 1)));
        buf_put(id, STR("-bookmarks"));
    }
    return status_ok;
}

// ---- the menu as fzt's loader reads it

static void yaml_quote(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char ch = (unsigned char)s.ptr[i];
        if (ch == '"') buf_put(out, STR("\\\""));
        else if (ch == '\\') buf_put(out, STR("\\\\"));
        else if (ch == '\n') buf_put(out, STR("\\n"));
        else if (ch == '\t') buf_put(out, STR("\\t"));
        else if (ch == '\r') buf_put(out, STR("\\r"));
        else if (ch < 0x20 || ch == 0x7f) buf_format(out, "\\x%02x", ch);
        else if (ch == 0xEF && i + 2 < s.len && (unsigned char)s.ptr[i + 1] == 0xBB &&
                 (unsigned char)s.ptr[i + 2] == 0xBF) {
            buf_put(out, STR("\\ufeff"));
            i += 2;
        } else buf_put_byte(out, (char)ch);
    }
    buf_put_byte(out, '"');
}

static void pad(struct buf *out, size_t indent) {
    for (size_t i = 0; i < indent; i++) buf_put_byte(out, ' ');
}

static void yaml_text(struct buf *out, size_t indent, const char *key, str v) {
    if (v.len == 0) return;
    pad(out, indent);
    buf_format(out, "  %s: ", key);
    yaml_quote(v, out);
    buf_put_byte(out, '\n');
}

// The music keys of the bookmarks, which outside ix are links to a program of the PC's (spotify-ctl:next), as ix's own command.
static str music_of(str url) {
    return str_eq(url, STR("spotify-ctl:next"))     ? STR("music next")
           : str_eq(url, STR("spotify-ctl:prev"))   ? STR("music previous")
           : str_eq(url, STR("spotify-ctl:toggle")) ? STR("music toggle")
                                                    : STR("");
}

// An entry's own lines, all but its children.
static void yaml_head(struct buf *out, size_t indent, const struct fzta_rec_entry *e) {
    pad(out, indent);
    buf_put(out, STR("- name: "));
    yaml_quote(e->name, out);
    buf_put_byte(out, '\n');
    yaml_text(out, indent, "description", e->description);
    const str music = music_of(e->url);
    yaml_text(out, indent, "url", music.len > 0 ? STR("") : e->url);
    yaml_text(out, indent, "action", music.len > 0 ? music : e->action);
    if (e->hidden) {
        pad(out, indent);
        buf_put(out, STR("  hidden: true\n"));
    }
    if (e->quick || music.len > 0) {
        pad(out, indent);
        buf_put(out, STR("  quick: true\n"));
    }
    yaml_text(out, indent, "input", e->input);
    for (size_t t = 0; t < e->tags.len; t++) {
        if (t == 0) {
            pad(out, indent);
            buf_put(out, STR("  tags:\n"));
        }
        pad(out, indent);
        buf_put(out, STR("    - "));
        yaml_quote(e->tags.items[t], out);
        buf_put_byte(out, '\n');
    }
}

// An entry that stands for the tree its ref names: a ref and its labels alone.
static bool is_ref(const struct fzta_rec_entry *e) {
    return e->ref.len > 0 && e->url.len == 0 && e->action.len == 0 && e->input.len == 0 && !e->hidden && !e->quick &&
           e->children == nullptr;
}

// A folder with nothing in it and nothing to run, which a ref's tree leaves out where it is read in.
static bool is_empty_folder(const struct fzta_rec_entry *e) {
    return e->children != nullptr && e->children->entries.len == 0 && e->action.len == 0 && e->url.len == 0 &&
           e->ref.len == 0;
}

struct trees_inside {
    str ids[TREES_REF_DEPTH];
    size_t len;
};

static void yaml_entries(const struct tree_set *s, const struct fzta_rec_entry_list *list, struct trees_inside *in,
                         bool read_in, size_t indent, struct buf *out);

static void yaml_children(struct buf *out, size_t indent, str inner) {
    if (inner.len == 0) return;
    pad(out, indent);
    buf_put(out, STR("  children:\n"));
    buf_put(out, inner);
}

static void yaml_entries(const struct tree_set *s, const struct fzta_rec_entry_list *list, struct trees_inside *in,
                         bool read_in, size_t indent, struct buf *out) {
    for (size_t i = 0; i < list->len; i++) {
        const struct fzta_rec_entry *e = &list->items[i];
        if (read_in && is_empty_folder(e)) continue;
        const bool nameless = is_ref(e) && e->name.len == 0;
        if (!nameless) yaml_head(out, indent, e);
        struct buf inner = FZTA_BUF;
        if (is_ref(e)) {
            bool inside = in->len >= TREES_REF_DEPTH;
            for (size_t k = 0; k < in->len && !inside; k++) inside = str_eq(in->ids[k], e->ref);
            const struct tree_got *target = inside ? nullptr : tree_find(s, e->ref);
            if (target != nullptr) {
                in->ids[in->len++] = e->ref;
                yaml_entries(s, &target->tree->entries, in, true, nameless ? indent : indent + 4, nameless ? out : &inner);
                in->len--;
            }
        } else if (e->children != nullptr) {
            yaml_entries(s, &e->children->entries, in, false, indent + 4, &inner);
        }
        yaml_children(out, indent, buf_str(&inner));
        buf_drop(&inner);
    }
}

enum status fzta_trees_menu_yaml(struct buf *yaml, size_t *count, int64_t *version, struct fzta_cause *err) {
    struct tree_set s;
    struct error why;
    const struct fzta_rec_tree *menu = nullptr;
    enum status st = trees_read(&s, &why);
    const bool read = st == status_ok;
    if (st == status_ok) st = tree_menu(&s, &menu, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        err->no_menu = read;
        for (size_t i = 0; i < s.len; i++) err->no_menu = err->no_menu && !is_menu_id(s.items[i].tree->id);
        fzta_menu_fail(err, STR("ix's menu can't be read"));
    } else {
        size_t start = yaml->len;
        struct trees_inside in = {0};
        yaml_entries(&s, &menu->entries, &in, false, 0, yaml);
        if (yaml->len == start) buf_put(yaml, STR("[]\n"));
        *count = menu->entries.len;
        *version = menu->version;
    }
    trees_drop(&s);
    return st;
}

// ---- a tree as text

static void json_entries(yyjson_mut_doc *doc, yyjson_mut_val *arr, const struct fzta_rec_entry_list *list) {
    for (size_t i = 0; i < list->len; i++) {
        const struct fzta_rec_entry *e = &list->items[i];
        yyjson_mut_val *o = yyjson_mut_obj(doc);
        const struct {
            const char *key;
            str v;
        } texts[] = {{"name", e->name},     {"description", e->description}, {"url", e->url},
                     {"action", e->action}, {"input", e->input},             {"ref", e->ref}};
        for (size_t k = 0; k < sizeof texts / sizeof texts[0]; k++) {
            if (texts[k].v.len > 0) yyjson_mut_obj_add_strncpy(doc, o, texts[k].key, texts[k].v.ptr, texts[k].v.len);
        }
        if (e->hidden) yyjson_mut_obj_add_bool(doc, o, "hidden", true);
        if (e->quick) yyjson_mut_obj_add_bool(doc, o, "quick", true);
        if (e->tags.len > 0) {
            yyjson_mut_val *tags = yyjson_mut_arr(doc);
            for (size_t t = 0; t < e->tags.len; t++) {
                yyjson_mut_arr_add_strncpy(doc, tags, e->tags.items[t].ptr, e->tags.items[t].len);
            }
            yyjson_mut_obj_add_val(doc, o, "tags", tags);
        }
        if (e->children != nullptr) {
            yyjson_mut_val *kids = yyjson_mut_arr(doc);
            json_entries(doc, kids, &e->children->entries);
            yyjson_mut_obj_add_val(doc, o, "children", kids);
        }
        yyjson_mut_arr_append(arr, o);
    }
}

enum status fzta_trees_get(enum fzta_tree which, struct buf *json, int64_t *version, struct error *err) {
    *version = 0;
    struct tree_set s;
    struct buf id = FZTA_BUF;
    enum status st = trees_read(&s, err);
    if (st == status_ok) st = tree_id(&s, which, &id, err);
    if (st == status_ok) {
        const struct tree_got *got = tree_find(&s, buf_str(&id));
        yyjson_alc alc = fzta_json_alc();
        yyjson_mut_doc *doc = yyjson_mut_doc_new(&alc);
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        yyjson_mut_doc_set_root(doc, arr);
        if (got != nullptr) {
            json_entries(doc, arr, &got->tree->entries);
            *version = got->tree->version;
        }
        size_t len = 0;
        char *text = yyjson_mut_write_opts(doc, 0, &alc, &len, nullptr);
        if (text == nullptr) fault("a tree yyjson can't write");
        buf_put(json, (str){text, len});
        alc.free(alc.ctx, text);
        yyjson_mut_doc_free(doc);
    }
    buf_drop(&id);
    trees_drop(&s);
    return st;
}

// The entries of a JSON list, made from a; where says which entry for a refusal ("/top/folder").
STATUS static enum status entries_of(yyjson_val *v, struct allocator *a, str where, struct fzta_rec_entry_list *out,
                                     struct error *err);

STATUS static enum status entry_of(yyjson_val *o, struct allocator *a, str where, struct fzta_rec_entry *e,
                                   struct error *err) {
    if (!yyjson_is_obj(o)) {
        error_set(err, "%.*s: an entry that isn't an object", (int)where.len, where.ptr);
        return status_failed;
    }
    *e = (struct fzta_rec_entry){0};
    struct {
        const char *key;
        str *to;
    } const texts[] = {{"name", &e->name},     {"description", &e->description}, {"url", &e->url},
                       {"action", &e->action}, {"input", &e->input},             {"ref", &e->ref}};
    size_t i = 0;
    size_t max = 0;
    yyjson_val *key = nullptr;
    yyjson_val *val = nullptr;
    yyjson_obj_foreach(o, i, max, key, val) {
        str k = {yyjson_get_str(key), yyjson_get_len(key)};
        if (yyjson_is_null(val)) continue;
        bool known = false;
        bool kind = true;
        for (size_t t = 0; t < sizeof texts / sizeof texts[0] && !known; t++) {
            if (!str_eq(k, str_from(texts[t].key))) continue;
            known = true;
            kind = yyjson_is_str(val);
            if (kind) *texts[t].to = lang_str_copy(a, (str){yyjson_get_str(val), yyjson_get_len(val)});
        }
        if (!known && (str_eq(k, STR("hidden")) || str_eq(k, STR("quick")))) {
            known = true;
            kind = yyjson_is_bool(val);
            if (kind) *(str_eq(k, STR("hidden")) ? &e->hidden : &e->quick) = yyjson_get_bool(val);
        }
        if (!known && str_eq(k, STR("tags"))) {
            known = true;
            kind = yyjson_is_arr(val);
            size_t ti = 0;
            size_t tmax = 0;
            yyjson_val *tag = nullptr;
            e->tags = (struct lang_strs){0};
            if (kind) {
                yyjson_arr_foreach(val, ti, tmax, tag) {
                    if (!yyjson_is_str(tag)) kind = false;
                    else lang_strs_push(a, &e->tags, (str){yyjson_get_str(tag), yyjson_get_len(tag)});
                }
            }
        }
        if (!known && str_eq(k, STR("children"))) {
            known = true;
            kind = yyjson_is_arr(val);
            if (kind) {
                struct buf inner = FZTA_BUF;
                buf_format(&inner, "%.*s/%.*s", (int)where.len, where.ptr, (int)e->name.len, e->name.ptr);
                e->children = ALLOC_ZEROED(a, struct fzta_rec_children, 1);
                enum status st = entries_of(val, a, buf_str(&inner), &e->children->entries, err);
                buf_drop(&inner);
                if (st != status_ok) return status_failed;
            }
        }
        if (!known) {
            error_set(err, "%.*s: \"%.*s\" is a key the menu's records don't hold", (int)where.len, where.ptr,
                      (int)k.len, k.ptr);
            return status_failed;
        }
        if (!kind) {
            error_set(err, "%.*s: \"%.*s\" isn't the kind of value it is", (int)where.len, where.ptr, (int)k.len,
                      k.ptr);
            return status_failed;
        }
    }
    return status_ok;
}

static enum status entries_of(yyjson_val *v, struct allocator *a, str where, struct fzta_rec_entry_list *out,
                              struct error *err) {
    *out = (struct fzta_rec_entry_list){0};
    if (!yyjson_is_arr(v)) {
        error_set(err, "%.*s: the entries aren't a list", (int)where.len, where.ptr);
        return status_failed;
    }
    size_t n = yyjson_arr_size(v);
    out->items = n > 0 ? ALLOC_ZEROED(a, struct fzta_rec_entry, n) : nullptr;
    size_t i = 0;
    size_t max = 0;
    yyjson_val *item = nullptr;
    yyjson_arr_foreach(v, i, max, item) {
        if (entry_of(item, a, where, &out->items[out->len], err) != status_ok) return status_failed;
        out->len++;
    }
    return status_ok;
}

// fzt-frontend's own check of a menu (its store's checkMenu): every action reads as words, a quote never left open.
// The action a pick runs, as its actionOf: none for a ref, a URL, a folder or a link; else the action less folder:, or
// the name.
static void menu_problems(const struct fzta_rec_entry_list *list, str where, struct buf *problems) {
    for (size_t i = 0; i < list->len; i++) {
        const struct fzta_rec_entry *e = &list->items[i];
        struct buf here = FZTA_BUF;
        buf_format(&here, "%.*s/%.*s", (int)where.len, where.ptr, (int)(e->name.len > 0 ? e->name.len : 1),
                   e->name.len > 0 ? e->name.ptr : "?");
        str line = STR("");
        bool url = str_find(e->action, STR("://")) < e->action.len || str_starts_with(e->action, STR("http:")) ||
                   str_starts_with(e->action, STR("https:")) || str_starts_with(e->action, STR("mailto:"));
        bool folder = e->children != nullptr && e->children->entries.len > 0;
        if (e->ref.len > 0 || (e->action.len > 0 && url)) {
            line = STR("");
        } else if (e->action.len > 0) {
            line = str_starts_with(e->action, STR("folder:")) ? str_slice(e->action, 7, e->action.len - 7) : e->action;
        } else if (!folder && e->url.len == 0) {
            line = e->name;
        }
        struct fzt_strings words = {0};
        struct fzta_cause why = {0};
        if (line.len > 0 && fzta_split_args(line, &words, &why) != status_ok) {
            buf_format(problems, "%s%.*s: a quote in its action is never closed", problems->len > 0 ? "; " : "",
                       (int)here.len, here.ptr);
        }
        fzta_cause_drop(&why);
        fzt_strings_drop(&words);
        if (e->children != nullptr) menu_problems(&e->children->entries, buf_str(&here), problems);
        buf_drop(&here);
    }
}

// As fzt-frontend stamps a save: JavaScript's toISOString, UTC to the millisecond.
static void stamp(struct buf *out) {
    date_format(out, date_of_ms(platform_unix_ms()), "2006-01-02T15:04:05.000Z07:00");
}

enum status fzta_trees_put_id(str id, str json, int64_t base_version, int64_t *version, struct error *err) {
    struct tree_set s;
    struct alloc_arena made;
    alloc_arena_init(&made, alloc_heap());
    struct buf now = FZTA_BUF;
    struct buf problems = FZTA_BUF;
    yyjson_read_err rerr = {0};
    yyjson_doc *doc = nullptr;
    enum status st = trees_read(&s, err);
    const struct tree_got *got = st == status_ok ? tree_find(&s, id) : nullptr;
    int64_t current = got != nullptr ? got->tree->version : 0;
    if (st == status_ok && base_version != current) {
        error_set(err, FZTA_TREES_CONFLICT);
        st = status_failed;
    }
    struct fzta_rec_tree record = {.id = id, .version = current + 1};
    if (st == status_ok) {
        doc = fzta_json_read(json, &rerr);
        if (doc == nullptr) {
            error_set(err, "the tree isn't JSON: %s at byte %zu", rerr.msg != nullptr ? rerr.msg : "unreadable", rerr.pos);
            st = status_failed;
        }
    }
    if (st == status_ok) st = entries_of(yyjson_doc_get_root(doc), &made.allocator, STR(""), &record.entries, err);
    if (st == status_ok && is_menu_id(id)) {
        menu_problems(&record.entries, STR(""), &problems);
        if (problems.len > 0) {
            error_set(err, "the menu wasn't saved: %.*s", (int)problems.len, problems.ptr);
            st = status_failed;
        }
    }
    if (st == status_ok) {
        stamp(&now);
        record.updated_at = buf_str(&now);
        bool moved = false;
        st = fzta_ask_save(&record, current, &moved, err);
        if (st == status_ok && moved) {
            error_set(err, FZTA_TREES_CONFLICT);
            st = status_failed;
        }
    }
    if (st == status_ok) *version = record.version;
    if (doc != nullptr) yyjson_doc_free(doc);
    buf_drop(&problems);
    buf_drop(&now);
    alloc_arena_finish(&made);
    trees_drop(&s);
    return st;
}

enum status fzta_trees_put(enum fzta_tree which, str json, int64_t base_version, int64_t *version, struct error *err) {
    struct tree_set s;
    struct buf id = FZTA_BUF;
    enum status st = trees_read(&s, err);
    if (st == status_ok) st = tree_id(&s, which, &id, err);
    trees_drop(&s);
    if (st == status_ok) st = fzta_trees_put_id(buf_str(&id), json, base_version, version, err);
    buf_drop(&id);
    return st;
}

// ---- its entries, to delete one of

void fzta_tree_entries_drop(struct fzta_tree_entries *e) {
    for (size_t i = 0; i < e->len; i++) {
        buf_drop(&e->items[i].tree);
        buf_drop(&e->items[i].name);
        buf_drop(&e->items[i].about);
    }
    FZT_LIST_DROP(e);
}

static size_t entries_inside(const struct fzta_rec_entry *e) {
    size_t n = 0;
    for (size_t i = 0; e->children != nullptr && i < e->children->entries.len; i++) {
        n += 1 + entries_inside(&e->children->entries.items[i]);
    }
    return n;
}

// list's entries, each and then those in it; path is the folder's, and at its places, depth of them.
static void entries_list(const struct fzta_rec_tree *t, const struct fzta_rec_entry_list *list, str path, uint32_t *at,
                         size_t depth, struct fzta_tree_entries *out) {
    if (depth == FZTA_ENTRY_DEPTH) return;
    for (size_t i = 0; i < list->len; i++) {
        const struct fzta_rec_entry *e = &list->items[i];
        at[depth] = (uint32_t)i;
        struct fzta_tree_entry *row = FZT_PUSH(out);
        *row = (struct fzta_tree_entry){.tree = FZTA_BUF, .name = FZTA_BUF, .about = FZTA_BUF, .version = t->version,
                                        .depth = depth + 1, .inside = entries_inside(e)};
        for (size_t k = 0; k <= depth; k++) row->at[k] = at[k];
        buf_put(&row->tree, t->id);
        if (path.len > 0) buf_format(&row->name, "%.*s \xE2\x80\xBA ", (int)path.len, path.ptr);
        buf_put(&row->name, e->name.len > 0 ? e->name : STR("(no name)"));
        buf_put(&row->about, e->url.len > 0      ? e->url
                             : e->action.len > 0 ? e->action
                             : e->ref.len > 0    ? STR("a link to another tree, which stays")
                                                 : e->description);
        if (e->children == nullptr) continue;
        struct buf inner = FZTA_BUF;
        buf_put(&inner, buf_str(&row->name)); // the list may move as it grows
        entries_list(t, &e->children->entries, buf_str(&inner), at, depth + 1, out);
        buf_drop(&inner);
    }
}

// What the menu calls tree id: the name of the row that shows it, in list or a folder of it; none when no row does.
static str tree_called(const struct fzta_rec_entry_list *list, str id) {
    str name = {0};
    for (size_t i = 0; i < list->len && name.len == 0; i++) {
        const struct fzta_rec_entry *e = &list->items[i];
        if (is_ref(e) && str_eq(e->ref, id)) name = e->name;
        else if (e->children != nullptr) name = tree_called(&e->children->entries, id);
    }
    return name;
}

enum status fzta_trees_entries(struct fzta_tree_entries *out, struct error *err) {
    struct tree_set s;
    enum status st = trees_read(&s, err);
    uint32_t at[FZTA_ENTRY_DEPTH];
    // The menu's first, then the other trees', each under what the menu calls its tree.
    for (int menus = 1; st == status_ok && menus >= 0; menus--) {
        for (size_t i = 0; i < s.len; i++) {
            const struct fzta_rec_tree *t = s.items[i].tree;
            if (is_menu_id(t->id) != (menus == 1)) continue;
            str name = {0};
            for (size_t k = 0; menus == 0 && k < s.len && name.len == 0; k++) {
                name = tree_called(&s.items[k].tree->entries, t->id);
            }
            entries_list(t, &t->entries, menus == 0 && name.len == 0 ? t->id : name, at, 0, out);
        }
    }
    trees_drop(&s);
    return st;
}

enum status fzta_trees_forget(const struct fzta_tree_entry *e, struct error *err) {
    struct buf now = FZTA_BUF;
    stamp(&now);
    bool moved = false;
    enum status st = fzta_ask_forget(buf_str(&e->tree), e->at, e->depth, e->version, buf_str(&now), &moved, err);
    buf_drop(&now);
    if (st == status_ok && moved) {
        error_set(err, "the menu was changed meanwhile: nothing was deleted, pick it again");
        st = status_failed;
    }
    return st;
}

// ---- a birth's

// One piece of the born file: its trees, put by BringOutside.
STATUS static enum status trees_born_put(void *ctx, const struct wad_born_record *records, size_t count,
                                         struct error *err) {
    struct wad_born_came *came = ctx;
    struct alloc_arena arena;
    alloc_arena_init(&arena, alloc_heap());
    struct fzta_rec_tree *trees = ALLOC_ZEROED(&arena.allocator, struct fzta_rec_tree, count);
    enum status s = status_ok;
    for (size_t i = 0; i < count && s == status_ok; i++) {
        s = lang_decode(&arena.allocator, &fzta_rec_tree_desc, records[i].bytes, &trees[i], err);
    }
    struct fzta_rec_brought_outside in = {};
    s = s == status_ok ? fzta_ask_bring_outside(trees, count, &in, err) : s;
    if (s == status_ok) {
        came->records += count;
        came->put += in.put;
        came->same += in.same;
        for (size_t i = 0; i < in.kept.len; i++) {
            const struct fzta_rec_tree *t = &trees[in.kept.items[i]];
            struct buf how = FZTA_BUF;
            buf_format(&how, "is of %.*s", (int)t->updated_at.len, t->updated_at.ptr);
            wad_born_kept(came, t->id, buf_str(&how));
            buf_drop(&how);
        }
    }
    lang_clear(alloc_heap(), &fzta_rec_brought_outside_desc, &in);
    alloc_arena_finish(&arena);
    return s;
}

enum status fzta_trees_born(str born, struct wad_born_came *came, struct error *err) {
    struct buf path = FZTA_BUF;
    platform_path_join(&path, born, STR(WAD_BORN_FZTA_TREE));
    enum status s = wad_born_load(buf_str(&path), trees_born_put, came, err);
    buf_drop(&path);
    return s;
}
