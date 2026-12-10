// The resident's tests (the Rust's tests/serve.rs, now over resident.proto): a menu is started,
// drawn, given keys and ended over an in-memory connection, with the units under it: rows as the
// picker's lines, the pick read back, keys and clicks typed, and frames as cells.
#include "../src/fzta.h"

#include <ammon_test.h>
#include <language.h>
#include <platform.h>
#include <tui_event.h>

// ---- an in-memory connection

struct pipe {
    struct platform_mutex m;
    struct platform_cond c;
    struct buf data;
    size_t at;
    bool closed;
};

static void pipe_init(struct pipe *p) {
    platform_mutex_init(&p->m);
    platform_cond_init(&p->c);
    p->data = FZTA_BUF;
    p->at = 0;
    p->closed = false;
}

static void pipe_finish(struct pipe *p) {
    buf_drop(&p->data);
    platform_cond_finish(&p->c);
    platform_mutex_finish(&p->m);
}

static void pipe_put(struct pipe *p, str bytes) {
    platform_mutex_lock(&p->m);
    buf_put(&p->data, bytes);
    platform_cond_broadcast(&p->c);
    platform_mutex_unlock(&p->m);
}

static void pipe_close(struct pipe *p) {
    platform_mutex_lock(&p->m);
    p->closed = true;
    platform_cond_broadcast(&p->c);
    platform_mutex_unlock(&p->m);
}

struct test_conn {
    struct lang_conn conn;
    struct pipe *in;  // what the server reads
    struct pipe *out; // what it writes
};

STATUS static enum status tc_read(struct lang_conn *c, void *buffer, size_t cap, size_t *got, struct error *err) {
    (void)err;
    struct test_conn *t = (struct test_conn *)c;
    struct pipe *p = t->in;
    platform_mutex_lock(&p->m);
    while (p->at == p->data.len && !p->closed) platform_cond_wait(&p->c, &p->m);
    size_t n = p->data.len - p->at < cap ? p->data.len - p->at : cap;
    if (n > 0) memcpy(buffer, &p->data.ptr[p->at], n);
    p->at += n;
    platform_mutex_unlock(&p->m);
    *got = n;
    return status_ok;
}

STATUS static enum status tc_write(struct lang_conn *c, str bytes, struct error *err) {
    (void)err;
    pipe_put(((struct test_conn *)c)->out, bytes);
    return status_ok;
}

static void tc_shutdown(struct lang_conn *c) {
    pipe_close(((struct test_conn *)c)->in);
}

static void tc_free(struct lang_conn *c) {
    ALLOC_DROP(alloc_heap(), (struct test_conn *)c, 1);
}

struct world {
    struct pipe to_server;
    struct pipe from_server;
    struct platform_thread *thread;
    struct test_conn *conn;
    enum status served;
    size_t read_at; // how far the frames out have been read
    str token;      // the start token it was handed
};

static void serve_thread(void *arg) {
    struct world *w = arg;
    struct error err;
    w->served = fzta_serve(&w->conn->conn, w->token, fzta_serve_menu, &err);
}

// Starts the server as the sessions role starts it, handed token.
static void world_start_with(struct world *w, str token) {
    struct buf dir = FZTA_BUF;
    platform_temp_dir(&dir);
    struct buf leaf = FZTA_BUF;
    buf_format(&leaf, "fzta-serve-%u", platform_process_id());
    struct buf cfg = FZTA_BUF;
    platform_path_join(&cfg, buf_str(&dir), buf_str(&leaf));
    struct error why;
    (void)platform_dir_create_all(buf_str(&cfg), &why);
    platform_env_set(platform_env_fzt_config_dir, buf_str(&cfg));
    buf_drop(&cfg);
    buf_drop(&leaf);
    buf_drop(&dir);
    pipe_init(&w->to_server);
    pipe_init(&w->from_server);
    w->read_at = 0;
    w->token = token;
    w->conn = ALLOC(alloc_heap(), struct test_conn, 1);
    *w->conn = (struct test_conn){
        .conn = {.read = tc_read, .write = tc_write, .shutdown = tc_shutdown, .free = tc_free},
        .in = &w->to_server,
        .out = &w->from_server,
    };
    struct error err;
    EXPECT_EQ(platform_thread_start(serve_thread, w, 0, "serve", &w->thread, &err), status_ok);
}

static void world_start(struct world *w) { world_start_with(w, STR("5f0c2a9e")); }

static void world_end(struct world *w) {
    pipe_close(&w->to_server);
    platform_thread_join(w->thread);
    EXPECT_EQ(w->served, status_ok);
    pipe_finish(&w->to_server);
    pipe_finish(&w->from_server);
}

// Sends to (taken) to the server as the sessions role would.
static void tell(struct world *w, struct lang_to_resident *to) {
    struct allocator *a = alloc_heap();
    struct lang_from_sessions from = {0};
    lang_from_sessions_set_resident(&from, to);
    struct buf payload = FZTA_BUF;
    lang_encode(&lang_from_sessions_desc, &from, &payload);
    lang_clear(a, &lang_from_sessions_desc, &from);
    struct buf frame = FZTA_BUF;
    lang_append_frame(&frame, LANG_MSG_RESIDENT, 1, buf_str(&payload));
    pipe_put(&w->to_server, buf_str(&frame));
    buf_drop(&frame);
    buf_drop(&payload);
}

static void start(struct world *w, uint32_t id, uint32_t cols, uint32_t rows, const char *const *args, size_t argc,
                  const struct lang_row *items, size_t count) {
    struct allocator *a = alloc_heap();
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
    struct allocator *a = alloc_heap();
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
    struct allocator *a = alloc_heap();
    struct lang_menu_close *mc = lang_new(a, &lang_menu_close_desc);
    mc->menu = id;
    struct lang_to_resident *to = lang_new(a, &lang_to_resident_desc);
    lang_to_resident_set_close(to, mc);
    tell(w, to);
}

// What the server has said, frame by frame, into froms (each the caller's to free).
struct froms {
    struct lang_from_resident **items;
    size_t len;
    size_t cap;
    // The pid the first frame's caller names, 0 for none.
    uint32_t first_pid;
};

static void froms_drop(struct froms *f) {
    for (size_t i = 0; i < f->len; i++) lang_free(alloc_heap(), &lang_from_resident_desc, f->items[i]);
    FZT_LIST_DROP(f);
}

// Reads the frames the server has written so far; with the pipe's lock held.
static void read_frames(struct world *w, struct froms *out) {
    struct buf *d = &w->from_server.data;
    while (w->read_at + LANG_FRAME_HEADER <= d->len) {
        const uint8_t *h = (const uint8_t *)&d->ptr[w->read_at];
        uint32_t type = (uint32_t)h[0] | (uint32_t)h[1] << 8U | (uint32_t)h[2] << 16U | (uint32_t)h[3] << 24U;
        uint32_t n = (uint32_t)h[4] | (uint32_t)h[5] << 8U | (uint32_t)h[6] << 16U | (uint32_t)h[7] << 24U;
        if (w->read_at + n > d->len) break;
        EXPECT_EQ(type, LANG_MSG_RESIDENT);
        struct lang_to_sessions ts = {0};
        struct error err;
        str payload = str_slice(buf_str(d), w->read_at + LANG_FRAME_HEADER, n - LANG_FRAME_HEADER);
        EXPECT_EQ(lang_decode(alloc_heap(), &lang_to_sessions_desc, payload, &ts, &err), status_ok);
        struct lang_from_resident *fr = lang_take(&lang_to_sessions_desc, &ts, lang_to_sessions_is_resident);
        EXPECT(fr != nullptr);
        if (out->len == 0 && ts.caller != nullptr) out->first_pid = ts.caller->pid;
        if (fr != nullptr) *FZT_PUSH(out) = fr;
        lang_clear(alloc_heap(), &lang_to_sessions_desc, &ts);
        w->read_at += n;
    }
}

// Waits up to ten seconds for menu id's exit, every frame read meanwhile in out; its exit or
// nullptr.
static const struct lang_menu_exit *wait_for_exit(struct world *w, uint32_t id, struct froms *out) {
    uint64_t deadline = platform_timer_ms() + 10000;
    platform_mutex_lock(&w->from_server.m);
    for (;;) {
        read_frames(w, out);
        for (size_t i = 0; i < out->len; i++) {
            const struct lang_menu_exit *e = lang_from_resident_get_exit(out->items[i]);
            if (e != nullptr && e->menu == id) {
                platform_mutex_unlock(&w->from_server.m);
                return e;
            }
        }
        uint64_t now = platform_timer_ms();
        if (now >= deadline) break;
        (void)platform_cond_wait_ms(&w->from_server.c, &w->from_server.m, deadline - now);
    }
    platform_mutex_unlock(&w->from_server.m);
    return nullptr;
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
    struct froms f = {0};
    const struct lang_menu_exit *e = wait_for_exit(&w, 7, &f);
    EXPECT(e != nullptr);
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
    // It says it is up before anything else, with the start token it was handed.
    const struct lang_resident_up *up = f.len > 0 ? lang_from_resident_get_up(f.items[0]) : nullptr;
    EXPECT(up != nullptr);
    if (up != nullptr) EXPECT_STR_EQ(up->token, STR("5f0c2a9e"));
    // That frame names this process, which roles' resident knows the connection by.
    EXPECT_EQ(f.first_pid, platform_process_id());
    bool drew = false;
    for (size_t i = 0; i < f.len; i++) {
        const struct lang_menu_draw *d = lang_from_resident_get_draw(f.items[i]);
        if (d != nullptr && d->menu == 7 && d->draw != nullptr && d->draw->ops.len > 0) drew = true;
    }
    EXPECT(drew);
    froms_drop(&f);
    world_end(&w);
}

// Started with no token, as a sessions role from before the token starts it, its first frame is
// an empty FromResident, still naming this process.
TEST(with_no_token_the_first_frame_is_empty) {
    struct world w;
    world_start_with(&w, STR(""));
    struct froms f = {0};
    uint64_t deadline = platform_timer_ms() + 10000;
    platform_mutex_lock(&w.from_server.m);
    for (;;) {
        read_frames(&w, &f);
        uint64_t now = platform_timer_ms();
        if (f.len > 0 || now >= deadline) break;
        (void)platform_cond_wait_ms(&w.from_server.c, &w.from_server.m, deadline - now);
    }
    platform_mutex_unlock(&w.from_server.m);
    EXPECT(f.len > 0 && f.items[0]->message_case == lang_from_resident_message_none);
    EXPECT_EQ(f.first_pid, platform_process_id());
    froms_drop(&f);
    world_end(&w);
}

TEST(a_closed_menu_ends_cancelled) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"pick"};
    start(&w, 3, 40, 10, args, 1, two_rows, 2);
    close_menu(&w, 3);
    struct froms f = {0};
    const struct lang_menu_exit *e = wait_for_exit(&w, 3, &f);
    EXPECT(e != nullptr);
    if (e != nullptr) {
        EXPECT_EQ(e->code, 130);
        EXPECT_STR_EQ(e->output, STR(""));
        EXPECT(e->pick != nullptr && lang_picker_answer_get_cancelled(e->pick) != nullptr);
    }
    froms_drop(&f);
    world_end(&w);
}

TEST(a_menu_it_does_not_draw_fails_with_2) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"--nope"};
    start(&w, 4, 40, 10, args, 1, nullptr, 0);
    struct froms f = {0};
    const struct lang_menu_exit *e = wait_for_exit(&w, 4, &f);
    EXPECT(e != nullptr);
    if (e != nullptr) {
        EXPECT_EQ(e->code, 2);
        EXPECT(e->pick == nullptr);
    }
    // Its error is drawn into its popup, as the Rust wrote its standard error there.
    bool said = false;
    for (size_t i = 0; i < f.len; i++) {
        const struct lang_menu_draw *d = lang_from_resident_get_draw(f.items[i]);
        if (d == nullptr || d->menu != 4) continue;
        for (size_t j = 0; j < d->draw->ops.len; j++) {
            const struct lang_run *r = lang_draw_op_get_run(&d->draw->ops.items[j]);
            if (r != nullptr && r->row == 0 && r->cells.len > 4 && str_eq(r->cells.items[0].text, STR("t"))) said = true;
        }
    }
    EXPECT(said);
    froms_drop(&f);
    world_end(&w);
}

TEST(the_connection_ending_ends_its_menus) {
    struct world w;
    world_start(&w);
    static const char *const args[] = {"pick"};
    start(&w, 9, 40, 10, args, 1, two_rows, 2);
    struct froms f = {0};
    // Its first draw shows the menu is running before the connection ends.
    uint64_t deadline = platform_timer_ms() + 10000;
    bool drawn = false;
    platform_mutex_lock(&w.from_server.m);
    while (!drawn && platform_timer_ms() < deadline) {
        read_frames(&w, &f);
        for (size_t i = 0; i < f.len; i++) {
            if (lang_from_resident_get_draw(f.items[i]) != nullptr) drawn = true;
        }
        if (!drawn) (void)platform_cond_wait_ms(&w.from_server.c, &w.from_server.m, 100);
    }
    platform_mutex_unlock(&w.from_server.m);
    EXPECT(drawn);
    world_end(&w);
    froms_drop(&f);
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
