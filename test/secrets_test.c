// fzt-automate's secrets as declared (src/fzta_secrets.h) hold to ix/secrets' list: hubitat-device's config,
// home/hubitat/creator-config, on it and fzt-automate one of the apps that may read it. No value is read.
#include "../src/fzta.h"
#include "../src/fzta_secrets.h"
#include "check.h"

static void the_declared_secrets_are_on_the_list(void) {
    struct error err = {0};
    CHECK(secrets_check(fzta_secrets, &err) == status_ok);
}

int main(void) {
    the_declared_secrets_are_on_the_list();
    return check_end("secrets_test");
}
