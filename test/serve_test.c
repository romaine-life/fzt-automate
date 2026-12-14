// The menu app's tests (the Rust's tests/serve.rs, now over resident.proto on a menu channel): the
// test plays the core on a door of its own, and a menu is started, drawn, given keys and ended on
// the app's channel, with the units under it: rows as the picker's lines, the pick read back, keys
// and clicks typed, and frames as cells.
#include "../src/fzta.h"

#include <ammon_test.h>
#include <fzt_automate.h>
#include <language.h>
#include <platform.h>
#include <tui_event.h>

// ---- the core, played on a door of its own

struct envelopes {
    struct lang_envelope **items;
    size_t len;
    size_t cap;
};

// What the app has said, record by record (each the test's to free).
struct froms {
    struct lang_from_resident **items;
    size_t len;
    size_t cap;
};

struct world {
    struct platform_mutex m;
    struct platform_cond c;
    struct envelopes posted; // under m: what the door was given, not yet taken
    struct lang_door *door;
    struct lang_world *w;
    struct lang_outlet *outlet; // the menu channel's, once it opened
    uint32_t kind;              // the channel's kind
    bool closed;                // the app closed its channel
    struct froms said;
    struct platform_thread *thread;
    enum status served;
};

static void post(void *ctx, struct lang_envelope *e) {
    struct world *w = ctx;
    platform_mutex_lock(&w->m);
    *FZT_PUSH(&w->posted) = e;
    platform_cond_broadcast(&w->c);
    platform_mutex_unlock(&w->m);
}

// Takes what the door was given: the channel's outlet, its records and its close. A request (none
// is made here) ends closed. With w->m held.
static void take(struct world *w) {
    for (size_t i = 0; i < w->posted.len; i++) {
        struct lang_envelope *e = w->posted.items[i];
        if (lang_envelope_channel(e) != 0) {
            switch (lang_envelope_step(e)) {
            case lang_channel_opened:
                w->kind = lang_envelope_channel(e);
                w->outlet = lang_envelope_outlet(e);
                break;
            case lang_channel_record:
                *FZT_PUSH(&w->said) = lang_envelope_take_record(e);
                break;
            case lang_channel_closed:
                w->closed = true;
                break;
            case lang_channel_frame:
                break;
            }
        }
        lang_envelope_free(e);
    }
    w->posted.len = 0;
}

// Waits up to ten seconds, taking what comes, until done(w, arg) holds; whether it did.
static bool wait_until(struct world *w, bool (*done)(struct world *, uint32_t), uint32_t arg) {
    uint64_t deadline = platform_timer_ms() + 10000;
    platform_mutex_lock(&w->m);
    bool ok;
    for (;;) {
        take(w);
        ok = done(w, arg);
        uint64_t now = platform_timer_ms();
        if (ok || now >= deadline) break;
        (void)platform_cond_wait_ms(&w->c, &w->m, deadline - now);
    }
    platform_mutex_unlock(&w->m);
    return ok;
}

static bool opened(struct world *w, uint32_t arg) {
    (void)arg;
    return w->outlet != nullptr;
}

static bool closed(struct world *w, uint32_t arg) {
    (void)arg;
    return w->closed;
}

// The exit of menu id among what the app said, or nullptr.
static const struct lang_menu_exit *exit_of(struct world *w, uint32_t id) {
    for (size_t i = 0; i < w->said.len; i++) {
        const struct lang_menu_exit *e = lang_from_resident_get_exit(w->said.items[i]);
        if (e != nullptr && e->menu == id) return e;
    }
    return nullptr;
}

static bool exited(struct world *w, uint32_t id) {
    return exit_of(w, id) != nullptr;
}

static bool drew(struct world *w, uint32_t id) {
    for (size_t i = 0; i < w->said.len; i++) {
        const struct lang_menu_draw *d = lang_from_resident_get_draw(w->said.items[i]);
        if (d != nullptr && d->menu == id && d->draw != nullptr && d->draw->ops.len > 0) return true;
    }
    return false;
}

static void serve_thread(void *arg) {
    struct world *w = arg;
    struct lang_world_error err;
    w->served = fzta_serve(w->w, fzta_serve_menu, &err);
}

static void world_start(struct world *w) {
    struct buf dir = FZTA_BUF;
    platform_temp_dir(&dir);
    struct buf leaf = FZTA_BUF;
    buf_format(&leaf, "fzta-serve-%u", platform_process_id());
    struct buf cfg = FZTA_BUF;
    platform_path_join(&cfg, buf_str(&dir), buf_str(&leaf));
    struct error why;
    (void)platform_dir_create_all(buf_str(&cfg), &why);
    platform_env_set(platform_env_fzt_config_dir, buf_str(&cfg));
    // The failures it logs go to the world's path for the log, kept in the same folder.
    platform_env_set(platform_env_localappdata, buf_str(&cfg));
    platform_env_set(platform_env_xdg_cache, buf_str(&cfg));
    buf_drop(&cfg);
    buf_drop(&leaf);
    buf_drop(&dir);
    *w = (struct world){0};
    platform_mutex_init(&w->m);
    platform_cond_init(&w->c);
    w->door = lang_door_new(alloc_heap(), post, w);
    struct lang_world_error werr;
    EXPECT_EQ(lang_world_in_process(alloc_heap(), w->door, nullptr, &w->w, &werr), status_ok);
    struct error err;
    EXPECT_EQ(platform_thread_start(serve_thread, w, 0, "serve", &w->thread, &err), status_ok);
    // The app opens its menu channel first.
    EXPECT(wait_until(w, opened, 0));
    EXPECT_EQ(w->kind, (uint32_t)lang_channel_menu);
}

// The core ends the channel: the app's menus end, it closes the channel, and its run returns.
static void world_end(struct world *w) {
    lang_outlet_end(w->outlet);
    platform_thread_join(w->thread);
    EXPECT_EQ(w->served, status_ok);
    EXPECT(wait_until(w, closed, 0));
    lang_outlet_free(w->outlet);
    lang_world_free(w->w);
    lang_door_free(w->door);
    platform_mutex_lock(&w->m);
    take(w);
    platform_mutex_unlock(&w->m);
    for (size_t i = 0; i < w->said.len; i++) lang_free(alloc_heap(), &lang_from_resident_desc, w->said.items[i]);
    FZT_LIST_DROP(&w->said);
    FZT_LIST_DROP(&w->posted);
    platform_cond_finish(&w->c);
    platform_mutex_finish(&w->m);
}

// Sends to (from the app's heap, taken) to the app as the sessions role would.
static void tell(struct world *w, struct lang_to_resident *to) {
    EXPECT(lang_outlet_send(w->outlet, to));
}

static void start(struct world *w, uint32_t id, uint32_t cols, uint32_t rows, const char *const *args, size_t argc,
                  const struct lang_row *items, size_t count) {
    struct allocator *a = lang_outlet_allocator(w->outlet);
    struct lang_menu_start *s = lang_new(a, &lang_menu_start_desc);
    s->menu = id;
    s->cols = cols;
    s->rows = rows;
    for (size_t i = 0; i < argc; i++) lang_strs_push(a, &s->args, str_from(args[i]));
    for (size_t i = 0; i < count; i++) {
        struct lang_row *r = lang_list_push(a, &lang_row_desc, &s->items);
        r->name = lang_str_copy(a, items[i].name);
        r->description = lang_str_copy(a, items[i].description);
        r->id = items[i].id;
    }
    struct lang_to_resident *to = lang_new(a, &lang_to_resident_desc);
    lang_to_resident_set_start(to, s);
    tell(w, to);
}

static void key(struct world *w, uint32_t id, enum lang_named_key named) {
    struct allocator *a = lang_outlet_allocator(w->outlet);
    struct lang_key *k = lang_new(a, &lang_key_desc);
    lang_key_set_named(k, named);
    struct lang_menu_input *mi = lang_new(a, &lang_menu_input_desc);
    mi->menu = id;
    lang_menu_input_set_key(mi, k);
    struct lang_to_resident *to = lang_new(a, &lang_to_resident_desc);
    lang_to_resident_set_input(to, mi);
    tell(w, to);
}

static void close_menu(struct world *w, uint32_t id) {
    struct allocator *a = lang_outlet_allocator(w->outlet);
    struct lang_menu_close *mc = lang_new(a, &lang_menu_close_desc);
    mc->menu = id;
    struct lang_to_resident *to = lang_new(a, &lang_to_resident_desc);
    lang_to_resident_set_close(to, mc);
    tell(w, to);
}

static const struct lang_row two_rows[] = {
    {.name = STR("alpha"), .description = STR("first"), .id = 1},
    {.name = STR("beta"), .description = STR("second"), .id = 2},
};

TEST(a_picker_opens_draws_takes_a_key_and_exits_with_its_pick) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"pick", "--border", "--accept-nth", "5,2,3"};
    start(&w, 7, 60, 12, args, 4, two_rows, 2);
    key(&w, 7, lang_key_down);
    key(&w, 7, lang_key_enter);
    EXPECT(wait_until(&w, exited, 7));
    const struct lang_menu_exit *e = exit_of(&w, 7);
    if (e != nullptr) {
        EXPECT_EQ(e->code, 0);
        EXPECT_STR_EQ(e->output, STR("2\tbeta\tsecond\n"));
        EXPECT(e->pick != nullptr);
        if (e->pick != nullptr) {
            const uint32_t *row = lang_picker_answer_get_row(e->pick);
            EXPECT(row != nullptr && *row == 2);
            EXPECT_STR_EQ(e->pick->text, STR("beta\tsecond"));
        }
    }
    EXPECT(drew(&w, 7));
    world_end(&w);
}

TEST(a_closed_menu_ends_cancelled) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"pick"};
    start(&w, 3, 40, 10, args, 1, two_rows, 2);
    close_menu(&w, 3);
    EXPECT(wait_until(&w, exited, 3));
    const struct lang_menu_exit *e = exit_of(&w, 3);
    if (e != nullptr) {
        EXPECT_EQ(e->code, 130);
        EXPECT_STR_EQ(e->output, STR(""));
        EXPECT(e->pick != nullptr && lang_picker_answer_get_cancelled(e->pick) != nullptr);
    }
    world_end(&w);
}

TEST(a_menu_it_does_not_draw_fails_with_2) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"--nope"};
    start(&w, 4, 40, 10, args, 1, nullptr, 0);
    EXPECT(wait_until(&w, exited, 4));
    const struct lang_menu_exit *e = exit_of(&w, 4);
    if (e != nullptr) {
        EXPECT_EQ(e->code, 2);
        EXPECT(e->pick == nullptr);
    }
    // Its error is drawn into its popup, as the Rust wrote its standard error there.
    bool said = false;
    for (size_t i = 0; i < w.said.len; i++) {
        const struct lang_menu_draw *d = lang_from_resident_get_draw(w.said.items[i]);
        if (d == nullptr || d->menu != 4) continue;
        for (size_t j = 0; j < d->draw->ops.len; j++) {
            const struct lang_run *r = lang_draw_op_get_run(&d->draw->ops.items[j]);
            if (r != nullptr && r->row == 0 && r->cells.len > 4 && str_eq(r->cells.items[0].text, STR("t"))) said = true;
        }
    }
    EXPECT(said);
    world_end(&w);
}

// The channel's end ends a menu still running, which says so, before the app's run returns.
TEST(the_channels_end_ends_its_menus) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"pick"};
    start(&w, 9, 40, 10, args, 1, two_rows, 2);
    // Its first draw shows the menu is running before the channel ends.
    EXPECT(wait_until(&w, drew, 9));
    lang_outlet_end(w.outlet);
    platform_thread_join(w.thread);
    EXPECT_EQ(w.served, status_ok);
    w.thread = nullptr;
    EXPECT(wait_until(&w, closed, 0));
    // The core had ended the channel, so the menu's end went nowhere: only its close is seen.
    EXPECT(exit_of(&w, 9) == nullptr);
    lang_outlet_free(w.outlet);
    lang_world_free(w.w);
    lang_door_free(w.door);
    platform_mutex_lock(&w.m);
    take(&w);
    platform_mutex_unlock(&w.m);
    for (size_t i = 0; i < w.said.len; i++) lang_free(alloc_heap(), &lang_from_resident_desc, w.said.items[i]);
    FZT_LIST_DROP(&w.said);
    FZT_LIST_DROP(&w.posted);
    platform_cond_finish(&w.c);
    platform_mutex_finish(&w.m);
}

// A World the door has closed opens no channel, and the menu app says it failed.
TEST(the_menu_app_fails_when_it_cant_open_its_channel) {
    struct world w = {0};
    platform_mutex_init(&w.m);
    platform_cond_init(&w.c);
    w.door = lang_door_new(alloc_heap(), post, &w);
    struct lang_world_error werr;
    EXPECT_EQ(lang_world_in_process(alloc_heap(), w.door, nullptr, &w.w, &werr), status_ok);
    lang_door_close(w.door, STR("the test closed it"));
    EXPECT_EQ(fzta_menu_app(w.w), 1);
    lang_world_free(w.w);
    lang_door_free(w.door);
    platform_mutex_lock(&w.m);
    take(&w);
    platform_mutex_unlock(&w.m);
    FZT_LIST_DROP(&w.posted);
    platform_cond_finish(&w.c);
    platform_mutex_finish(&w.m);
}

// ---- rows and picks

TEST(rows_are_written_as_the_sessions_role_writes_a_pickers) {
    struct lang_row r = {.depth = 1, .name = STR("a b"), .description = STR("d"), .hint = STR("h"), .id = 42};
    str tags[] = {STR("x"), STR("y")};
    r.tags.items = tags;
    r.tags.len = 2;
    struct buf out = FZTA_BUF;
    fzta_picker_rows(&r, 1, &out);
    EXPECT_STR_EQ(buf_str(&out), STR("1\ta b\td\th\t42\tx y\n"));
    buf_drop(&out);
}

TEST(a_pick_is_read_as_the_sessions_role_reads_one) {
    uint32_t row = 0;
    struct buf text = FZTA_BUF;
    EXPECT(fzta_picker_output(0, STR(" +12\tbeta\tsecond\r\nmore"), &row, &text));
    EXPECT_EQ(row, 12U);
    EXPECT_STR_EQ(buf_str(&text), STR("beta\tsecond"));
    buf_clear(&text);
    EXPECT(!(fzta_picker_output(130, STR("12\tx"), &row, &text)));
    EXPECT(!(fzta_picker_output(0, STR("x\ty"), &row, &text)));
    EXPECT(!(fzta_picker_output(0, STR(""), &row, &text)));
    // As the sessions role reads it: a number past 64 bits is the largest row, one past 32 cut.
    EXPECT(fzta_picker_output(0, STR("99999999999999999999999\t"), &row, &text));
    EXPECT_EQ(row, UINT32_MAX);
    EXPECT(fzta_picker_output(0, STR("4294967297\t"), &row, &text));
    EXPECT_EQ(row, 1U);
    buf_drop(&text);
}

// ---- keys and clicks

TEST(keys_are_typed_as_a_terminal_types_them) {
    struct tui_event ev[4];
    struct lang_key k = {.ctrl = true};
    lang_key_set_text(&k, STR("c"));
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 1U);
    EXPECT(tui_key_code_eq(ev[0].key.code, tui_char('c')));
    EXPECT_EQ(ev[0].key.modifiers, TUI_KEY_CONTROL);

    k = (struct lang_key){.shift = true};
    lang_key_set_named(&k, lang_key_f5);
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 1U);
    EXPECT(tui_key_code_eq(ev[0].key.code, tui_fkey(5)));
    EXPECT_EQ(ev[0].key.modifiers, TUI_KEY_SHIFT);

    k = (struct lang_key){.keypad = true};
    lang_key_set_named(&k, lang_key_kp_seven);
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 1U);
    EXPECT(tui_key_code_eq(ev[0].key.code, tui_char('7')));
    EXPECT((ev[0].key.state & TUI_KEY_STATE_KEYPAD) != 0);

    k = (struct lang_key){0};
    lang_key_set_named(&k, lang_key_escape);
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 1U);
    EXPECT(tui_key_code_eq(ev[0].key.code, tui_key_code(tui_key_esc)));

    // A cluster of several characters types each.
    k = (struct lang_key){0};
    lang_key_set_text(&k, STR("e\xCC\x81"));
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 2U);
    EXPECT(tui_key_code_eq(ev[1].key.code, tui_char(0x301)));

    k = (struct lang_key){0};
    lang_key_set_named(&k, lang_key_win);
    EXPECT_EQ(fzta_key_events(&k, ev, 4), 0U);
}

TEST(clicks_and_the_wheel_are_mouse_events) {
    struct tui_event ev;
    struct lang_mouse m = {.col = 3, .row = 4, .button = lang_mouse_button_left, .action = lang_mouse_press};
    EXPECT(fzta_mouse_event(&m, &ev));
    EXPECT_EQ(ev.mouse.kind, tui_mouse_down);
    EXPECT_EQ(ev.mouse.button, tui_mouse_left);
    EXPECT_EQ(ev.mouse.column, 3);
    EXPECT_EQ(ev.mouse.row, 4);
    m = (struct lang_mouse){.button = lang_mouse_button_right, .action = lang_mouse_release, .ctrl = true};
    EXPECT(fzta_mouse_event(&m, &ev));
    EXPECT_EQ(ev.mouse.kind, tui_mouse_up);
    EXPECT_EQ(ev.mouse.button, tui_mouse_right);
    EXPECT_EQ(ev.mouse.modifiers, TUI_KEY_CONTROL);
    m = (struct lang_mouse){.button = lang_mouse_button_wheel_up};
    EXPECT(fzta_mouse_event(&m, &ev));
    EXPECT_EQ(ev.mouse.kind, tui_mouse_scroll_up);
    m = (struct lang_mouse){.button = lang_mouse_button_none, .action = lang_mouse_motion};
    EXPECT(fzta_mouse_event(&m, &ev));
    EXPECT_EQ(ev.mouse.kind, tui_mouse_moved);
    m = (struct lang_mouse){.button = lang_mouse_button_8};
    EXPECT(!(fzta_mouse_event(&m, &ev)));
}

// ---- frames as cells

TEST(a_frame_is_drawn_as_runs_of_one_style) {
    struct allocator *a = alloc_heap();
    struct fzt_mem_screen m;
    fzt_mem_screen_init(&m, 6, 2);
    struct fzt_style bold = {.fg = FZT_RGB(1, 2, 3), .attrs = FZT_BOLD};
    fzt_mem_screen_set_content(&m, 0, 0, STR("a"), bold);
    fzt_mem_screen_set_content(&m, 1, 0, STR("b"), bold);
    fzt_mem_screen_set_content(&m, 2, 0, STR("\xE4\xB8\xAD"), (struct fzt_style){0}); // a wide character
    m.cursor_x = -1;
    struct lang_draw *d = lang_new(a, &lang_draw_desc);
    fzta_frame_draw(&m, nullptr, d);
    // A clear, row 0 in two runs, row 1 in one, and the cursor hidden.
    EXPECT_EQ(d->ops.len, 5U);
    EXPECT(lang_draw_op_get_clear(&d->ops.items[0]) != nullptr);
    const struct lang_run *r0 = lang_draw_op_get_run(&d->ops.items[1]);
    const struct lang_run *r1 = lang_draw_op_get_run(&d->ops.items[2]);
    EXPECT(r0 != nullptr && r1 != nullptr);
    if (r0 != nullptr && r1 != nullptr) {
        EXPECT_EQ(r0->cells.len, 2U);
        EXPECT(r0->style->bright);
        EXPECT(r0->style->fg != nullptr && r0->style->fg->kind == lang_colour_rgb &&
                    r0->style->fg->value == 0x010203U);
        EXPECT_EQ(r1->col, 2U);
        EXPECT_STR_EQ(r1->cells.items[0].text, STR("\xE4\xB8\xAD"));
        EXPECT_EQ(r1->cells.items[0].width, 2U);
        EXPECT_EQ(r1->cells.len, 3U); // the wide one, then two spaces
    }
    const struct lang_cursor *c = lang_draw_op_get_cursor(&d->ops.items[4]);
    EXPECT(c != nullptr && !c->visible);
    lang_free(a, &lang_draw_desc, d);

    // Against what is shown, only the changed row goes out.
    struct fzt_mem_screen next;
    fzt_mem_screen_init(&next, 6, 2);
    for (int64_t y = 0; y < 2; y++) {
        for (int64_t x = 0; x < 6; x++) {
            str t;
            struct fzt_style s;
            if (fzt_mem_screen_cell(&m, x, y, &t, &s) > 0) fzt_mem_screen_set_content(&next, x, y, t, s);
        }
    }
    next.cursor_x = -1;
    fzt_mem_screen_set_content(&next, 0, 1, STR("z"), (struct fzt_style){.bg = FZT_PALETTE(4)});
    d = lang_new(a, &lang_draw_desc);
    fzta_frame_draw(&next, &m, d);
    EXPECT_EQ(d->ops.len, 2U);
    const struct lang_run *r = lang_draw_op_get_run(&d->ops.items[0]);
    EXPECT(r != nullptr && r->row == 1 && r->style->bg != nullptr && r->style->bg->kind == lang_colour_indexed &&
                r->style->bg->value == 4);
    lang_free(a, &lang_draw_desc, d);
    fzt_mem_screen_drop(&next);
    fzt_mem_screen_drop(&m);
}
