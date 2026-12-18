// Built-ins that ask a service (the Rust's builtin_net.rs, Go's builtin_lights.go and
// builtin_hubitat.go): the living room lights through home-hub, and Hubitat's virtual devices.
#include <yyjson.h>

#include "fzta.h"

#include "fzta_doors.h"

#define FZTA_HOME_HUB_BASE "https://home-hub.home.romaine.life"

// A JSON string, escaped as serde_json writes one.
static void json_text(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        switch (c) {
        case '"': buf_put(out, STR("\\\"")); break;
        case '\\': buf_put(out, STR("\\\\")); break;
        case '\n': buf_put(out, STR("\\n")); break;
        case '\r': buf_put(out, STR("\\r")); break;
        case '\t': buf_put(out, STR("\\t")); break;
        case '\b': buf_put(out, STR("\\b")); break;
        case '\f': buf_put(out, STR("\\f")); break;
        default:
            if (c < 0x20) {
                buf_format(out, "\\u%04x", c);
            } else {
                buf_put_byte(out, (char)c);
            }
        }
    }
    buf_put_byte(out, '"');
}

// One field of a JSON object being written, in the order given (serde_json's preserve_order).
static void json_field(struct buf *out, const char *key) {
    if (out->len > 0 && out->ptr[out->len - 1] != '{') buf_put_byte(out, ',');
    json_text(str_from(key), out);
    buf_put_byte(out, ':');
}

STATUS enum status fzta_lights_request(const struct fzt_strings *args, struct buf *body, int64_t *minutes_said,
                                       struct fzta_cause *err) {
    *minutes_said = 0;
    if (args->len == 0) return fzta_usage_error(err, "lights");
    str mode = buf_str(&args->items[0]);
    buf_put_byte(body, '{');
    json_field(body, "mode");
    json_text(mode, body);
    if (str_eq(mode, STR("on"))) {
        if (args->len != 1) return fzta_usage_error(err, "lights");
    } else if (str_eq(mode, STR("off"))) {
        int64_t minutes = 30;
        if (args->len == 2 && !fzta_atoi(buf_str(&args->items[1]), &minutes)) minutes = 0;
        if ((minutes != 30 && minutes != 60 && minutes != 120) || args->len > 2) return fzta_usage_error(err, "lights");
        json_field(body, "minutes");
        buf_format(body, "%lld", (long long)minutes);
        *minutes_said = minutes;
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
        bool known = str_eq(color, STR("warm")) || str_eq(color, STR("red")) || str_eq(color, STR("amber")) ||
                     str_eq(color, STR("blue"));
        if (!known || minutes < 1 || minutes > 1440 || at < args->len) return fzta_usage_error(err, "lights");
        json_field(body, "color");
        json_text(color, body);
        json_field(body, "minutes");
        buf_format(body, "%lld", (long long)minutes);
        *minutes_said = minutes;
    } else {
        return fzta_usage_error(err, "lights");
    }
    buf_put_byte(body, '}');
    return status_ok;
}

enum status fzta_doors_send(struct netclient_client *c, const struct netclient_request *req,
                            struct netclient_response **out, struct netclient_error *err) {
    struct decl_door_test test;
    if (decl_door_stand_in(req->url, &test)) {
        return fzta_door_homehub(&test, c, req, out, err);
    }
    static enum status (*const doors[])(const struct decl_door_test *, struct netclient_client *,
                                        const struct netclient_request *, struct netclient_response **,
                                        struct netclient_error *) = {fzta_door_homehub, fzta_door_hubitat,
                                                                     fzta_door_frontend, fzta_door_forgejo,
                                                                     fzta_door_sessionindex};
    const char *const fars[] = {fzta_door_homehub_far, fzta_door_hubitat_far, fzta_door_frontend_far,
                                fzta_door_forgejo_far, fzta_door_sessionindex_far};
    for (size_t i = 0; i < sizeof fars / sizeof fars[0]; i++) {
        str rest;
        if (decl_door_fits(str_from(fars[i]), req->url, &rest)) {
            return doors[i](nullptr, c, req, out, err);
        }
    }
    *err = (struct netclient_error){.fault = netclient_fault_other};
    error_set(&err->text, "%.*s: fzt-automate reaches only the far ends its doors.h names", (int)req->url.len,
              req->url.ptr);
    return status_failed;
}

// One try, bounded at secs, as Go's http.Client with a context deadline: the status and the body.
STATUS static enum status net_send(uint64_t secs, const struct netclient_request *req, uint16_t *status, struct buf *answer,
                               struct fzta_cause *err) {
    uint64_t ms = secs * 1000;
    struct netclient_options o = {.dial_ms = ms, .headers_ms = ms, .idle_ms = ms, .no_retry = true};
    struct netclient_client *c = netclient_client_new(&o);
    struct netclient_response *resp = nullptr;
    struct netclient_error nerr;
    enum status st = fzta_doors_send(c, req, &resp, &nerr);
    if (st != status_ok) {
        fzta_detail(err, netclient_error_text(&nerr));
    } else {
        *status = netclient_response_status(resp);
        // A body cut short is read as far as it came, as the Rust's text().unwrap_or_default().
        if (netclient_response_read_all(resp, answer, &nerr) != status_ok) buf_clear(answer);
        netclient_response_free(resp);
    }
    netclient_client_free(c);
    return st;
}

static str field_text(yyjson_val *obj, const char *key) {
    yyjson_val *v = yyjson_obj_get(obj, key);
    return yyjson_is_str(v) ? (str){yyjson_get_str(v), yyjson_get_len(v)} : STR("");
}

void fzta_clock_text(int64_t unix_secs, int32_t offset, struct buf *out) {
    int64_t t = unix_secs + offset;
    int64_t day = t % 86400;
    if (day < 0) day += 86400;
    int hour = (int)(day / 3600);
    int minute = (int)(day % 3600 / 60);
    int h12 = hour % 12 == 0 ? 12 : hour % 12;
    buf_format(out, "%d:%02d %s", h12, minute, hour < 12 ? "AM" : "PM");
}

STATUS enum status fzta_lights(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                               const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    struct buf body = FZTA_BUF;
    int64_t minutes = 0;
    enum status st = fzta_lights_request(args, &body, &minutes, err);
    if (st != status_ok) {
        buf_drop(&body);
        return st;
    }
    struct buf answer = FZTA_BUF;
    struct buf bearer = FZTA_BUF;
    uint16_t status = 0;
    struct authclient_credentials creds;
    struct authclient_error ae;
    st = authclient_home_token(nullptr, STR("home-hub"), &creds, &ae);
    if (st != status_ok) {
        fzta_sign_in_failed(err, STR("home-hub"), &ae);
    } else {
        buf_format(&bearer, "Bearer %.*s", (int)creds.token.len, creds.token.ptr);
        const struct netclient_header headers[] = {
            {STR("Authorization"), buf_str(&bearer)},
            {STR("Content-Type"), STR("application/json")},
        };
        struct netclient_request req = {
            .method = STR("PUT"),
            .url = STR(FZTA_HOME_HUB_BASE "/living-room"),
            .headers = headers,
            .header_count = 2,
            .has_body = true,
            .body = buf_str(&body),
        };
        st = net_send(20, &req, &status, &answer, err);
        if (st != status_ok) fzta_fail(err, STR("can't reach home-hub"));
    }
    authclient_credentials_drop(&creds);
    if (answer.len > (size_t)1 << 16) answer.len = (size_t)1 << 16;
    if (st == status_ok && status != 200) {
        fzta_answered(err, STR("home-hub"), status, buf_str(&answer));
        st = status_failed;
    }
    yyjson_doc *doc = nullptr;
    if (st == status_ok) {
        yyjson_read_err why;
        doc = fzta_json_read(buf_str(&answer), &why);
        if (doc == nullptr) {
            fzta_detail(err, str_from(why.msg));
            st = status_failed;
        }
    }
    int64_t until = -62135596800; // Go's zero time, when home-hub names none
    str mode = STR("");
    str color = STR("");
    if (st == status_ok) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        mode = field_text(root, "mode");
        color = field_text(root, "color");
        str until_text = field_text(root, "until");
        int32_t nanos = 0;
        if (until_text.len > 0 && !fzta_parse_rfc3339(until_text, &until, &nanos)) {
            fzta_detailf(err, "parsing time \"%.*s\" as \"2006-01-02T15:04:05Z07:00\": cannot parse",
                         (int)until_text.len, until_text.ptr);
            st = status_failed;
        }
    }
    if (st == status_ok) {
        struct buf at = FZTA_BUF;
        fzta_clock_text(until, platform_utc_offset(until), &at);
        if (str_eq(mode, STR("night"))) {
            buf_format(said,
                       "Night mode: %.*s for %lld min (until %.*s). Motion turns the color bulbs on dim; everything "
                       "else stays off.",
                       (int)color.len, color.ptr, (long long)minutes, (int)at.len, at.ptr);
        } else if (str_eq(mode, STR("held-off"))) {
            buf_format(said, "Living room held off for %lld min (until %.*s)", (long long)minutes, (int)at.len, at.ptr);
        } else {
            buf_put(said, STR("Living room lights ON (motion-controlled; timers reset)"));
        }
        buf_drop(&at);
    } else if (doc == nullptr && status == 200) {
        fzta_fail(err, STR("home-hub's answer was unreadable"));
    }
    if (doc != nullptr) {
        if (st != status_ok) fzta_fail(err, STR("home-hub's answer was unreadable"));
        yyjson_doc_free(doc);
    }
    if (st != status_ok) fzta_fail(err, STR("nothing was changed"));
    buf_drop(&bearer);
    buf_drop(&answer);
    buf_drop(&body);
    return st;
}

void fzta_go_v(yyjson_val *v, struct buf *out) {
    if (v == nullptr || yyjson_is_null(v)) {
        buf_put(out, STR("<nil>"));
    } else if (yyjson_is_str(v)) {
        buf_put(out, (str){yyjson_get_str(v), yyjson_get_len(v)});
    } else if (yyjson_is_bool(v)) {
        buf_put(out, yyjson_get_bool(v) ? STR("true") : STR("false"));
    } else if (yyjson_is_num(v)) {
        double f = yyjson_get_num(v);
        if (f == (double)(int64_t)f && f < 1e21 && f > -1e21) {
            buf_format(out, "%lld", (long long)f);
        } else {
            buf_format(out, "%.17g", f);
        }
    } else {
        fzta_json_write(v, out);
    }
}

// Go's strconv.Quote for text a person typed: printable text as it is, quotes and backslashes and
// control characters escaped.
void fzta_go_quote(str s, struct buf *out) {
    buf_put_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        switch (c) {
        case '"': buf_put(out, STR("\\\"")); break;
        case '\\': buf_put(out, STR("\\\\")); break;
        case '\a': buf_put(out, STR("\\a")); break;
        case '\b': buf_put(out, STR("\\b")); break;
        case '\f': buf_put(out, STR("\\f")); break;
        case '\n': buf_put(out, STR("\\n")); break;
        case '\r': buf_put(out, STR("\\r")); break;
        case '\t': buf_put(out, STR("\\t")); break;
        case '\v': buf_put(out, STR("\\v")); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                buf_format(out, "\\x%02x", c);
            } else {
                buf_put_byte(out, (char)c);
            }
        }
    }
    buf_put_byte(out, '"');
}

STATUS enum status fzta_hubitat_payload(const struct fzt_strings *args, struct buf *body, const char **op,
                                        struct fzta_cause *err) {
    if (args->len < 2) return fzta_usage_error(err, "hubitat-device");
    str verb = buf_str(&args->items[0]);
    buf_put_byte(body, '{');
    if (str_eq(verb, STR("create"))) {
        if (args->len > 4) return fzta_usage_error(err, "hubitat-device");
        json_field(body, "deviceName");
        json_text(buf_str(&args->items[1]), body);
        json_field(body, "deviceType");
        json_text(args->len > 2 ? buf_str(&args->items[2]) : STR("Virtual Switch"), body);
        if (args->len > 3) {
            int64_t n = 0;
            if (!fzta_atoi(buf_str(&args->items[3]), &n) || n <= 0) return fzta_usage_error(err, "hubitat-device");
            json_field(body, "autoOffSeconds");
            buf_format(body, "%lld", (long long)n);
        }
        *op = "createDevice";
    } else if (str_eq(verb, STR("update"))) {
        // From the menu, the id and seconds arrive as one typed argument.
        struct buf joined = FZTA_BUF;
        for (size_t i = 1; i < args->len; i++) {
            if (i > 1) buf_put_byte(&joined, ' ');
            buf_put(&joined, buf_str(&args->items[i]));
        }
        struct fzt_strings f = {0};
        fzt_fields(buf_str(&joined), &f);
        int64_t id = 0;
        int64_t n = 0;
        bool ok = f.len == 2 && fzta_atoi(buf_str(&f.items[0]), &id) && fzta_atoi(buf_str(&f.items[1]), &n) && n > 0;
        fzt_strings_drop(&f);
        buf_drop(&joined);
        if (!ok) return fzta_usage_error(err, "hubitat-device");
        json_field(body, "deviceId");
        buf_format(body, "%lld", (long long)id);
        json_field(body, "autoOffSeconds");
        buf_format(body, "%lld", (long long)n);
        *op = "updateDevice";
    } else {
        return fzta_usage_error(err, "hubitat-device");
    }
    buf_put_byte(body, '}');
    return status_ok;
}

STATUS enum status fzta_hubitat_device(const struct fzta_ctx *ctx, const struct fzta_writer *out,
                                       const struct fzt_strings *args, struct buf *said, struct fzta_cause *err) {
    (void)ctx;
    (void)out;
    struct buf payload = FZTA_BUF;
    const char *op = "";
    if (fzta_hubitat_payload(args, &payload, &op, err) != status_ok) {
        buf_drop(&payload);
        return status_failed;
    }
    struct buf home = FZTA_BUF;
    (void)platform_home(&home);
    struct buf dot = FZTA_BUF;
    struct buf path = FZTA_BUF;
    platform_path_join(&dot, buf_str(&home), STR(".hubitat"));
    platform_path_join(&path, buf_str(&dot), STR("config.json"));
    struct buf data = FZTA_BUF;
    struct buf url = FZTA_BUF;
    struct buf answer = FZTA_BUF;
    struct error why;
    yyjson_doc *cfg = nullptr;
    yyjson_doc *result = nullptr;
    enum status st = platform_file_read(buf_str(&path), &data, &why);
    if (st != status_ok) {
        fzta_detail(err, error_text(&why));
        fzta_failf(err, "no Hubitat config at %.*s", (int)path.len, path.ptr);
    } else {
        yyjson_read_err rerr;
        cfg = fzta_json_read(buf_str(&data), &rerr);
        if (cfg == nullptr) {
            fzta_detail(err, str_from(rerr.msg));
            fzta_failf(err, "%.*s isn't a readable Hubitat config", (int)path.len, path.ptr);
            st = status_failed;
        }
    }
    uint16_t status = 0;
    if (st == status_ok) {
        yyjson_val *root = yyjson_doc_get_root(cfg);
        str ip = field_text(root, "hubIp");
        str token = field_text(root, "creatorAccessToken");
        struct buf app = FZTA_BUF;
        fzta_go_v(yyjson_obj_get(root, "creatorAppId"), &app);
        buf_format(&url, "http://%.*s/apps/api/%.*s/%s?access_token=%.*s", (int)ip.len, ip.ptr, (int)app.len, app.ptr,
                   op, (int)token.len, token.ptr);
        buf_drop(&app);
        const struct netclient_header headers[] = {{STR("Content-Type"), STR("application/json")}};
        struct netclient_request req = {
            .method = STR("POST"),
            .url = buf_str(&url),
            .headers = headers,
            .header_count = 1,
            .has_body = true,
            .body = buf_str(&payload),
        };
        st = net_send(15, &req, &status, &answer, err);
        if (st != status_ok) fzta_fail(err, STR("the hub didn't answer"));
    }
    if (st == status_ok) {
        yyjson_read_err rerr;
        result = fzta_json_read(buf_str(&answer), &rerr);
        if (result == nullptr) {
            fzta_detailf(err, "HTTP %u with no result: %s", (unsigned)status, rerr.msg);
            fzta_fail(err, STR("the hub didn't say whether it worked"));
            st = status_failed;
        }
    }
    if (st == status_ok) {
        yyjson_val *root = yyjson_doc_get_root(result);
        yyjson_val *ok = yyjson_obj_get(root, "success");
        if (!yyjson_is_true(ok)) {
            fzta_detail(err, field_text(root, "error"));
            fzta_fail(err, STR("the hub turned it down"));
            st = status_failed;
        } else {
            struct buf device = FZTA_BUF;
            fzta_go_v(yyjson_obj_get(root, "deviceId"), &device);
            if (strcmp(op, "createDevice") == 0) {
                buf_put(said, STR("created "));
                fzta_go_quote(buf_str(&args->items[1]), said);
                buf_format(said, " as device %.*s", (int)device.len, device.ptr);
            } else {
                buf_format(said, "updated device %.*s", (int)device.len, device.ptr);
            }
            buf_drop(&device);
        }
    }
    if (result != nullptr) yyjson_doc_free(result);
    if (cfg != nullptr) yyjson_doc_free(cfg);
    buf_drop(&answer);
    buf_drop(&url);
    buf_drop(&data);
    buf_drop(&path);
    buf_drop(&dot);
    buf_drop(&home);
    buf_drop(&payload);
    return st;
}
