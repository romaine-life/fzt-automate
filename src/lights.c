// `lights`: the living room's mode, asked through ix's own automations (ix/automations), which wait for whoever has the
// lights, ix or home-hub, to say it has it in hand.
//
//     lights on                      night mode and any hold-off end, and the living room's lights come on
//     lights off [30|60|120]         every living room light goes off, held off that long (30 unless given)
//     lights night [color] [minutes] night mode: the fan light off, the color bulbs dim in the color while there is
//                                    motion (warm and 120 unless given; red, amber, blue; 1 to 1440 minutes)
#include <automations.h>

#include "fzta.h"
#include "platform/core.h"

// What args ask for, or the usage error.
STATUS static enum status lights_asked(const struct fzt_strings *args, str *mode, str *color, int64_t *minutes,
                                       struct fzta_cause *err) {
    *mode = args->len > 0 ? buf_str(&args->items[0]) : STR("");
    *color = STR("");
    *minutes = 0;
    size_t at = 1;
    if (str_eq(*mode, STR("night"))) {
        int64_t n = 0;
        bool named = at < args->len && !fzta_atoi(buf_str(&args->items[at]), &n);
        *color = named ? buf_str(&args->items[at++]) : STR("warm");
        *minutes = 120;
    } else if (str_eq(*mode, STR("off"))) {
        *minutes = 30;
    }
    if (*minutes != 0 && at < args->len && !fzta_atoi(buf_str(&args->items[at++]), minutes)) *minutes = 0;
    if (at < args->len || !automations_living_takes(*mode, *color, *minutes)) return fzta_usage_error(err, "lights");
    return status_ok;
}

STATUS enum status fzta_lights(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    str mode, color;
    int64_t minutes;
    if (lights_asked(args, &mode, &color, &minutes, err) != status_ok) return status_failed;
    struct automations_living is = {0};
    struct error why = {0};
    if (automations_living_set(nullptr, mode, color, minutes, platform_unix_ms(), &is, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        // With most of the PCs that keep ix's records away it goes unanswered, and is done once they are back, if not too late.
        fzta_fail(err, STR("no answer yet; it may still be done later"));
        return status_failed;
    }
    if (is.waiting) { // whoever has the lights does it once it is back, but an `on` that late lights nothing
        fzta_fail(err, str_eq(mode, STR("on")) ? STR("not done: the lights don't answer; ask again")
                                               : STR("not done yet: the lights don't answer; it is done once they do"));
        return status_failed;
    }
    const bool night = str_eq(mode, STR("night")), off = str_eq(mode, STR("off"));
    if (!str_eq(str_from(is.mode), night ? STR("night") : off ? STR("held-off") : STR("motion")) ||
        !str_eq(str_from(is.color), color)) {
        fzta_fail(err, STR("not done: something else was asked of the lights at the same time"));
        return status_failed;
    }
    struct buf at = FZTA_BUF;
    date_format(&at, fzta_local_moment(is.until / 1000), "3:04 PM");
    if (night) {
        buf_format(said,
                   "Night mode: %.*s for %lld min (until %.*s). Motion turns the color bulbs on dim; everything "
                   "else stays off.",
                   (int)color.len, color.ptr, (long long)minutes, (int)at.len, at.ptr);
    } else if (off) {
        buf_format(said, "Living room held off for %lld min (until %.*s)", (long long)minutes, (int)at.len, at.ptr);
    } else {
        buf_put(said, STR("Living room lights ON (motion-controlled; timers reset)"));
    }
    buf_drop(&at);
    return status_ok;
}
