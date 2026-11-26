#define _POSIX_C_SOURCE 200809L
#include "compile.h"

#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static const char usage[] = "Usage: at [main.at] [-o OUTPUT] [--emit-c]\n"
                            "       at --help\n";

static bool run_cc(const char *source, const char *output)
{
    const char *cc = getenv("CC");
    if (!cc || !*cc)
        cc = "cc";
    char *args[] = {(char *)cc, "-std=c11", "-O0", "-g", "-o", (char *)output,
                    (char *)source, NULL};
    pid_t pid;
    int error = posix_spawnp(&pid, cc, NULL, NULL, args, environ);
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

static bool output_allowed(const char *path, const struct stat *source)
{
    struct stat target;
    if (stat(path, &target) < 0) {
        if (errno == ENOENT)
            return true;
        perror(path);
        return false;
    }
    if (source->st_dev == target.st_dev && source->st_ino == target.st_ino) {
        fprintf(stderr, "at: output would overwrite input: %s\n", path);
        return false;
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

static bool build(const char *input, const char *output, bool emit_c)
{
    FILE *source = fopen(input, "rb");
    if (!source) {
        perror(input);
        return false;
    }
    bool success = false;
    char *dir = NULL, *c_file = NULL, *binary = NULL;
    char *saved_c = emit_c ? with_suffix(output, ".c") : NULL;
    struct stat source_info;
    if (fstat(fileno(source), &source_info) < 0) {
        perror(input);
        goto done;
    }
    if (!output_allowed(output, &source_info) ||
        (emit_c && !output_allowed(saved_c, &source_info)))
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
    bool translated = at_compile(source, input, generated);
    if (fclose(generated) != 0) {
        perror(c_file);
        goto done;
    }
    if (!translated || !run_cc(c_file, binary))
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
    fclose(source);
    return success;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        fputs(usage, stdout);
        fputs("\nDefaults: read ./main.at and write ./main.\n"
              "--emit-c also writes OUTPUT.c. Set CC to the C compiler executable.\n", stdout);
        return EXIT_SUCCESS;
    }

    const char *input = NULL, *output = NULL;
    bool emit_c = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-o") == 0 && !output && i + 1 < argc && *argv[i + 1]) {
            output = argv[++i];
        } else if (strcmp(arg, "--emit-c") == 0) {
            emit_c = true;
        } else if (*arg && *arg != '-' && !input) {
            input = arg;
        } else {
            fputs(usage, stderr);
            return EXIT_FAILURE;
        }
    }
    if (!input)
        input = "main.at";
    const char *slash = strrchr(input, '/');
    if (strcmp(slash ? slash + 1 : input, "main.at") != 0) {
        fprintf(stderr, "at: expected an entry file named main.at: %s\n", input);
        return EXIT_FAILURE;
    }
    return build(input, output ? output : "main", emit_c) ? EXIT_SUCCESS : EXIT_FAILURE;
}
