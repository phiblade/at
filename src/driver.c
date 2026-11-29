#ifdef __APPLE__
/* Darwin exposes mkdtemp() in the full <unistd.h> namespace. */
#define _DARWIN_C_SOURCE 1
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include "driver.h"

#include <errno.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

bool run_tool(char *const args[], FILE *output)
{
    posix_spawn_file_actions_t actions;
    if (output) {
        int error = posix_spawn_file_actions_init(&actions);
        if (!error) {
            error = posix_spawn_file_actions_adddup2(&actions, fileno(output), STDOUT_FILENO);
            if (!error && fileno(output) != STDOUT_FILENO)
                error = posix_spawn_file_actions_addclose(&actions, fileno(output));
            if (error) posix_spawn_file_actions_destroy(&actions);
        }
        if (error) {
            fprintf(stderr, "at: redirecting %s output: %s\n", args[0], strerror(error));
            return false;
        }
    }
    pid_t pid;
    int error = posix_spawnp(&pid, args[0], output ? &actions : NULL, NULL, args, environ);
    if (output) posix_spawn_file_actions_destroy(&actions);
    if (error) {
        fprintf(stderr, "at: cannot start %s: %s\n", args[0], strerror(error));
        return false;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        fprintf(stderr, "at: waiting for %s: %s\n", args[0], strerror(errno));
        return false;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        return true;
    fprintf(stderr, "at: %s failed\n", args[0]);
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

static bool run_cc(const char *source, const char *output, NativeInputs native, bool libm)
{
    const char *cc = getenv("CC");
    if (!cc || !*cc) cc = "cc";
    char *base[] = {(char *)cc, "-std=c11", "-O0", "-g"};
    size_t n = sizeof base / sizeof base[0];
    char **args = calloc(n + native.cflags.count + 3 + native.objects.count + native.libs.count + libm + 1,
                         sizeof *args);
    if (!args) {
        perror("at: allocating C compiler arguments");
        return false;
    }
    memcpy(args, base, sizeof base);
    for (size_t i = 0; i < native.cflags.count; ++i) args[n++] = native.cflags.items[i];
    args[n++] = "-o";
    args[n++] = (char *)output;
    args[n++] = (char *)source;
    size_t first_object = n;
    for (size_t i = 0; i < native.objects.count; ++i) {
        const char *path = native.objects.items[i];
        args[n++] = with_suffix(*path == '/' ? "" : "./", path);
    }
    for (size_t i = 0; i < native.libs.count; ++i) args[n++] = native.libs.items[i];
    if (libm) args[n++] = "-lm";
    bool ok = run_tool(args, NULL);
    for (size_t i = 0; i < native.objects.count; ++i) free(args[first_object + i]);
    free(args);
    return ok;
}

static bool output_allowed(const char *path, const Compilation *unit, Arguments objects)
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
        if (stat(objects.items[i], &obj) == 0 && obj.st_ino == target.st_ino && obj.st_dev == target.st_dev) {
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

bool parse_exception_slots(const char *arg, size_t *slots)
{
    size_t value = 0;
    if (!*arg) return false;
    for (; *arg; ++arg) {
        if (*arg < '0' || *arg > '9') return false;
        unsigned digit = (unsigned)(*arg - '0');
        if (value > (SIZE_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *slots = value;
    return true;
}

bool build_program(const char *input, const char *output, bool emit_c, NativeInputs native,
                   const char *const *import_dirs, const AtPackage *package, size_t exception_slots)
{
    Compilation *unit = at_compile(input, import_dirs, package, exception_slots);
    if (!unit)
        return false;
    bool success = false;
    char *dir = NULL, *c_file = NULL, *binary = NULL;
    char *saved_c = emit_c ? with_suffix(output, ".c") : NULL;
    if (!output_allowed(output, unit, native.objects) || (emit_c && !output_allowed(saved_c, unit, native.objects)))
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
    bool libm = at_needs_libm(unit);
    bool translated = at_write_c(unit, generated);
    at_free(unit);
    unit = NULL;
    if (fclose(generated) != 0) {
        perror(c_file);
        goto done;
    }
    if (!translated || !run_cc(c_file, binary, native, libm))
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
