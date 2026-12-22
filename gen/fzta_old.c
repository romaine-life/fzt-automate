// fzt-automate's trees as records on the house's log, from before its database (gen/fzta_old/records.proto): read by the
// language's records generator into out/gen/fzta_old/, as the app fzt-automate, for src/brought.c to bring in.
#include "language/generate.h"

static const unsigned char records_proto[] = {
#embed "fzta_old/records.proto"
};

int main(int argc, char **argv) {
    static const struct lang_gen_source files[] = {{"records.proto", records_proto, sizeof records_proto}};
    return lang_gen_records(argc, argv, files, 1, "fzta", "fzta_old_", "fzt-automate");
}
