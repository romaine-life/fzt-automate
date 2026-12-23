// What a command prints reaches this PC's own file alone (said.c): a command folder's program that prints a made-up
// secret and fails leaves its name, folder and exit in the kept log, and nothing of the secret or of the words after its
// name.
#include "../src/fzta.h"
#include "check.h"

#include <platform/file.h>
#include <platform/jobs.h>
#include <platform/process.h>
#include <platform/system.h>

#define SECRET "made-up-hunter2"
#ifdef _WIN32
#define COMMAND "cmd"
#define LINE "cmd /c \"echo " SECRET "& exit 3\""
#define ROWS "cmd /c \"echo " SECRET "\""
#else
#define ROWS "sh -c \"echo " SECRET "\""
#define COMMAND "sh"
#define LINE "sh -c \"echo " SECRET "; exit 3\""
#endif

static bool has(const struct buf *in, const char *text) {
    return str_find(buf_str(in), str_from(text)) < in->len;
}

static void read_log(const struct buf *path, struct buf *out) {
    struct error err;
    buf_clear(out);
    if (platform_file_read(buf_str(path), out, &err) != status_ok) buf_clear(out);
}

int main(void) {
    struct buf kept_path = FZTA_BUF, own_path = FZTA_BUF, folder = FZTA_BUF, text = FZTA_BUF;
    platform_app_log_path(STR("fzt-automate"), &kept_path);
    fzta_config_dir(&folder);
    platform_path_join(&own_path, buf_str(&folder), STR(FZTA_FAILURE_LOG_NAME));

    struct fzta_folders f;
    fzta_folders_init(&f);
    fzta_folders_add(&f, STR(""), STR(LINE));
    struct fzt_items items = {0};
    f.provider.load_children(f.provider.self, STR(""), &items);
    fzt_items_drop(&items);
    // A row of a folder is named by its command, an item of the menu's file by its name.
    fzta_folders_add(&f, STR(""), STR(ROWS));
    f.provider.load_children(f.provider.self, STR(""), &items);
    CHECK(items.len == 1);
    if (items.len == 1) {
        CHECK(str_eq(fzta_item_name(&items.items[0]), STR(SECRET)));
        CHECK(str_eq(fzta_kept_name(&items.items[0], STR("chat " SECRET)), STR("chat")));
    }
    fzt_items_drop(&items);
    struct error err;
    CHECK(fzt_load_yaml(STR("- name: restart\n  action: reboot now\n"), &items, &err) == status_ok);
    CHECK(items.len == 1 && str_eq(fzta_kept_name(&items.items[0], STR("reboot now")), STR("restart")));
    fzt_items_drop(&items);
    fzta_folders_drop(&f);
    fzta_log_warn(STR(""), STR("a warning"), STR("error"), STR(SECRET));

    read_log(&kept_path, &text);
    CHECK(has(&text, "command failed name=\"folder " COMMAND "\" directory="));
    CHECK(has(&text, " exit=3"));
    CHECK(has(&text, "a warning"));
    CHECK(!has(&text, SECRET));
    read_log(&own_path, &text);
    CHECK(has(&text, "exit status 3"));
    CHECK(has(&text, SECRET));

    platform_jobs_finish();
    platform_outsider_starts_finish();
    buf_drop(&text);
    buf_drop(&folder);
    buf_drop(&own_path);
    buf_drop(&kept_path);
    return check_end("failure_log_test");
}
