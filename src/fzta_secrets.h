// What fzt-automate declares of ix's secrets (ix/secrets' secrets/declare.h; its name on ix/secrets' src/list.c):
// hubitat-device's config, home/hubitat/creator-config: the text of ~\.hubitat\config.json (the hub's address, and its
// LocalDeviceCreatorAPI app's id and token), which a birth brings from the wad (genesis reads that file on the PC making
// the wad). Nothing reads the file in ix.
#ifndef FZTA_SECRETS_H
#define FZTA_SECRETS_H

#include <secrets/declare.h>

#define FZTA_SECRETS(ONE, EACH) ONE(hubitat_config, "home/hubitat/creator-config")
SECRETS_DECLARE(fzta, "fzt-automate", FZTA_SECRETS);

#endif
