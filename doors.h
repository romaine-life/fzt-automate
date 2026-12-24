// ix/fzt-automate's doors (kb ix-doors-declared-in-c-generated-at-build; ix/decl's decl_doors.h): what it reaches
// outside ix. The build makes the only code that calls them (<fzta_doors.h>), and ix.exe says them in its record. The
// programs its menu tree names (ollama, git and the rest) are outsiders it starts, not doors. The repos its launchers
// list are ix's own copies, ix/git's, and its menu is its own records (a birth brings both in its wad): it asks
// Forgejo and fzt-frontend nothing. claude-search reads claude-call's records of Claude's transcripts: it asks the
// session index nothing. hubitat-device sends the hub app's token in clear, and to that address on whatever network the PC
// is: left so, as it runs only by hand, for a fixed address at home (the coordinator, 2026-12-24).
#define FZTA_DOORS(IN, OUT, KEEPS)                                                                                 \
    OUT(homehub, "https://home-hub.home.romaine.life", DECL_DOOR_BY_OPENBAO,                                       \
        "the lights: the home hub's scenes and timers, as this machine")                                           \
    OUT(hubitat, "http://192.168.*", DECL_DOOR_BY_TOKEN,                                                           \
        "Hubitat on the home LAN, at the address its config names: a virtual device created or changed through "  \
        "its LocalDeviceCreatorAPI app, with the app's token")
