// ix/fzt-automate's doors (kb ix-doors-declared-in-c-generated-at-build; ix/decl's decl_doors.h): what it reaches
// outside ix. The build makes the only code that calls them (<fzta_doors.h>), and ix.exe says them in its record. The
// programs its menu tree names (ollama, git and the rest) are outsiders it starts, not doors. The repos its launchers
// list are ix's own copies, ix/git's (a birth brings them in its wad): it asks Forgejo nothing.
#define FZTA_DOORS(IN, OUT, KEEPS)                                                                                 \
    OUT(homehub, "https://home-hub.home.romaine.life", DECL_DOOR_BY_OPENBAO,                                       \
        "the lights: the home hub's scenes and timers, as this machine")                                           \
    OUT(hubitat, "http://192.168.*", DECL_DOOR_BY_TOKEN,                                                           \
        "Hubitat on the home LAN, at the address its config names: a virtual device created or changed through "  \
        "its LocalDeviceCreatorAPI app, with the app's token")                                                     \
    OUT(frontend, "https://fzt-frontend.home.romaine.life", DECL_DOOR_BY_OPENBAO | DECL_DOOR_BOOTSTRAP,            \
        "the menu service: the menu tree and its bookmarks, read and saved; until they are born into ix")          \
    OUT(sessionindex, "https://session-index.home.romaine.life", DECL_DOOR_BY_OPENBAO | DECL_DOOR_BOOTSTRAP,       \
        "the session index's search, for the menu's search; until the index is born into ix")
