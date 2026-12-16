// fzt-automate in the world's process, in a native pane (ORD-1050): the test plays the core on a
// door of its own, and the role runs on an app's thread whose World is the thread's, as ix.exe's
// entry starts it. resume-claude respawns its own native pane into claude-harness, natively, and a
// run started in no pane (from the shell's pane) opens a native tab after it instead.
#include "../src/fzta.h"

#include <test_harness.h>
#include <fzt_automate.h>
#include <language.h>
#include <platform.h>

// ---- the core, played on a door of its own

struct envelopes {
    struct lang_envelope **items;
    size_t len;
    size_t cap;
};

struct core {
    struct platform_mutex m;
    struct platform_cond c;
    struct envelopes posted; // under m
    struct lang_door *door;
    struct lang_world *w;
    struct lang_app_caller caller;
    struct fzta_start start;
    struct platform_thread *thread;
    int code; // the run's exit code, once it has returned
    bool ran;
    // What the run asked for, kept by the core.
    bool respawned;
    bool respawn_native;
    bool respawn_kill;
    uint32_t respawn_pane;
    struct buf respawn_argv; // each word ending in '|'
    bool tab_opened;
    bool tab_native;
    bool tab_after;
    struct buf tab_argv;
};

static void post(void *ctx, struct lang_envelope *e) {
    struct core *c = ctx;
    platform_mutex_lock(&c->m);
    *FZT_PUSH(&c->posted) = e;
    platform_cond_broadcast(&c->c);
    platform_mutex_unlock(&c->m);
}

static void words(const struct lang_program *p, struct buf *out) {
    for (size_t i = 0; i < p->argv.len; i++) {
        buf_put(out, p->argv.items[i]);
        buf_put_byte(out, '|');
    }
}

static struct lang_answer *answer_options(struct allocator *a) {
    struct lang_options *o = lang_new(a, &lang_options_desc);
    struct lang_option_value *v = lang_list_push(a, &lang_option_value_desc, &o->options);
    v->name = lang_str_copy(a, STR("@claude-app"));
    v->value = lang_new(a, &lang_value_desc);
    lang_value_set_text(v->value, lang_str_copy(a, STR(FZTA_APP_CLAUDE_HARNESS)));
    struct lang_answer *answer = lang_new(a, &lang_answer_desc);
    lang_answer_set_options(answer, o);
    return answer;
}

// The caller's record: its pane (%4, the World's caller), which has no pid, in tab @2, shown by
// client-1.
static struct lang_answer *answer_record(struct allocator *a, const struct lang_query *q, uint32_t pane) {
    struct lang_record *r = lang_new(a, &lang_record_desc);
    for (size_t i = 0; i < q->fields.len; i++) {
        const enum lang_field *known = lang_field_ref_get_known(&q->fields.items[i]);
        if (known == nullptr) continue;
        struct lang_value *v = lang_new(a, &lang_value_desc);
        if (*known == lang_field_pane_id) {
            struct lang_pane_id *p = lang_new(a, &lang_pane_id_desc);
            p->id = pane;
            lang_value_set_pane(v, p);
        } else if (*known == lang_field_pane_pid) {
            lang_value_set_number(v, -1);
        } else if (*known == lang_field_tab_id) {
            struct lang_tab_id *t = lang_new(a, &lang_tab_id_desc);
            t->id = 2;
            lang_value_set_tab(v, t);
        } else if (*known == lang_field_client_name) {
            lang_value_set_text(v, lang_str_copy(a, STR("client-1")));
        } else {
            lang_free(a, &lang_value_desc, v);
            continue;
        }
        struct lang_field_value *fv = lang_list_push(a, &lang_field_value_desc, &r->values);
        fv->field = lang_new(a, &lang_field_ref_desc);
        lang_field_ref_set_known(fv->field, *known);
        fv->value = v;
    }
    struct lang_answer *answer = lang_new(a, &lang_answer_desc);
    lang_answer_set_record(answer, r);
    return answer;
}

static struct lang_answer *answer_tab(struct allocator *a) {
    struct lang_tab_new_answer *made = lang_new(a, &lang_tab_new_answer_desc);
    made->tab = lang_new(a, &lang_tab_id_desc);
    made->tab->id = 3;
    made->pane = lang_new(a, &lang_pane_id_desc);
    made->pane->id = 5;
    struct lang_answer *answer = lang_new(a, &lang_answer_desc);
    lang_answer_set_tab_new(answer, made);
    return answer;
}

// Answers one request as the sessions role would. A respawn of the run's own pane ends the run:
// its World is closed as the request is taken, as entry's run_stop does, and it gets no answer.
static void serve(struct core *c, struct lang_envelope *e) {
    const struct lang_request *r = lang_envelope_request(e);
    if (r == nullptr || !lang_envelope_wanted(e)) return;
    struct allocator *a = lang_envelope_allocator(e);
    const struct lang_batch *batch = lang_request_get_batch(r);
    const struct lang_query *q = lang_request_get_query(r);
    const struct lang_tab_new *tab = lang_request_get_tab_new(r);
    if (lang_request_get_option_show(r) != nullptr) {
        lang_envelope_answer(e, answer_options(a));
    } else if (q != nullptr) {
        lang_envelope_answer(e, answer_record(a, q, c->caller.pane));
    } else if (batch != nullptr && batch->requests.len == 1 &&
               lang_request_get_pane_respawn(&batch->requests.items[0]) != nullptr) {
        const struct lang_pane_respawn *p = lang_request_get_pane_respawn(&batch->requests.items[0]);
        c->respawned = true;
        c->respawn_native = p->native;
        c->respawn_kill = p->kill;
        c->respawn_pane = lang_target_get_pane(p->target)->id;
        words(p->program, &c->respawn_argv);
        lang_world_close(c->w);
    } else if (tab != nullptr) {
        c->tab_opened = true;
        c->tab_native = tab->native;
        c->tab_after = tab->after;
        words(tab->program, &c->tab_argv);
        lang_envelope_answer(e, answer_tab(a));
    } else {
        fault("the run asked for something the test's core doesn't answer");
    }
}

static void app_thread(void *arg) {
    struct core *c = arg;
    lang_world_set_current(c->w);
    const str args[] = {STR("resume-claude"), STR("abc")};
    int code = fzta_run_in(&c->start, args, 2);
    lang_world_set_current(nullptr);
    platform_mutex_lock(&c->m);
    c->code = code;
    c->ran = true;
    platform_cond_broadcast(&c->c);
    platform_mutex_unlock(&c->m);
}

// Runs `fzt-automate resume-claude abc` in the World whose caller is pane %4, started as start says,
// playing the core until it returns (ten seconds at most).
static void run(struct core *c, struct fzta_start start) {
    *c = (struct core){.start = start, .respawn_argv = FZTA_BUF, .tab_argv = FZTA_BUF};
    platform_mutex_init(&c->m);
    platform_cond_init(&c->c);
    c->door = lang_door_new(alloc_heap(), post, c);
    c->caller = (struct lang_app_caller){.has_pane = true, .pane = 4, .instance = 1};
    struct lang_world_error werr;
    CHECK_EQ(lang_world_in_process(alloc_heap(), c->door, &c->caller, &c->w, &werr), status_ok);
    struct error err;
    CHECK_EQ(platform_thread_start(app_thread, c, 0, "fzt-automate", &c->thread, &err), status_ok);
    uint64_t deadline = platform_timer_ms() + 10000;
    platform_mutex_lock(&c->m);
    for (;;) {
        // Served with the lock let go: closing the World posts to the door, which takes it.
        struct envelopes taken = c->posted;
        c->posted = (struct envelopes){0};
        platform_mutex_unlock(&c->m);
        for (size_t i = 0; i < taken.len; i++) {
            serve(c, taken.items[i]);
            lang_envelope_free(taken.items[i]);
        }
        FZT_LIST_DROP(&taken);
        platform_mutex_lock(&c->m);
        if (c->posted.len > 0) continue;
        uint64_t now = platform_timer_ms();
        if (c->ran || now >= deadline) break;
        (void)platform_cond_wait_ms(&c->c, &c->m, deadline - now);
    }
    platform_mutex_unlock(&c->m);
    CHECK(c->ran);
    platform_thread_join(c->thread);
    lang_world_free(c->w);
    // Freeing the World tells the door it's gone.
    for (size_t i = 0; i < c->posted.len; i++) lang_envelope_free(c->posted.items[i]);
    c->posted.len = 0;
    lang_door_free(c->door);
    FZT_LIST_DROP(&c->posted);
    platform_cond_finish(&c->c);
    platform_mutex_finish(&c->m);
}

static void core_drop(struct core *c) {
    buf_drop(&c->respawn_argv);
    buf_drop(&c->tab_argv);
}

static bool ends_with_words(str argv, str tail) {
    return str_ends_with(argv, tail);
}

// ---- the runs

// entry's Claude relaunch: resume-claude in its own native pane becomes claude-harness there, by a
// native respawn of that pane, as the shell's exec does; the World closing under it is the respawn
// done, not a failure.
TEST(resume_claude_respawns_its_own_native_pane_into_claude_harness) {
    platform_saves_dir_for_test();
    struct core c;
    run(&c, (struct fzta_start){.has_pane = true, .pane = 4});
    EXPECT_EQ(c.code, 0);
    CHECK(c.respawned);
    EXPECT(c.respawn_native);
    EXPECT(c.respawn_kill);
    EXPECT_EQ(c.respawn_pane, 4U);
    EXPECT(ends_with_words(buf_str(&c.respawn_argv), STR("|claude-harness|-resume|abc|")));
    EXPECT(!c.tab_opened);
    core_drop(&c);
}

// Typed in the world's shell, resume-claude runs in no pane of its own, though the shell's pane is
// its World's caller: it leaves the shell alone and opens claude-harness in a native tab after it.
TEST(resume_claude_from_the_shells_pane_opens_a_native_tab_after_it) {
    struct core c;
    run(&c, (struct fzta_start){0});
    EXPECT_EQ(c.code, 0);
    EXPECT(!c.respawned);
    CHECK(c.tab_opened);
    EXPECT(c.tab_native);
    EXPECT(c.tab_after);
    EXPECT(ends_with_words(buf_str(&c.tab_argv), STR("|claude-harness|-resume|abc|")));
    core_drop(&c);
}

// The run's start is the thread's while it runs and gone after.
TEST(the_own_pane_is_the_runs_start) {
    fzta_start_set(&(struct fzta_start){.has_pane = true, .pane = 9});
    EXPECT(fzta_own_pane(9));
    EXPECT(!fzta_own_pane(4));
    fzta_start_set(&(struct fzta_start){0});
    EXPECT(!fzta_own_pane(9));
    EXPECT(!fzta_own_pane(0));
}
