#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "pat.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char usage[] =
    "Usage: pat [--check] [--vertical-params N] [--vertical-exceptions N]\n"
    "           [--vertical-imports N] [--vertical-alternatives N] [FILE.at | DIRECTORY ...]\n"
    "  Wrap lists of up to N items one per line, then pack to 100 columns (default: 16 for each list).\n";
static PatOptions options = {.vertical_params = 16, .vertical_exceptions = 16,
                             .vertical_imports = 16, .vertical_alternatives = 16};
static bool check;

static bool save(const char *path, mode_t mode, const char *data, size_t length)
{
    char *tmp = malloc(strlen(path) + sizeof ".pat-XXXXXX");
    if (!tmp) return false;
    sprintf(tmp, "%s.pat-XXXXXX", path);
    int fd = mkstemp(tmp);
    bool ok = false;
    if (fd >= 0) {
        FILE *out = fdopen(fd, "wb");
        if (out) {
            ok = fwrite(data, 1, length, out) == length && fchmod(fd, mode & 0777) == 0;
            if (fclose(out) != 0) ok = false;
        } else close(fd);
        if (ok) ok = rename(tmp, path) == 0;
        if (!ok) {
            int error = errno;
            unlink(tmp);
            errno = error;
        }
    }
    free(tmp);
    return ok;
}

static int format_file(const char *path, mode_t mode)
{
    FILE *in = fopen(path, "rb");
    if (!in) { perror(path); return 1; }
    char *source = NULL;
    size_t cap = 0;
    ssize_t n = getdelim(&source, &cap, '\0', in);
    bool ok = n >= 0 || feof(in);
    if (fclose(in) != 0) ok = false;
    if (!ok) { perror(path); free(source); return 1; }
    if (n <= 0) { free(source); return 0; }
    if (source[n - 1] == '\0') {
        fprintf(stderr, "%s: unexpected NUL byte\n", path);
        free(source);
        return 1;
    }
    char *result = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&result, &length);
    if (!out) { perror(path); free(source); return 1; }
    ok = pat_format(path, source, out, &options);
    if (fclose(out) != 0) { perror(path); ok = false; }
    if (ok && (length != (size_t)n || memcmp(source, result, length))) {
        if (check) { puts(path); ok = false; }
        else if (!save(path, mode, result, length)) { perror(path); ok = false; }
    }
    free(result);
    free(source);
    return !ok;
}

static int visit(const char *path, bool requested)
{
    struct stat st;
    if (lstat(path, &st) < 0) { perror(path); return 1; }
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        if (!dir) { perror(path); return 1; }
        int status = 0;
        for (;;) {
            errno = 0;
            struct dirent *entry = readdir(dir);
            if (!entry) {
                if (errno) { perror(path); status = 1; }
                break;
            }
            const char *name = entry->d_name;
            if (name[0] == '.' || !strcmp(name, "bin") || !strcmp(name, "build")) continue;
            char *child = malloc(strlen(path) + strlen(name) + 2);
            if (!child) { perror("pat"); status = 1; break; }
            sprintf(child, "%s/%s", path, name);
            status |= visit(child, false);
            free(child);
        }
        if (closedir(dir) < 0) { perror(path); status = 1; }
        return status;
    }
    size_t n = strlen(path);
    if (S_ISREG(st.st_mode) && n >= 3 && !strcmp(path + n - 3, ".at"))
        return format_file(path, st.st_mode);
    if (requested) fprintf(stderr, "pat: expected an At source file or directory: %s\n", path);
    return requested;
}

int main(int argc, char **argv)
{
    int first = 1;
    for (; first < argc && argv[first][0] == '-'; ++first) {
        if (!strcmp(argv[first], "--help")) { fputs(usage, stdout); return 0; }
        if (!strcmp(argv[first], "--")) { ++first; break; }
        if (!strcmp(argv[first], "--check")) { check = true; continue; }
        size_t *limit;
        if (!strcmp(argv[first], "--vertical-params")) limit = &options.vertical_params;
        else if (!strcmp(argv[first], "--vertical-exceptions")) limit = &options.vertical_exceptions;
        else if (!strcmp(argv[first], "--vertical-imports")) limit = &options.vertical_imports;
        else if (!strcmp(argv[first], "--vertical-alternatives")) limit = &options.vertical_alternatives;
        else { fputs(usage, stderr); return 1; }
        const char *option = argv[first++];
        const char *arg = argv[first];
        char *end;
        errno = 0;
        uintmax_t value = arg ? strtoumax(arg, &end, 10) : 0;
        if (!arg || *arg < '0' || *arg > '9' || *end || errno || value > SIZE_MAX) {
            fprintf(stderr, "pat: %s requires a nonnegative integer\n", option);
            return 1;
        }
        *limit = (size_t)value;
    }
    if (first == argc) return visit(".", true);
    int status = 0;
    for (int i = first; i < argc; ++i) status |= visit(argv[i], true);
    return status;
}
