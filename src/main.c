// fzt-automate as its own program, for this repo's tests; in the world it is the fzt-automate role
// (fzta_run) and each built-in by its own name (fzta_run_as).
#include "fzta.h"

int main(int argc, char **argv) {
    size_t count = argc > 0 ? (size_t)argc : 0;
    str *args = ALLOC(alloc_heap(), str, count > 0 ? count : 1);
    for (size_t i = 0; i < count; i++) args[i] = str_from(argv[i]);
    int code = fzta_main_argv(args, count);
    ALLOC_DROP(alloc_heap(), args, count > 0 ? count : 1);
    return code;
}
