#ifdef __APPLE__
/* Darwin exposes mkdtemp() in the full <unistd.h> namespace. */
#define _DARWIN_C_SOURCE 1
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include "driver.h"
#include "timing.h"

#include <errno.h>
#ifdef __APPLE__
#include <ftw.h>
#endif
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

static bool run_cc(const char *source, const char *output, NativeInputs native, BuildOptions options, bool libm)
{
    BuildProfile profile = options.profile;
    const char *cc = getenv("CC");
    if (!cc || !*cc) cc = "cc";
    char *base[] = {(char *)cc, "-std=c11"};
    char *profile_flags[] = {profile == PROFILE_RELEASE ? "-O2" : "-O0",
                             profile == PROFILE_RELEASE ? "-g0" : "-g"};
    size_t n = sizeof base / sizeof base[0];
    size_t flag_count = sizeof profile_flags / sizeof profile_flags[0];
    char **args = calloc(n + flag_count + native.cflags.count + 4 + native.objects.count + native.libs.count + libm + 1,
                         sizeof *args);
    if (!args) {
        perror("at: allocating C compiler arguments");
        return false;
    }
    memcpy(args, base, sizeof base);
    /* Keep the original pkg-config precedence unless the caller selects a profile. */
    if (profile == PROFILE_DEFAULT) {
        memcpy(args + n, profile_flags, sizeof profile_flags);
        n += flag_count;
    }
    for (size_t i = 0; i < native.cflags.count; ++i) args[n++] = native.cflags.items[i];
    if (profile != PROFILE_DEFAULT) {
        memcpy(args + n, profile_flags, sizeof profile_flags);
        n += flag_count;
    }
    args[n++] = "-o";
    args[n++] = (char *)output;
    if (options.compile_only) args[n++] = "-c";
    if (source) args[n++] = (char *)source;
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
    if (unit && at_is_input(unit, &target)) {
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

#ifdef __APPLE__
static int remove_entry(const char *path, const struct stat *info, int type, struct FTW *walk)
{
    (void)info;
    (void)type;
    (void)walk;
    return remove(path);
}

static bool symbols_allowed(const char *path)
{
    struct stat target;
    if (lstat(path, &target) < 0) {
        if (errno == ENOENT) return true;
        perror(path);
        return false;
    }
    if (S_ISDIR(target.st_mode)) return true;
    fprintf(stderr, "at: expected a debug symbol directory: %s\n", path);
    return false;
}

/* Apple's compiler driver puts line information in BINARY.dSYM when it compiles and links in one step.
   Publish it with the executable and retire symbols from an earlier build. The staging directory
   keeps the old bundle until the new executable is in place. */
static bool publish_program(const char *binary, const char *output, const char *dir)
{
    char *staged = with_suffix(binary, ".dSYM");
    char *symbols = with_suffix(output, ".dSYM");
    char *previous = with_suffix(dir, "/previous.dSYM");
    bool had_symbols = false, has_symbols = false, success = false;
    if (rename(symbols, previous) == 0) had_symbols = true;
    else if (errno != ENOENT) { perror(symbols); goto done; }
    if (rename(staged, symbols) == 0) has_symbols = true;
    else if (errno != ENOENT) { perror(symbols); goto restore; }
    success = publish(binary, output);
restore:
    if (!success) {
        if (has_symbols && rename(symbols, staged) < 0) perror(symbols);
        if (had_symbols && rename(previous, symbols) < 0) perror(symbols);
    }
done:
    free(staged);
    free(symbols);
    free(previous);
    return success;
}
#endif

static bool parse_exception_slots(const char *arg, size_t *slots)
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

OptionResult parse_build_option(int argc, char **argv, int *index, BuildOptions *options)
{
    const char *arg = argv[*index];
    if (!strcmp(arg, "--exclude-c-runtime")) {
        options->exclude_c_runtime = true;
        return OPTION_PARSED;
    }
    if (!strcmp(arg, "--bounds-checks")) {
        options->bounds_checks = true;
        return OPTION_PARSED;
    }
    if (strcmp(arg, "--exception-slots") == 0) {
        (*index)++;
        if (*index >= argc || !parse_exception_slots(argv[*index], &options->exception_slots)) {
            fputs("--exception-slots requires a nonnegative integer\n", stderr);
            return OPTION_INVALID;
        }
        return OPTION_PARSED;
    }
    BuildProfile profile;
    if (strcmp(arg, "--debug") == 0) profile = PROFILE_DEBUG;
    else if (strcmp(arg, "--release") == 0) profile = PROFILE_RELEASE;
    else return OPTION_UNKNOWN;
    if (options->profile != PROFILE_DEFAULT && options->profile != profile) {
        fputs("--debug and --release cannot be used together\n", stderr);
        return OPTION_INVALID;
    }
    options->profile = profile;
    return OPTION_PARSED;
}

bool build_program(const char *input, const char *output, BuildOptions options, NativeInputs native,
                   const char *const *import_dirs, const AtPackage *package)
{
    Compilation *unit = input ? at_compile(input, import_dirs, package, options.exception_slots,
                                           options.exclude_c_runtime, options.compile_only) : NULL;
    if (input && !unit) return false;
    bool success = false;
    char *dir = NULL, *c_file = NULL, *binary = NULL;
    char *interface = NULL, *staged = NULL;
    if (options.compile_only) {
        const char *base = strrchr(input, '/');
        if (strcmp(base ? base + 1 : input, "main.at")) {
            size_t n = strlen(output);
            interface = with_suffix(output, ".ati");
            if (n > 2 && !strcmp(output + n - 2, ".o")) strcpy(interface + n - 2, ".ati");
        }
    }
    char *saved_c = options.emit_c ? with_suffix(output, ".c") : NULL;
    if (!output_allowed(output, unit, native.objects) ||
        (interface && !output_allowed(interface, unit, native.objects)) ||
        (saved_c && !output_allowed(saved_c, unit, native.objects)))
        goto done;
#ifdef __APPLE__
    if (!options.compile_only) {
        char *symbols = with_suffix(output, ".dSYM");
        bool allowed = symbols_allowed(symbols);
        free(symbols);
        if (!allowed) goto done;
    }
#endif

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

    if (!input) {
        if (!run_cc(NULL, binary, native, options, true)) goto done;
        goto publish_output;
    }
    if (interface) {
        staged = with_suffix(dir, "/module.ati");
        FILE *out = fopen(staged, "w");
        if (!out) { perror(staged); goto done; }
        bool ok = at_write_interface(unit, out);
        if (fclose(out) != 0 || !ok) { fprintf(stderr, "at: could not write %s\n", interface); goto done; }
    }
    FILE *generated = fopen(c_file, "w");
    if (!generated) {
        perror(c_file);
        goto done;
    }
    bool libm = at_needs_libm(unit);
    AT_TIMER(timer);
    bool translated = at_write_c(unit, generated, options.bounds_checks || options.profile != PROFILE_RELEASE);
    if (fclose(generated) != 0) {
        perror(c_file);
        goto done;
    }
    AT_PHASE(timer, "emit and flush C");
    at_free(unit);
    unit = NULL;
    AT_PHASE(timer, "release compiler memory");
    if (!translated || !run_cc(c_file, binary, native, options, libm && !options.compile_only))
        goto done;
    AT_PHASE(timer, "native compile and link");
    if (staged && !publish(staged, interface)) goto done;
    if (saved_c && !publish(c_file, saved_c))
        goto done;
publish_output:
#ifdef __APPLE__
    success = options.compile_only ? publish(binary, output) : publish_program(binary, output, dir);
#else
    success = publish(binary, output);
#endif
done:
    if (binary) {
#ifdef __APPLE__
        if (nftw(dir, remove_entry, 16, FTW_DEPTH | FTW_PHYS) < 0) perror(dir);
#else
        if (staged) unlink(staged);
        unlink(binary);
        unlink(c_file);
        rmdir(dir);
#endif
    }
    free(binary);
    free(c_file);
    free(dir);
    free(staged);
    free(interface);
    free(saved_c);
    at_free(unit);
    return success;
}

bool link_objects(const char *output, BuildOptions options, NativeInputs native)
{
    return build_program(NULL, output, options, native, NULL, NULL);
}
