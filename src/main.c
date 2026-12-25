#include "driver.h"
#include "cli_package.h"

#include <stdlib.h>
#include <string.h>

static const char usage[] = "Usage: atc [main.at] [--debug | --release] [-o OUTPUT] [-I DIR]... [--exclude-c-runtime] [--emit-c] [--exception-slots N] [--link-object FILE]...\n"
                            "          [--package ID DIR [--as NAME]]... [--dep OWNER NAME TARGET]... [--module-dir OWNER NAME DIR]... [--dep-dir OWNER NAME TARGET DIR]... [--module-file OWNER NAME FILE]... [--dep-file OWNER NAME TARGET FILE]... [--cc-arg ARG]... [--link-arg ARG]...\n"
                            "       atc -c FILE.at [-o FILE.o] [--emit-c] [--debug | --release]\n"
                            "       atc --test FILE.at [-o OUTPUT] [other build options]\n"
                            "       atc FILE.o [FILE.o ...] [-o OUTPUT] [--link-arg ARG]...\n"
                            "       atc --help\n";

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        fputs(usage, stdout);
        fputs("\nDefaults: read ./main.at and write ./main.\n"
              "-c compiles one file to an object. Library files also produce a sibling .ati interface.\n"
              "--test builds a program that runs the tests in one file. The default output is FILE-test.\n"
              "  Run it with --list to print the test names, or with a number to run one test.\n"
              "Pass object files without a source to link them. Only main.at defines the entry point.\n"
              "--debug builds with -O0 -g (default). --release builds with -O2 -g0.\n"
              "-I DIR adds a standalone import root after the entry directory. Repeat in search order.\n"
              "--exclude-c-runtime disables the bundled import aliases (such as stdio).\n"
              "--exception-slots N sets the static exception pool capacity (default 1024).\n"
              "--emit-c also writes OUTPUT.c. Set CC to the C compiler executable.\n"
              "--package ID DIR declares a package source directory. The first package owns the entry file.\n"
              "  Add --as NAME to import this package by name.\n"
              "--dep OWNER NAME TARGET makes TARGET available as NAME within OWNER. IDs refer to --package entries.\n"
              "--module-dir OWNER NAME DIR makes a directory under OWNER available as NAME.\n"
              "--module-file OWNER NAME FILE binds one module file as NAME.\n"
              "--dep-file OWNER NAME TARGET FILE binds one module file inside TARGET as NAME.\n"
              "--dep-dir OWNER NAME TARGET DIR makes a directory under TARGET available as NAME within OWNER.\n"
              "--cc-arg ARG and --link-arg ARG pass one argument each to the native compiler or linker.\n"
              "--link-object FILE links a native object or static archive. Repeat in link order.\n", stdout);
        return EXIT_SUCCESS;
    }

    const char *input = NULL, *output = NULL;
    char *derived = NULL;
    bool link_only = false;
    BuildOptions options = {.exception_slots = DEFAULT_EXCEPTION_SLOTS};
    size_t dir_count = 0;
    const char **import_dirs = calloc((size_t)argc + 1, sizeof *import_dirs);
    if (!import_dirs) {
        perror("at: allocating import path");
        return EXIT_FAILURE;
    }
    int status = EXIT_FAILURE;
    NativeInputs native = {.objects.items = argv + 1}; /* Reuse already consumed argument slots. */
    PackageArgs graph = {0};
    graph.packages = calloc((size_t)argc, sizeof *graph.packages);
    graph.edges = calloc((size_t)argc, sizeof *graph.edges);
    native.cflags.items = calloc((size_t)argc, sizeof *native.cflags.items);
    native.libs.items = calloc((size_t)argc, sizeof *native.libs.items);
    if (!graph.packages || !graph.edges || !native.cflags.items || !native.libs.items) {
        perror("at");
        goto done;
    }
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        OptionResult parsed = parse_build_option(argc, argv, &i, &options);
        if (parsed == OPTION_INVALID) goto done;
        if (parsed == OPTION_PARSED) continue;
        if (!strcmp(arg, "-c")) {
            options.compile_only = true;
        } else if (!strcmp(arg, "--test")) {
            options.test = true;
        } else if (strcmp(arg, "-o") == 0 && !output && i + 1 < argc && *argv[i + 1]) {
            output = argv[++i];
        } else if (strcmp(arg, "-I") == 0 && i + 1 < argc && *argv[i + 1]) {
            import_dirs[dir_count++] = argv[++i];
        } else if (strncmp(arg, "-I", 2) == 0 && arg[2]) {
            import_dirs[dir_count++] = arg + 2;
        } else if (!strcmp(arg, "--package") && argc - i > 2 && *argv[i + 1] && *argv[i + 2]) {
            NamedPackage package = {argv[i + 1], {.source_dir = argv[i + 2]}};
            i += 2;
            if (i + 2 < argc && !strcmp(argv[i + 1], "--as")) {
                package.package.alias = argv[i + 2];
                i += 2;
            }
            graph.packages[graph.count++] = package;
        } else if ((!strcmp(arg, "--dep") || !strcmp(arg, "--module-dir") || !strcmp(arg, "--module-file")) &&
                   argc - i > 3 && *argv[i + 1] && *argv[i + 2] && *argv[i + 3]) {
            bool local = strcmp(arg, "--dep") != 0;
            graph.edges[graph.edge_count++] = (PackageEdge){argv[i + 1], argv[i + 2],
                local ? argv[i + 1] : argv[i + 3], local ? argv[i + 3] : NULL, !strcmp(arg, "--module-file")};
            i += 3;
        } else if ((!strcmp(arg, "--dep-dir") || !strcmp(arg, "--dep-file")) &&
                   argc - i > 4 && *argv[i + 1] && *argv[i + 2] && *argv[i + 3] && *argv[i + 4]) {
            graph.edges[graph.edge_count++] = (PackageEdge){argv[i + 1], argv[i + 2], argv[i + 3], argv[i + 4],
                !strcmp(arg, "--dep-file")};
            i += 4;
        } else if (!strcmp(arg, "--cc-arg") && i + 1 < argc) {
            native.cflags.items[native.cflags.count++] = argv[++i];
        } else if (!strcmp(arg, "--link-arg") && i + 1 < argc) {
            native.libs.items[native.libs.count++] = argv[++i];
        } else if (strcmp(arg, "--emit-c") == 0) {
            options.emit_c = true;
        } else if (strcmp(arg, "--link-object") == 0 && i + 1 < argc && *argv[i + 1]) {
            native.objects.items[native.objects.count++] = argv[++i];
        } else if (*arg != '-' && strlen(arg) > 2 &&
                   (!strcmp(arg + strlen(arg) - 2, ".o") || !strcmp(arg + strlen(arg) - 2, ".a"))) {
            link_only = true;
            native.objects.items[native.objects.count++] = argv[i];
        } else if (*arg && *arg != '-' && !input) {
            input = arg;
        } else {
            fputs(usage, stderr);
            goto done;
        }
    }
    if (link_only) {
        if (input || options.compile_only || options.emit_c || graph.count || graph.edge_count || dir_count) {
            fputs("at: linking objects requires no source or compile-only options\n", stderr);
            goto done;
        }
        if (link_objects(output ? output : "main", options, native)) status = EXIT_SUCCESS;
        goto done;
    }
    if (options.compile_only && (!input || native.objects.count || native.libs.count)) {
        fputs("at: -c needs one At source and no link inputs\n", stderr);
        goto done;
    }
    if (options.test && (options.compile_only || !input)) {
        fputs("at: --test needs one At source and cannot be combined with -c\n", stderr);
        goto done;
    }
    if (!input) input = "main.at";
    const char *slash = strrchr(input, '/');
    if (options.compile_only || options.test) {
        size_t n = strlen(input);
        if (n <= 3 || strcmp(input + n - 3, ".at")) {
            fprintf(stderr, "at: %s expects an .at file\n", options.test ? "--test" : "-c");
            goto done;
        }
        if (!output) {
            derived = malloc(n + sizeof "-test");
            if (!derived) { perror("at"); goto done; }
            memcpy(derived, input, n - 3);
            strcpy(derived + n - 3, options.test ? "-test" : ".o");
            output = derived;
        }
    } else if (strcmp(slash ? slash + 1 : input, "main.at") != 0) {
        fprintf(stderr, "at: expected an entry file named main.at: %s\n", input);
        goto done;
    }
    if (!resolve_packages(&graph, options.exclude_c_runtime)) goto done;
    if (build_program(input, output ? output : "main", options, native, import_dirs,
                      graph.count ? &graph.packages[0].package : NULL))
        status = EXIT_SUCCESS;
done:
    free(derived);
    free_packages(&graph);
    free(native.cflags.items);
    free(native.libs.items);
    free(import_dirs);
    return status;
}
