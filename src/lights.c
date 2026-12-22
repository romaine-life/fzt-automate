// `lights`: the living room's mode, asked of ix/automations (automations_living_set, a call home), and the PC that runs
// the house's automations carries it out: the hub's commands, night mode's looks, a hold-off's and night mode's end, night
// mode's bulbs following motion. `lights` itself reaches nothing.
//
//     lights on                      night mode and any hold-off end, and the living room's lights come on
//     lights off [30|60|120]         every living room light goes off, held off that long (30 unless given)
//     lights night [color] [minutes] night mode: the fan light off, the ten color bulbs dim in the color while there
//                                    is motion (warm and 120 unless given; red, amber, blue; 1 to 1440 minutes)
#include "fzta.h"

#include <automations.h>

#define LT_S(s) (int)(s).len, (s).ptr

static const char *const lights_modes[] = {
    [fzta_lights_on] = "on", [fzta_lights_off] = "off", [fzta_lights_night] = "night"};

STATUS enum status fzta_lights_ask(const struct fzt_strings *args, struct fzta_lights_asked *out,
                                   struct fzta_cause *err) {
    *out = (struct fzta_lights_asked){.color = STR("")};
    if (args->len == 0) return fzta_usage_error(err, "lights");
    str mode = buf_str(&args->items[0]);
    if (str_eq(mode, STR("on"))) {
        if (args->len != 1) return fzta_usage_error(err, "lights");
        out->mode = fzta_lights_on;
    } else if (str_eq(mode, STR("off"))) {
        int64_t minutes = 30;
        if (args->len == 2 && !fzta_atoi(buf_str(&args->items[1]), &minutes)) minutes = 0;
        if (args->len > 2) return fzta_usage_error(err, "lights");
        *out = (struct fzta_lights_asked){.mode = fzta_lights_off, .minutes = minutes, .color = STR("")};
    } else if (str_eq(mode, STR("night"))) {
        str color = STR("warm");
        int64_t minutes = 120;
        size_t at = 1;
        int64_t n = 0;
        if (at < args->len && !fzta_atoi(buf_str(&args->items[at]), &n)) color = buf_str(&args->items[at++]);
        if (at < args->len) {
            if (!fzta_atoi(buf_str(&args->items[at]), &minutes)) minutes = 0;
            at++;
        }
        if (at < args->len) return fzta_usage_error(err, "lights");
        *out = (struct fzta_lights_asked){.mode = fzta_lights_night, .minutes = minutes, .color = color};
    } else {
        return fzta_usage_error(err, "lights");
    }
    if (!automations_living_takes(str_from(lights_modes[out->mode]), out->color, out->minutes)) {
        return fzta_usage_error(err, "lights");
    }
    return status_ok;
}

STATUS enum status fzta_lights_over(const struct lang_line *line, const struct fzt_strings *args, struct buf *said,
                                    struct fzta_cause *err) {
    struct fzta_lights_asked ask;
    if (fzta_lights_ask(args, &ask, err) != status_ok) return status_failed;
    struct error why = {0};
    struct automations_living now = {0};
    bool sends = false;
    if (automations_sending(line, &sends, &why) != status_ok ||
        (sends && automations_living_set(line, str_from(lights_modes[ask.mode]), ask.color, ask.minutes,
                                         platform_unix_ms(), &now, &why) != status_ok)) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("ix's data can't be reached"));
        fzta_fail(err, STR("nothing was changed"));
        return status_failed;
    }
    if (!sends) {
        fzta_fail(err, STR("ix doesn't run the house's lights yet"));
        fzta_fail(err, STR("nothing was changed"));
        return status_failed;
    }
    struct buf at = FZTA_BUF;
    date_format(&at, fzta_local_moment(now.until / 1000), "3:04 PM");
    if (ask.mode == fzta_lights_night) {
        buf_format(said,
                   "Night mode: %.*s for %lld min (until %.*s). Motion turns the color bulbs on dim; everything "
                   "else stays off.",
                   LT_S(ask.color), (long long)ask.minutes, LT_S(at));
    } else if (ask.mode == fzta_lights_off) {
        buf_format(said, "Living room held off for %lld min (until %.*s)", (long long)ask.minutes, LT_S(at));
    } else {
        buf_put(said, STR("Living room lights ON (motion-controlled; timers reset)"));
    }
    buf_drop(&at);
    return status_ok;
}

STATUS enum status fzta_lights(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    return fzta_lights_over(nullptr, args, said, err);
}
