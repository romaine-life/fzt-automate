// fzt-automate's records, the menu's trees, generated as every app's are (ix/language's lang_gen_records, kb
// ix-golden-paths-not-acls): their definition embedded here, written into out/gen/.../fzta_records/: records.h holds the
// types, their declaration on the log and their typed functions; records.inc the descriptors and the functions,
// included by src/trees.c alone.
#include "language/generate.h"

static const unsigned char records_proto[] = {
#embed "fzta_records/records.proto"
};

int main(int argc, char **argv) {
    static const struct lang_gen_source files[] = {{"records.proto", records_proto, sizeof records_proto}};
    return lang_gen_records(argc, argv, files, 1, "fzta", "fzta_rec_", "fzt-automate");
}
