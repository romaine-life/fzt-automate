// `music`: the music that plays, from the menu, with no window of it on screen: the house's own session (ix/spotify-player)
// or the Spotify app on this PC, whichever plays.
//
//     music toggle            what plays pauses, and the next toggle lets it go on. With nothing playing: the house's own
//     music next | previous   the song after or before
#include <spotify_player.h>

#include <stdatomic.h>

#include "fzta.h"
#include "platform/dbus.h"

// How long the Spotify app has to answer.
enum : uint64_t { MUSIC_APP_MS = 1000 };

// The app's own controls, on the session's bus (MPRIS).
STATUS static enum status music_app_ask(str iface, str member, str name, struct platform_dbus_message *answer,
                                        struct error *err) {
    struct platform_dbus_message call;
    platform_dbus_message_init(&call, platform_dbus_method_call, alloc_heap());
    buf_put(&call.destination, STR("org.mpris.MediaPlayer2.spotify"));
    buf_put(&call.path, STR("/org/mpris/MediaPlayer2"));
    buf_put(&call.iface, iface);
    buf_put(&call.member, member);
    if (name.len > 0) { // a property of the player's
        struct platform_dbus_writer w;
        platform_dbus_writer_init(&w, &call.body);
        platform_dbus_put_string(&w, STR("org.mpris.MediaPlayer2.Player"));
        platform_dbus_put_string(&w, name);
        buf_put(&call.signature, STR("ss"));
    }
    const enum status st = platform_dbus_ask(STR(""), &call, MUSIC_APP_MS, answer, nullptr, err);
    platform_dbus_message_drop(&call);
    return st;
}

STATUS static enum status music_app_tell(const char *member, struct fzta_cause *err) {
    struct platform_dbus_message answer;
    struct error why;
    if (music_app_ask(STR("org.mpris.MediaPlayer2.Player"), str_from(member), STR(""), &answer, &why) != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_fail(err, STR("Spotify doesn't answer"));
        return status_failed;
    }
    platform_dbus_message_drop(&answer);
    return status_ok;
}

// Whether the Spotify app is open here, and whether it plays. One that doesn't answer in time counts as not open, as on a
// PC without a desktop.
static void music_app_is(bool *open, bool *plays) {
    struct platform_dbus_message answer;
    struct error none;
    *open = music_app_ask(STR("org.freedesktop.DBus.Properties"), STR("Get"), STR("PlaybackStatus"), &answer, &none) ==
            status_ok;
    *plays = false;
    if (!*open) return;
    struct platform_dbus_reader r;
    platform_dbus_reader_init(&r, &answer);
    *plays = str_eq(platform_dbus_get_variant(&r), STR("s")) &&
             str_eq(platform_dbus_get_string(&r), STR("Playing"));
    platform_dbus_message_drop(&answer);
}

// The house's own session can't be told: why is for the log.
STATUS static enum status music_unreached(const struct error *why, struct fzta_cause *err) {
    fzta_detail(err, error_text(why));
    fzta_fail(err, STR("the house's music doesn't answer"));
    return status_failed;
}

// What plays pauses: the house's own session is told first, then the app, while it plays. The own is told whatever the app
// shows: one Spotify account plays one thing at a time, and the app shows what plays elsewhere on it as its own.
STATUS static enum status music_toggle(struct buf *said, struct fzta_cause *err) {
    static atomic_bool app_paused; // by the toggle before this one, which this one takes back
    enum spt_steered how;
    struct error why;
    const bool reached = spt_steer(STR("pause"), &how, &why) == status_ok;
    if (reached && how == spt_steered_done) {
        atomic_store(&app_paused, false);
        buf_put(said, STR("the music is paused"));
        return status_ok;
    }
    bool open, plays;
    music_app_is(&open, &plays);
    const bool take_back = atomic_exchange(&app_paused, plays) && open;
    if (plays || take_back) {
        if (music_app_tell(plays ? "Pause" : "Play", err) != status_ok) return status_failed;
        buf_put(said, plays ? STR("Spotify is paused") : STR("Spotify plays on"));
        return status_ok;
    }
    if (!reached || spt_steer(STR("play"), &how, &why) != status_ok) return music_unreached(&why, err);
    if (how == spt_steered_unheard) {
        fzta_fail(err, STR("nobody would hear it: the music's window is closed or muted on every PC"));
        return status_failed;
    }
    buf_put(said, STR("the music plays on"));
    return status_ok;
}

// The song after or before: the app's while it plays, else the house's own, also while that is paused. An app that shows the
// house's own as playing hands it on to that.
STATUS static enum status music_skip(bool next, struct buf *said, struct fzta_cause *err) {
    bool open, plays;
    music_app_is(&open, &plays);
    if (plays) {
        if (music_app_tell(next ? "Next" : "Previous", err) != status_ok) return status_failed;
    } else {
        enum spt_steered how;
        struct error why;
        if (spt_steer(next ? STR("next") : STR("previous"), &how, &why) != status_ok) return music_unreached(&why, err);
        if (how != spt_steered_done) {
            fzta_fail(err, STR("no music is on"));
            return status_failed;
        }
    }
    buf_format(said, "%sthe %s song", plays ? "Spotify: " : "", next ? "next" : "previous");
    return status_ok;
}

STATUS enum status fzta_music(const struct fzta_ctx *ctx, const struct fzta_writer *out, const struct fzt_strings *args,
                              struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    const str what = args->len == 1 ? buf_str(&args->items[0]) : STR("");
    if (str_eq(what, STR("toggle"))) return music_toggle(said, err);
    const bool next = str_eq(what, STR("next"));
    if (!next && !str_eq(what, STR("previous"))) return fzta_usage_error(err, "music");
    return music_skip(next, said, err);
}
