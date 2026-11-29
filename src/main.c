#include "driver.h"

#include <stdlib.h>
#include <string.h>

static const char usage[] = "Usage: at [main.at] [-o OUTPUT] [-I DIR]... [--emit-c] [--exception-slots N] [--link-object FILE]...\n"
                            "       at --help\n";

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        fputs(usage, stdout);
        fputs("\nDefaults: read ./main.at and write ./main.\n"
              "-I DIR adds an At import directory after the bundled library and the importing file's directory. Repeat in search order.\n"
              "--exception-slots N sets the static exception pool capacity (default 1024).\n"
              "--emit-c also writes OUTPUT.c. Set CC to the C compiler executable.\n"
              "--link-object FILE links a native object or static archive. Repeat in link order.\n", stdout);
        return EXIT_SUCCESS;
    }

    const char *input = NULL, *output = NULL;
    bool emit_c = false;
    size_t exception_slots = DEFAULT_EXCEPTION_SLOTS;
    size_t dir_count = 0;
    const char **import_dirs = calloc((size_t)argc + 1, sizeof *import_dirs);
    if (!import_dirs) {
        perror("at: allocating import path");
        return EXIT_FAILURE;
    }
    int status = EXIT_FAILURE;
    NativeInputs native = {.objects.items = argv + 1}; /* Reuse already consumed argument slots. */
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-o") == 0 && !output && i + 1 < argc && *argv[i + 1]) {
            output = argv[++i];
        } else if (strcmp(arg, "-I") == 0 && i + 1 < argc && *argv[i + 1]) {
            import_dirs[dir_count++] = argv[++i];
        } else if (strncmp(arg, "-I", 2) == 0 && arg[2]) {
            import_dirs[dir_count++] = arg + 2;
        } else if (strcmp(arg, "--exception-slots") == 0) {
            if (++i == argc || !parse_exception_slots(argv[i], &exception_slots)) {
                fputs("at: --exception-slots requires a nonnegative integer\n", stderr);
                goto done;
            }
        } else if (strcmp(arg, "--emit-c") == 0) {
            emit_c = true;
        } else if (strcmp(arg, "--link-object") == 0 && i + 1 < argc && *argv[i + 1]) {
            native.objects.items[native.objects.count++] = argv[++i];
        } else if (*arg && *arg != '-' && !input) {
            input = arg;
        } else {
            fputs(usage, stderr);
            goto done;
        }
    }
    if (!input)
        input = "main.at";
    const char *slash = strrchr(input, '/');
    if (strcmp(slash ? slash + 1 : input, "main.at") != 0) {
        fprintf(stderr, "at: expected an entry file named main.at: %s\n", input);
        goto done;
    }
    if (build_program(input, output ? output : "main", emit_c, native, import_dirs, NULL, exception_slots))
        status = EXIT_SUCCESS;
done:
    free(import_dirs);
    return status;
}
