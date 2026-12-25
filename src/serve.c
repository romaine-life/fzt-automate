// The at menu's app: in the one process, fzt-automate's menu app (fzta_menu_app) draws the menus
// the sessions role asks for, each in a pane (the Rust's serve.rs).
//
// It speaks ix/language's resident.proto on a menu channel it opens on its World
// (lang_channel_menu): the core sends ToResident (a menu's start, its input, a resize, its close),
// the app FromResident (a menu's cells drawn, its end). The channel serves the program the app's
// World is named for, which is how a menu finds it. Nothing is dialled and nothing is encoded.
//
// Each menu runs on a thread of its own; the run thread hands it its input, and waits in
// lang_channel_recv between records, its stopping spot for a move (ORD-817): a menu thread takes
// its input only from the run thread, so a held run thread holds its menus too. A menu sends on
// the channel itself, each record whole, so two menus' records never interleave.
#include <inttypes.h>

#include <platform/file.h>
#include <platform/thread.h>
#include <retry.h>
#include <language.h>
#include <fzt_terminal.h>

#include "fzta.h"

// How long the app waits, once its channel has ended, for its menus to end before it says so; it
// waits on after that, since they use its channel and World.
#define SERVE_DRAIN_MS 10000U

struct menu;

struct menus {
    struct menu **items;
    size_t len;
    size_t cap;
};

struct server {
    struct lang_channel *ch;
    struct lang_world *world; // the app's
    struct fzta_reach reach;  // the app's World and line to the core, each menu thread's too
    fzta_menu_run run;
    // Under lock: the menus running, and how many threads are still to end.
    struct platform_mutex lock;
    struct retry_ready *ended; // told as each menu thread ends
    struct menus menus;
    size_t running;
};

struct menu {
    struct server *srv;
    struct lang_menu_start *start; // owned
    struct fzt_served screen;      // taken by the run
    struct fzt_served_input input;
    uint32_t id;
};

// --- Frames out ----------------------------------------------------------------------------------

// Sends from (taken) to the core; false once the channel has ended.
static bool send(struct server *srv, struct lang_from_resident *from) {
    bool sent = lang_channel_send(srv->ch, from);
    lang_free(alloc_heap(), &lang_from_resident_desc, from);
    return sent;
}

static struct lang_colour *colour(fzt_color c) {
    if ((c & FZT_COLOR_VALID) == 0) return nullptr;
    struct lang_colour *out = lang_new(alloc_heap(), &lang_colour_desc);
    if (fzt_color_is_rgb(c)) {
        out->kind = lang_colour_rgb;
        out->value = (uint32_t)(c & 0xFFFFFFU);
    } else {
        out->kind = lang_colour_indexed;
        out->value = (uint32_t)(c & 0xFFFFFFFFU);
    }
    return out;
}

static struct lang_style *style_of(struct fzt_style s) {
    struct lang_style *out = lang_new(alloc_heap(), &lang_style_desc);
    out->fg = colour(s.fg);
    out->bg = colour(s.bg);
    out->bright = (s.attrs & FZT_BOLD) != 0;
    out->dim = (s.attrs & FZT_DIM) != 0;
    out->italics = (s.attrs & FZT_ITALIC) != 0;
    out->blink = (s.attrs & FZT_BLINK) != 0;
    out->reverse = (s.attrs & FZT_REVERSE) != 0;
    out->strikethrough = (s.attrs & FZT_STRIKETHROUGH) != 0;
    out->underline = (s.attrs & FZT_UNDERLINE) != 0 ? lang_underline_single : lang_underline_none;
    return out;
}

static struct lang_draw_op *op(struct lang_draw *d) {
    return lang_list_push(alloc_heap(), &lang_draw_op_desc, &d->ops);
}

// Row y of frame as runs of cells, one run for each stretch in one style.
static void draw_row(struct lang_draw *d, const struct fzt_mem_screen *frame, int64_t y) {
    struct allocator *a = alloc_heap();
    struct lang_run *run = nullptr;
    struct fzt_style run_style = {0};
    for (int64_t x = 0; x < frame->w; x++) {
        str text;
        struct fzt_style s;
        size_t width = fzt_mem_screen_cell(frame, x, y, &text, &s);
        if (width == 0) continue; // a wide cluster's right half
        if (text.len == 0) text = STR(" ");
        if (run == nullptr || !fzt_style_eq(s, run_style)) {
            run = lang_new(a, &lang_run_desc);
            run->row = (uint32_t)y;
            run->col = (uint32_t)x;
            run->style = style_of(s);
            run_style = s;
            lang_draw_op_set_run(op(d), run);
        }
        struct lang_cell *c = lang_list_push(a, &lang_cell_desc, &run->cells);
        c->text = lang_str_copy(a, text);
        c->width = (uint32_t)width;
    }
}

static bool row_same(const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown, int64_t y) {
    for (int64_t x = 0; x < frame->w; x++) {
        str t1;
        str t2;
        struct fzt_style s1;
        struct fzt_style s2;
        size_t w1 = fzt_mem_screen_cell(frame, x, y, &t1, &s1);
        size_t w2 = fzt_mem_screen_cell(shown, x, y, &t2, &s2);
        if (w1 != w2 || !str_eq(t1, t2) || !fzt_style_eq(s1, s2)) return false;
    }
    return true;
}

void fzta_frame_draw(const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown, struct lang_draw *d) {
    struct allocator *a = alloc_heap();
    bool whole = shown == nullptr || shown->w != frame->w || shown->h != frame->h;
    if (whole) {
        struct lang_clear *c = lang_new(a, &lang_clear_desc);
        c->cols = (uint32_t)frame->w;
        c->rows = (uint32_t)frame->h;
        lang_draw_op_set_clear(op(d), c);
    }
    for (int64_t y = 0; y < frame->h; y++) {
        if (!whole && row_same(frame, shown, y)) continue;
        draw_row(d, frame, y);
    }
    if (whole || shown->cursor_x != frame->cursor_x || shown->cursor_y != frame->cursor_y) {
        struct lang_cursor *c = lang_new(a, &lang_cursor_desc);
        c->visible = frame->cursor_x >= 0 && frame->cursor_y >= 0;
        if (c->visible) {
            c->col = (uint32_t)frame->cursor_x;
            c->row = (uint32_t)frame->cursor_y;
        }
        lang_draw_op_set_cursor(op(d), c);
    }
}

// The menu's screen drew frame (fzt_served_output's draw): its changed rows go out as cells.
STATUS static enum status menu_draw(void *self, const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown,
                                    struct error *err) {
    struct menu *m = self;
    struct allocator *a = alloc_heap();
    struct lang_menu_draw *md = lang_new(a, &lang_menu_draw_desc);
    md->menu = m->id;
    md->draw = lang_new(a, &lang_draw_desc);
    fzta_frame_draw(frame, shown, md->draw);
    struct lang_from_resident *from = lang_new(a, &lang_from_resident_desc);
    lang_from_resident_set_draw(from, md);
    if (send(m->srv, from)) return status_ok;
    error_set(err, "the menu's channel has ended");
    return status_failed;
}

// What the menu wrote to its standard error, drawn where the menu was, as the Rust drew those bytes:
// a line a row, from the top.
static void draw_errors(struct menu *m, str text) {
    struct allocator *a = alloc_heap();
    struct lang_menu_draw *md = lang_new(a, &lang_menu_draw_desc);
    md->menu = m->id;
    md->draw = lang_new(a, &lang_draw_desc);
    uint32_t row = 0;
    while (text.len > 0 && row < m->start->rows) {
        size_t nl = str_find(text, STR("\n"));
        str line = str_slice(text, 0, nl);
        if (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
        struct lang_run *run = lang_new(a, &lang_run_desc);
        run->row = row++;
        size_t at = 0;
        uint32_t col = 0;
        while (at < line.len && col < m->start->cols) {
            size_t from = at;
            (void)utf8_next(line, &at);
            str ch = str_slice(line, from, at - from);
            uint32_t w = (uint32_t)fzt_width(ch);
            struct lang_cell *c = lang_list_push(a, &lang_cell_desc, &run->cells);
            c->text = lang_str_copy(a, ch);
            c->width = w == 0 ? 1 : w;
            col += c->width;
        }
        lang_draw_op_set_run(op(md->draw), run);
        text = nl < text.len ? str_slice(text, nl + 1, text.len - nl - 1) : STR("");
    }
    struct lang_from_resident *from = lang_new(a, &lang_from_resident_desc);
    lang_from_resident_set_draw(from, md);
    (void)send(m->srv, from);
}

// --- Rows and picks ------------------------------------------------------------------------------

void fzta_picker_rows(const struct lang_row *rows, size_t count, struct buf *out) {
    for (size_t i = 0; i < count; i++) {
        const struct lang_row *r = &rows[i];
        buf_format(out, "%" PRIu32 "\t%.*s\t%.*s\t%.*s\t%" PRIu32 "\t", r->depth, (int)r->name.len, r->name.ptr,
                   (int)r->description.len, r->description.ptr, (int)r->hint.len, r->hint.ptr, r->id);
        for (size_t t = 0; t < r->tags.len; t++) {
            if (t != 0) buf_put_byte(out, ' ');
            buf_put(out, r->tags.items[t]);
        }
        buf_put_byte(out, '\n');
    }
}

bool fzta_picker_output(int code, str out, uint32_t *row, struct buf *text) {
    size_t end = 0;
    while (end < out.len && out.ptr[end] != '\r' && out.ptr[end] != '\n') end++;
    str line = str_slice(out, 0, end);
    size_t tab = str_find(line, STR("\t"));
    str id = str_slice(line, 0, tab);
    str rest = tab == line.len ? STR("") : str_slice(line, tab + 1, line.len - tab - 1);
    size_t at = 0;
    while (at < id.len && (id.ptr[at] == ' ' || id.ptr[at] == '\t' || id.ptr[at] == '\n' || id.ptr[at] == '\r' ||
                           id.ptr[at] == '\f' || id.ptr[at] == '\v')) {
        at++;
    }
    if (at < id.len && id.ptr[at] == '+') at++;
    id = str_slice(id, at, id.len - at);
    if (code != 0 || id.len == 0) return false;
    uint64_t n = 0;
    bool over = false;
    for (size_t i = 0; i < id.len; i++) {
        if (id.ptr[i] < '0' || id.ptr[i] > '9') return false;
        uint64_t d = (uint64_t)(id.ptr[i] - '0');
        if (n > (UINT64_MAX - d) / 10) over = true;
        else n = n * 10 + d;
    }
    *row = over ? UINT32_MAX : (uint32_t)n;
    buf_put(text, rest);
    return true;
}

static bool is_pick(const struct lang_menu_start *s) {
    return s->run != nullptr ? lang_app_run_get_fzt_automate_pick(s->run) != nullptr
                             : s->args.len > 0 && str_eq(s->args.items[0], STR(FZTA_PICK_ARG));
}

// --- Menus ---------------------------------------------------------------------------------------

static void menu_free(struct menu *m) {
    fzt_served_input_drop(&m->input);
    lang_free(alloc_heap(), &lang_menu_start_desc, m->start);
    ALLOC_DROP(alloc_heap(), m, 1);
}

// The menu's own thread: it runs, then says how it ended.
static void menu_thread(void *arg) {
    struct menu *m = arg;
    struct server *srv = m->srv;
    struct allocator *a = alloc_heap();
    struct buf rows = FZTA_BUF;
    fzta_picker_rows(m->start->items.items, m->start->items.len, &rows);
    struct buf out = FZTA_BUF;
    struct buf errout = FZTA_BUF;
    // It reaches the world by the app's World and line, as the run thread does, but is given them rather than made its
    // run thread: whether the app is at its stopping spot is the run thread's alone to say. A menu that said it last,
    // as it closed, left the app never at one, and no move could go.
    fzta_reach_give(srv->reach);
    struct fzta_menu_io io = {
        .start = m->start,
        .rows = buf_str(&rows),
        .screen = &m->screen,
        .out = &out,
        .errout = &errout,
    };
    int code = srv->run(&io);
    if (io.screen != nullptr) fzt_served_drop(io.screen);
    if (errout.len > 0) draw_errors(m, buf_str(&errout));

    platform_mutex_lock(&srv->lock);
    for (size_t i = 0; i < srv->menus.len; i++) {
        if (srv->menus.items[i] == m) {
            srv->menus.items[i] = srv->menus.items[--srv->menus.len];
            break;
        }
    }
    platform_mutex_unlock(&srv->lock);

    struct lang_menu_exit *exit = lang_new(a, &lang_menu_exit_desc);
    exit->menu = m->id;
    exit->code = code;
    exit->output = lang_str_copy(a, buf_str(&out));
    if (is_pick(m->start)) {
        exit->pick = lang_new(a, &lang_picker_answer_desc);
        uint32_t row = 0;
        struct buf text = FZTA_BUF;
        if (fzta_picker_output(code, buf_str(&out), &row, &text)) {
            lang_picker_answer_set_row(exit->pick, row);
        } else {
            lang_picker_answer_set_cancelled(exit->pick, lang_new(a, &lang_done_desc));
        }
        exit->pick->text = lang_str_copy(a, buf_str(&text));
        buf_drop(&text);
    }
    struct lang_from_resident *from = lang_new(a, &lang_from_resident_desc);
    lang_from_resident_set_exit(from, exit);
    (void)send(srv, from);
    buf_drop(&errout);
    buf_drop(&out);
    buf_drop(&rows);
    menu_free(m);

    platform_mutex_lock(&srv->lock);
    srv->running--;
    retry_ready_tell(srv->ended); // under the lock, so the drain never frees it before this returns
    platform_mutex_unlock(&srv->lock);
}

// A menu that couldn't start ends at once with code 1, as the Rust's unreadable open frame did.
static void exit_at_once(struct server *srv, uint32_t id) {
    struct lang_menu_exit *exit = lang_new(alloc_heap(), &lang_menu_exit_desc);
    exit->menu = id;
    exit->code = 1;
    struct lang_from_resident *from = lang_new(alloc_heap(), &lang_from_resident_desc);
    lang_from_resident_set_exit(from, exit);
    (void)send(srv, from);
}

static void start_menu(struct server *srv, struct lang_menu_start *start) {
    struct menu *m = ALLOC(alloc_heap(), struct menu, 1);
    *m = (struct menu){.srv = srv, .start = start, .id = start->menu};
    fzt_served_open(&m->screen, &m->input, start->cols, start->rows,
                    (struct fzt_served_output){.self = m, .draw = menu_draw});
    platform_mutex_lock(&srv->lock);
    *FZT_PUSH(&srv->menus) = m;
    srv->running++;
    platform_mutex_unlock(&srv->lock);
    struct platform_thread *t = nullptr;
    struct error why;
    if (platform_thread_start(menu_thread, m, 0, "fzta-menu", &t, &why) == status_ok) {
        platform_thread_detach(t);
        return;
    }
    platform_mutex_lock(&srv->lock);
    srv->menus.len--;
    srv->running--;
    platform_mutex_unlock(&srv->lock);
    fzt_served_drop(&m->screen);
    uint32_t id = m->id;
    menu_free(m);
    exit_at_once(srv, id);
}

// The running menu numbered id; call with srv->lock held.
static struct menu *find(struct server *srv, uint32_t id) {
    for (size_t i = 0; i < srv->menus.len; i++) {
        if (srv->menus.items[i]->id == id) return srv->menus.items[i];
    }
    return nullptr;
}

// --- Input ---------------------------------------------------------------------------------------

struct named {
    enum lang_named_key from;
    enum tui_key to;
    uint32_t ch; // a keypad key that types this
};

static const struct named named_keys[] = {
    {lang_key_enter, tui_key_enter, 0},
    {lang_key_tab, tui_key_tab, 0},
    {lang_key_escape, tui_key_esc, 0},
    {lang_key_backspace, tui_key_backspace, 0},
    {lang_key_insert, tui_key_insert, 0},
    {lang_key_delete, tui_key_delete, 0},
    {lang_key_home, tui_key_home, 0},
    {lang_key_end, tui_key_end, 0},
    {lang_key_page_down, tui_key_page_down, 0},
    {lang_key_page_up, tui_key_page_up, 0},
    {lang_key_back_tab, tui_key_back_tab, 0},
    {lang_key_up, tui_key_up, 0},
    {lang_key_down, tui_key_down, 0},
    {lang_key_left, tui_key_left, 0},
    {lang_key_right, tui_key_right, 0},
    {lang_key_kp_enter, tui_key_enter, 0},
    {lang_key_kp_slash, tui_key_char, '/'},
    {lang_key_kp_star, tui_key_char, '*'},
    {lang_key_kp_minus, tui_key_char, '-'},
    {lang_key_kp_plus, tui_key_char, '+'},
    {lang_key_kp_period, tui_key_char, '.'},
    {lang_key_kp_zero, tui_key_char, '0'},
    {lang_key_kp_one, tui_key_char, '1'},
    {lang_key_kp_two, tui_key_char, '2'},
    {lang_key_kp_three, tui_key_char, '3'},
    {lang_key_kp_four, tui_key_char, '4'},
    {lang_key_kp_five, tui_key_char, '5'},
    {lang_key_kp_six, tui_key_char, '6'},
    {lang_key_kp_seven, tui_key_char, '7'},
    {lang_key_kp_eight, tui_key_char, '8'},
    {lang_key_kp_nine, tui_key_char, '9'},
};

static tui_key_modifiers mods(bool shift, bool meta, bool ctrl) {
    return (shift ? TUI_KEY_SHIFT : 0) | (meta ? TUI_KEY_ALT : 0) | (ctrl ? TUI_KEY_CONTROL : 0);
}

size_t fzta_key_events(const struct lang_key *k, struct tui_event *out, size_t cap) {
    tui_key_modifiers m = mods(k->shift, k->meta, k->ctrl);
    size_t n = 0;
    const str *text = lang_key_get_text(k);
    if (text != nullptr) {
        size_t at = 0;
        while (at < text->len && n < cap) {
            uint32_t ch = utf8_next(*text, &at);
            out[n++] = (struct tui_event){.kind = tui_event_key, .key = tui_key_new(tui_char(ch), m)};
        }
    }
    const enum lang_named_key *named = lang_key_get_named(k);
    if (named != nullptr && cap > 0) {
        struct tui_key_code code = {0};
        bool found = false;
        if (*named >= lang_key_f1 && *named <= lang_key_f12) {
            code = tui_fkey((uint8_t)(*named - lang_key_f1 + 1));
            found = true;
        }
        for (size_t i = 0; !found && i < sizeof named_keys / sizeof named_keys[0]; i++) {
            if (named_keys[i].from != *named) continue;
            code = named_keys[i].to == tui_key_char ? tui_char(named_keys[i].ch) : tui_key_code(named_keys[i].to);
            found = true;
        }
        if (found) out[n++] = (struct tui_event){.kind = tui_event_key, .key = tui_key_new(code, m)};
    }
    for (size_t i = 0; i < n; i++) {
        if (k->keypad) out[i].key.state |= TUI_KEY_STATE_KEYPAD;
    }
    return n;
}

bool fzta_mouse_event(const struct lang_mouse *mo, struct tui_event *out) {
    struct tui_mouse_event e = {
        .column = (uint16_t)(mo->col > UINT16_MAX ? UINT16_MAX : mo->col),
        .row = (uint16_t)(mo->row > UINT16_MAX ? UINT16_MAX : mo->row),
        .modifiers = mods(mo->shift, mo->meta, mo->ctrl),
    };
    // A button or action from the wire past the ones named takes no event.
    if ((uint32_t)mo->button > (uint32_t)lang_mouse_button_11 || (uint32_t)mo->action > (uint32_t)lang_mouse_motion) {
        return false;
    }
    switch (mo->button) {
    case lang_mouse_button_wheel_up:
        e.kind = tui_mouse_scroll_up;
        break;
    case lang_mouse_button_wheel_down:
        e.kind = tui_mouse_scroll_down;
        break;
    case lang_mouse_button_wheel_left:
        e.kind = tui_mouse_scroll_left;
        break;
    case lang_mouse_button_wheel_right:
        e.kind = tui_mouse_scroll_right;
        break;
    case lang_mouse_button_left:
    case lang_mouse_button_middle:
    case lang_mouse_button_right:
        e.button = mo->button == lang_mouse_button_left     ? tui_mouse_left
                   : mo->button == lang_mouse_button_middle ? tui_mouse_middle
                                                            : tui_mouse_right;
        e.kind = mo->action == lang_mouse_press     ? tui_mouse_down
                 : mo->action == lang_mouse_release ? tui_mouse_up
                                                    : tui_mouse_drag;
        break;
    case lang_mouse_button_none:
        if (mo->action != lang_mouse_motion) return false;
        e.kind = tui_mouse_moved;
        break;
    case lang_mouse_button_8:
    case lang_mouse_button_9:
    case lang_mouse_button_10:
    case lang_mouse_button_11:
        return false;
    }
    *out = (struct tui_event){.kind = tui_event_mouse, .mouse = e};
    return true;
}

static void menu_input(const struct fzt_served_input *in, const struct lang_menu_input *mi) {
    const struct lang_key *k = lang_menu_input_get_key(mi);
    if (k != nullptr) {
        struct tui_event evs[16];
        size_t n = fzta_key_events(k, evs, sizeof evs / sizeof evs[0]);
        for (size_t i = 0; i < n; i++) fzt_served_event(in, &evs[i]);
        return;
    }
    const struct lang_mouse *mo = lang_menu_input_get_mouse(mi);
    struct tui_event ev;
    if (mo != nullptr && fzta_mouse_event(mo, &ev)) {
        fzt_served_event(in, &ev);
        return;
    }
    const struct lang_paste *p = lang_menu_input_get_paste(mi);
    if (p != nullptr) {
        ev = (struct tui_event){.kind = tui_event_paste, .paste = FZTA_BUF};
        buf_put(&ev.paste, p->text);
        fzt_served_event(in, &ev);
    }
}

// One record from the core.
static void handle(struct server *srv, struct lang_to_resident *to) {
    if (to->message_case == lang_to_resident_is_start) {
        struct lang_menu_start *start = lang_take(&lang_to_resident_desc, to, lang_to_resident_is_start);
        start_menu(srv, start);
        return;
    }
    platform_mutex_lock(&srv->lock);
    const struct lang_menu_input *mi = lang_to_resident_get_input(to);
    const struct lang_menu_resize *mr = lang_to_resident_get_resize(to);
    const struct lang_menu_close *mc = lang_to_resident_get_close(to);
    uint32_t id = mi != nullptr ? mi->menu : mr != nullptr ? mr->menu : mc != nullptr ? mc->menu : 0;
    // A menu that has ended is no longer found: the sessions role hasn't seen its exit yet.
    struct menu *m = (mi != nullptr || mr != nullptr || mc != nullptr) ? find(srv, id) : nullptr;
    if (m != nullptr) {
        if (mi != nullptr) {
            menu_input(&m->input, mi);
        } else if (mr != nullptr && mr->size != nullptr) {
            fzt_served_resize(&m->input, mr->size->cols, mr->size->rows);
        } else if (mc != nullptr) {
            fzt_served_hang_up(&m->input);
        }
    }
    platform_mutex_unlock(&srv->lock);
}

// Whether every menu thread has ended (srv's lock taken here).
static bool menus_ended(void *context) {
    struct server *srv = context;
    platform_mutex_lock(&srv->lock);
    bool ended = srv->running == 0;
    platform_mutex_unlock(&srv->lock);
    return ended;
}

STATUS enum status fzta_serve(struct lang_world *w, fzta_menu_run run, struct lang_world_error *err) {
    struct server srv = {.world = w, .reach = fzta_reach_here(), .run = run};
    srv.reach.world = w;
    if (lang_world_channel(w, lang_channel_menu, &srv.ch, err) != status_ok) {
        fzta_reach_let_go(&srv.reach);
        return status_failed;
    }
    platform_mutex_init(&srv.lock);
    srv.ended = retry_ready_new();
    // The stopping spot: the run thread waits here, and only here, between records.
    void *got = nullptr;
    while (lang_channel_recv(srv.ch, &got)) {
        struct lang_to_resident *to = got;
        handle(&srv, to);
        lang_free(lang_world_allocator(w), &lang_to_resident_desc, to);
    }

    // The channel has ended: every menu ends as cancelled and is waited for, since each uses the
    // channel and the World.
    platform_mutex_lock(&srv.lock);
    for (size_t i = 0; i < srv.menus.len; i++) fzt_served_hang_up(&srv.menus.items[i]->input);
    platform_mutex_unlock(&srv.lock);
    struct error why;
    if (retry_ready_wait(srv.ended, STR("the at menu's menus' end"), SERVE_DRAIN_MS, nullptr, menus_ended, &srv,
                         &why) != status_ok) {
        platform_mutex_lock(&srv.lock);
        size_t running = srv.running;
        platform_mutex_unlock(&srv.lock);
        struct fzta_cause c = {0};
        fzta_detailf(&c, "%zu still running %u seconds after its channel ended", running, SERVE_DRAIN_MS / 1000U);
        fzta_fail(&c, STR("the at menu's app waits for its menus to end"));
        struct buf screen = FZTA_BUF;
        fzta_log_failure(STR(""), STR("menu"), STR(""), &c, &screen);
        buf_drop(&screen);
        fzta_cause_drop(&c);
        // It waits on as long as they take: nothing stops this wait but their end.
        struct retry_stop *never = retry_stop_new();
        (void)retry_ready_wait(srv.ended, STR("the at menu's menus' end"), retry_no_limit, never, menus_ended, &srv,
                               &why);
        retry_stop_free(never);
    }
    FZT_LIST_DROP(&srv.menus);
    retry_ready_free(srv.ended);
    platform_mutex_finish(&srv.lock);
    lang_channel_free(srv.ch);
    fzta_reach_let_go(&srv.reach);
    return status_ok;
}

// args as Go's %q prints a []string.
static void quote_list(const struct lang_strs *args, struct buf *out) {
    buf_put_byte(out, '[');
    for (size_t i = 0; i < args->len; i++) {
        if (i > 0) buf_put_byte(out, ' ');
        fzt_quote(out, args->items[i]);
    }
    buf_put_byte(out, ']');
}

struct rows_reader {
    str rows;
    size_t at;
};

STATUS static enum status rows_read(void *self, void *buffer, size_t cap, size_t *got, struct error *err) {
    (void)err;
    struct rows_reader *r = self;
    size_t n = r->rows.len - r->at < cap ? r->rows.len - r->at : cap;
    if (n > 0) memcpy(buffer, &r->rows.ptr[r->at], n);
    r->at += n;
    *got = n;
    return status_ok;
}

int fzta_serve_menu(struct fzta_menu_io *io) {
    const struct lang_menu_start *s = io->start;
    if (is_pick(s)) {
        struct rows_reader rows = {.rows = io->rows};
        struct fzterm_io pio = {
            .in = {.self = &rows, .read = rows_read},
            .out = io->out,
            .errout = io->errout,
            .screen = io->screen,
            .dir = s->working_directory,
        };
        io->screen = nullptr;
        if (s->run == nullptr) return fzterm_picker_main(&s->args.items[1], s->args.len - 1, &pio);
        // Typed (its FztAutomatePick): fzt's options for its rows (fzta_picker_rows), whose number it prints.
        const struct lang_fzt_automate_pick *pick = lang_app_run_get_fzt_automate_pick(s->run);
        const str options[] = {
            STR("--border"),     STR("--tiered"),
            STR("--title"),      pick->title,
            STR("--nth"),        STR("1"),
            STR("--accept-nth"), STR("4"),
            STR("--header"),     pick->header,
        };
        size_t n = sizeof options / sizeof options[0];
        return fzterm_picker_main(options, pick->header.len > 0 ? n : n - 2, &pio);
    }
    // The main menu, typed (its FztAutomateMenu; kb ix-names-concepts-not-words): no words.
    const struct lang_fzt_automate_menu *menu =
        s->run != nullptr ? lang_app_run_get_fzt_automate_menu(s->run) : nullptr;
    struct fzta_cause c = {0};
    struct buf screen = FZTA_BUF;
    if (menu == nullptr || !menu->main) {
        struct buf d = FZTA_BUF;
        buf_put(&d, STR("the menu app draws the main menu, a picker (their runs) or " FZTA_PICK_ARG ", not "));
        if (s->run != nullptr) {
            lang_case_name(&lang_app_run_desc, s->run->run_case, &d);
        } else {
            quote_list(&s->args, &d);
        }
        fzta_detail(&c, buf_str(&d));
        buf_drop(&d);
        fzta_fail(&c, STR("the world asked the at menu for something it doesn't draw"));
        fzta_log_failure(STR(""), STR("menu"), s->working_directory, &c, &screen);
        buf_put_byte(&screen, '\n');
        buf_put(io->errout, buf_str(&screen));
        buf_drop(&screen);
        fzta_cause_drop(&c);
        return 2;
    }
    struct buf tab = FZTA_BUF;
    struct fzta_menu_options o = fzta_menu_options_of(menu, &tab);
    struct buf cfg = FZTA_BUF;
    fzta_config_dir(&cfg);
    struct error why;
    int code = 1;
    if (platform_dir_create_all(buf_str(&cfg), &why) != status_ok) {
        fzta_detail(&c, error_text(&why));
        fzta_failf(&c, "the at menu couldn't make its folder %.*s", (int)cfg.len, cfg.ptr);
        fzta_on_screen(&c, &screen);
        buf_put_byte(&screen, '\n');
        buf_put(io->errout, buf_str(&screen));
    } else {
        struct fzt_served *on = io->screen;
        io->screen = nullptr;
        code = fzta_main_menu(&o, buf_str(&cfg), io->rows, on, nullptr, io->out, io->errout);
    }
    buf_drop(&screen);
    buf_drop(&cfg);
    buf_drop(&tab);
    fzta_cause_drop(&c);
    return code;
}

int fzta_menu_app(struct lang_world *w) {
    struct lang_world_error err;
    fzta_reach_begin();
    enum status st = fzta_serve(w, fzta_serve_menu, &err);
    fzta_reach_end();
    if (st == status_ok) return 0;
    struct fzta_cause c = {0};
    fzta_world_failed(&c, &err);
    fzta_fail(&c, STR("the at menu's app couldn't open its menu channel"));
    struct buf screen = FZTA_BUF;
    fzta_log_failure(STR(""), STR("menu"), STR(""), &c, &screen);
    buf_drop(&screen);
    fzta_cause_drop(&c);
    return 1;
}
