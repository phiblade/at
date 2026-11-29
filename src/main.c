#ifdef __APPLE__
/* Darwin exposes mkdtemp() in the full <unistd.h> namespace. */
#define _DARWIN_C_SOURCE 1
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include "compile.h"

#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static const char usage[] = "Usage: at [main.at] [-o OUTPUT] [-I DIR]... [--emit-c] [--link-object FILE]...\n"
                            "       at --help\n";

typedef struct {
    char **paths;
    size_t count;
} LinkInputs;

static char *with_suffix(const char *path, const char *suffix);

static bool run_cc(const char *source, const char *output, LinkInputs objects)
{
    const char *cc = getenv("CC");
    if (!cc || !*cc)
        cc = "cc";
    char *base[] = {(char *)cc, "-std=c11", "-O0", "-g", "-o", (char *)output, (char *)source};
    size_t n = sizeof base / sizeof base[0];
    char **args = calloc(n + objects.count + 1, sizeof *args);
    if (!args) {
        perror("at: allocating C compiler arguments");
        return false;
    }
    memcpy(args, base, sizeof base);
    for (size_t i = 0; i < objects.count; ++i) {
        const char *path = objects.paths[i];
        args[n + i] = with_suffix(*path == '/' ? "" : "./", path);
    }
    pid_t pid;
    int error = posix_spawnp(&pid, cc, NULL, NULL, args, environ);
    for (size_t i = 0; i < objects.count; ++i) free(args[n + i]);
    free(args);
    if (error) {
        fprintf(stderr, "at: cannot start %s: %s\n", cc, strerror(error));
        return false;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        perror("at: waiting for C compiler");
        return false;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        return true;
    fprintf(stderr, "at: C compiler %s failed\n", cc);
    return false;
}

static char *with_suffix(const char *path, const char *suffix)
{
    char *result = malloc(strlen(path) + strlen(suffix) + 1);
    if (!result) {
        perror("at: allocating path");
        exit(EXIT_FAILURE);
    }
    strcpy(result, path);
    strcat(result, suffix);
    return result;
}

static bool output_allowed(const char *path, const Compilation *unit, LinkInputs objects)
{
    struct stat target;
    if (stat(path, &target) < 0) {
        if (errno == ENOENT)
            return true;
        perror(path);
        return false;
    }
    if (at_is_input(unit, &target)) {
        fprintf(stderr, "at: output would overwrite input: %s\n", path);
        return false;
    }
    for (size_t i = 0; i < objects.count; ++i) {
        struct stat obj;
        if (stat(objects.paths[i], &obj) == 0 && obj.st_ino == target.st_ino && obj.st_dev == target.st_dev) {
            fprintf(stderr, "at: output would overwrite link input: %s\n", path);
            return false;
        }
    }
    if (!S_ISREG(target.st_mode)) {
        fprintf(stderr, "at: expected a regular output file: %s\n", path);
        return false;
    }
    return true;
}

static bool publish(const char *from, const char *to)
{
    if (rename(from, to) == 0)
        return true;
    perror(to);
    return false;
}

static bool build(const char *input, const char *output, bool emit_c, LinkInputs objects,
                  const char *const *import_dirs)
{
    Compilation *unit = at_compile(input, import_dirs);
    if (!unit)
        return false;
    bool success = false;
    char *dir = NULL, *c_file = NULL, *binary = NULL;
    char *saved_c = emit_c ? with_suffix(output, ".c") : NULL;
    if (!output_allowed(output, unit, objects) || (emit_c && !output_allowed(saved_c, unit, objects)))
        goto done;

    /* Stage beside the destination so a failed compiler cannot clobber it.
       Prefix relative paths with ./ even when their first component starts with '-'. */
    dir = output[0] == '/' ? with_suffix(output, "") : with_suffix("./", output);
    char *slash = strrchr(dir, '/');
    slash[1] = '\0';
    char *temporary = with_suffix(dir, ".at-XXXXXX");
    free(dir);
    dir = temporary;
    if (!mkdtemp(dir)) {
        perror(dir);
        goto done;
    }
    c_file = with_suffix(dir, "/program.c");
    binary = with_suffix(dir, "/program");

    FILE *generated = fopen(c_file, "w");
    if (!generated) {
        perror(c_file);
        goto done;
    }
    bool translated = at_write_c(unit, generated);
    at_free(unit);
    unit = NULL;
    if (fclose(generated) != 0) {
        perror(c_file);
        goto done;
    }
    if (!translated || !run_cc(c_file, binary, objects))
        goto done;
    if (emit_c && !publish(c_file, saved_c))
        goto done;
    success = publish(binary, output);
done:
    if (binary) {
        unlink(binary);
        unlink(c_file);
        rmdir(dir);
    }
    free(binary);
    free(c_file);
    free(dir);
    free(saved_c);
    at_free(unit);
    return success;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        fputs(usage, stdout);
        fputs("\nDefaults: read ./main.at and write ./main.\n"
              "-I DIR adds an At import directory after the bundled library and the importing file's directory. Repeat in search order.\n"
              "--emit-c also writes OUTPUT.c. Set CC to the C compiler executable.\n"
              "--link-object FILE links a native object or static archive. Repeat in link order.\n", stdout);
        return EXIT_SUCCESS;
    }

    const char *input = NULL, *output = NULL;
    bool emit_c = false;
    size_t dir_count = 0;
    const char **import_dirs = calloc((size_t)argc + 1, sizeof *import_dirs);
    if (!import_dirs) {
        perror("at: allocating import path");
        return EXIT_FAILURE;
    }
    int status = EXIT_FAILURE;
    LinkInputs objects = {.paths = argv + 1}; /* Reuse already consumed argument slots. */
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-o") == 0 && !output && i + 1 < argc && *argv[i + 1]) {
            output = argv[++i];
        } else if (strcmp(arg, "-I") == 0 && i + 1 < argc && *argv[i + 1]) {
            import_dirs[dir_count++] = argv[++i];
        } else if (strncmp(arg, "-I", 2) == 0 && arg[2]) {
            import_dirs[dir_count++] = arg + 2;
        } else if (strcmp(arg, "--emit-c") == 0) {
            emit_c = true;
        } else if (strcmp(arg, "--link-object") == 0 && i + 1 < argc && *argv[i + 1]) {
            objects.paths[objects.count++] = argv[++i];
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
    if (build(input, output ? output : "main", emit_c, objects, import_dirs))
        status = EXIT_SUCCESS;
done:
    free(import_dirs);
    return status;
}
