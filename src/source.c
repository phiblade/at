#define _POSIX_C_SOURCE 200809L
#include "compile.h"
#include "program.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

const CHeaderBinding c_bindings[C_HEADER_COUNT] = {
    [C_STDIO]  = {"cstdio.at",  "stdio.h"},
    [C_STDLIB] = {"cstdlib.at", "stdlib.h"},
    [C_CTYPE]  = {"cctype.at",  "ctype.h"},
    [C_STRING] = {"cstring.at", "string.h"},
    [C_ERRNO]  = {"cerrno.at",  "errno.h"},
    [C_MATH]   = {"cmath.at",   "math.h"},
};

static CHeader binding_header(const char *path, const char *base)
{
    /* Only the bundled aliases carry an implicit native header. */
    size_t dir = (size_t)(base - path);
    bool bundled = dir == strlen(AT_LIBRARY_DIR "/") && memcmp(path, AT_LIBRARY_DIR "/", dir) == 0;
    if (!bundled) return C_NONE;
    for (CHeader i = C_STDIO; i < C_HEADER_COUNT; ++i) {
        const char *module = c_bindings[i].module;
        if (strcmp(base, module) == 0 || strcmp(base, module + 1) == 0) return i;
    }
    return C_NONE;
}

static bool same_input(const SourceFile *file, const struct stat *info) {
    return file->device == info->st_dev && file->inode == info->st_ino;
}

SourceFile *find_input(const Program *program, const struct stat *info) {
    for (SourceFile *file = program->files; file; file = file->next)
        if (same_input(file, info))
            return file;
    return NULL;
}

static bool stat_directory(char *path, struct stat *info) {
    char *slash = strrchr(path, '/');
    if (!slash)
        return stat(".", info) == 0;
    char saved = slash[1];
    slash[1] = '\0';
    bool ok = stat(path, info) == 0;
    slash[1] = saved;
    return ok;
}

SourceFile *load_source(Program *program, char *path, bool *missing, const struct AtPackage *package, const char *source_root) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    CHeader header = binding_header(path, base);
    bool package_root = strcmp(base, "root.at") == 0 || strcmp(base, "root.ati") == 0;
    if (missing) *missing = false;
    FILE *input = fopen(path, "rb");
    if (!input) {
        if (missing && (errno == ENOENT || errno == ENOTDIR)) *missing = true;
        else perror(path);
        free(path);
        return NULL;
    }
    char *text = NULL;
    SourceFile *file = NULL;
    struct stat info, directory;
    if (fstat(fileno(input), &info) < 0 || !stat_directory(path, &directory)) {
        perror(path);
        goto done;
    }
    /* The directory determines where relative imports in this file will resolve.
       An alias of the entry file is always the entry, regardless of directory. */
    for (SourceFile *seen = program->files; seen; seen = seen->next) {
        if (same_input(seen, &info) && (seen == program->files ||
            (seen->package == package && strcmp(seen->source_root, source_root) == 0 &&
             seen->directory_device == directory.st_dev && seen->directory_inode == directory.st_ino &&
             seen->c_header == header && seen->package_root == package_root))) {
            file = seen;
            goto done;
        }
    }

    size_t capacity = 0;
    ssize_t size = getdelim(&text, &capacity, '\0', input);
    if (ferror(input) || (size < 0 && !feof(input))) {
        perror(path);
        goto done;
    }
    if (size > 0 && text[size - 1] == '\0') {
        Lexer lexer = {text, text, 1};
        Token end;
        do { end = next_token(&lexer); } while (end.kind != TOK_END);
        source_error(path, end, "unexpected NUL byte");
        goto done;
    }
    if (size < 0 && text)
        text[0] = '\0';
    file = calloc(1, sizeof *file);
    if (!file) {
        perror(ATC "allocating source file");
        goto done;
    }
    file->package = package;
    file->source_root = source_root;
    file->path = path;
    file->text = text;
    file->c_header = header;
    if (header) program->c_headers[header] = true;
    file->separate = program->separate && strcmp(source_root, AT_LIBRARY_DIR);
    file->imported = file->separate && program->files;
    file->path_imports = file->separate;
    if (file->separate && !set_unit_identity(file)) {
        free(file);
        file = NULL;
        goto done;
    }
    if (file->separate) {
        for (SourceFile *seen = program->files; seen; seen = seen->next) {
            if (seen->separate && seen->id == file->id) {
                free(file);
                file = seen;
                goto done;
            }
        }
    }
    file->package_root = package_root;
    file->device = info.st_dev;
    file->inode = info.st_ino;
    file->directory_device = directory.st_dev;
    file->directory_inode = directory.st_ino;
    if (program->last_file) {
        if (!file->separate) file->id = program->last_file->id + 1;
        program->last_file->next = file;
    } else {
        program->files = file;
    }
    program->last_file = file;
    path = NULL;
    text = NULL;
done:
    fclose(input);
    free(path);
    free(text);
    return file;
}

void free_sources(Program *program) {
    SourceFile *file = program->files;
    while (file) {
        SourceFile *next = file->next;
        free(file->absolute_directory);
        free(file->text);
        free(file->path);
        free(file);
        file = next;
    }
}
