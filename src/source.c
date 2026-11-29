#define _POSIX_C_SOURCE 200809L
#include "program.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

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

SourceFile *load_source(Program *program, char *path, bool search_library) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    unsigned header = 0;
    if (strcmp(base, "cstdio.at") == 0) header = C_STDIO;
    if (strcmp(base, "cstdlib.at") == 0) header = C_STDLIB;
    FILE *input = fopen(path, "rb");
    if (!input && errno == ENOENT && search_library) {
        char *bundled = malloc(sizeof(AT_LIBRARY_DIR "/") + strlen(base));
        if (!bundled) {
            perror("at: allocating library path");
            free(path);
            return NULL;
        }
        sprintf(bundled, "%s/%s", AT_LIBRARY_DIR, base);
        input = fopen(bundled, "rb");
        if (input || errno != ENOENT) {
            free(path);
            path = bundled;
        } else {
            free(bundled);
        }
    }
    if (!input) {
        perror(path);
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
            (seen->directory_device == directory.st_dev && seen->directory_inode == directory.st_ino &&
             seen->c_header == header))) {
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
        perror("at: allocating source file");
        goto done;
    }
    file->path = path;
    file->text = text;
    file->c_header = header;
    file->device = info.st_dev;
    file->inode = info.st_ino;
    file->directory_device = directory.st_dev;
    file->directory_inode = directory.st_ino;
    if (program->last_file) {
        file->id = program->last_file->id + 1;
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
        free(file->text);
        free(file->path);
        free(file);
        file = next;
    }
}
