#define _POSIX_C_SOURCE 200809L
#include "program.h"

#include <errno.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

const CHeaderBinding c_bindings[C_HEADER_COUNT] = {
    [C_STDIO]  = {"stdio",  "stdio.h"},
    [C_STDLIB] = {"stdlib", "stdlib.h"},
    [C_CTYPE]  = {"ctype",  "ctype.h"},
    [C_STRING] = {"string", "string.h"},
    [C_ERRNO]  = {"errno",  "errno.h"},
    [C_MATH]   = {"math",   "math.h"},
};

const char *builtin_directory(const char *alias)
{
    if (!strcmp(alias, "text")) return AT_LIBRARY_DIR "/text";
    static const char *const dirs[] = {NULL, AT_LIBRARY_DIR "/stdio", AT_LIBRARY_DIR "/stdlib",
        AT_LIBRARY_DIR "/ctype", AT_LIBRARY_DIR "/string", AT_LIBRARY_DIR "/errno", AT_LIBRARY_DIR "/math"};
    for (CHeader i = C_STDIO; i < C_HEADER_COUNT; ++i)
        if (!strcmp(alias, c_bindings[i].module) ||
            (alias[0] == 'c' && !strcmp(alias + 1, c_bindings[i].module))) return dirs[i];
    return NULL;
}

static CHeader binding_header(const char *directory)
{
    for (CHeader i = C_STDIO; i < C_HEADER_COUNT; ++i)
        if (!strcmp(directory, builtin_directory(c_bindings[i].module))) return i;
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
    CHeader header = !package ? binding_header(source_root) : C_NONE;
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
    SourceFile *representative = NULL;
    for (SourceFile *seen = program->files; seen; seen = seen->next) {
        if (seen->package != package || seen->directory_device != directory.st_dev ||
            seen->directory_inode != directory.st_ino || seen->c_header != header) continue;
        representative = seen->directory;
        if (same_input(seen, &info)) {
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
    file->package = package;
    file->path = path;
    file->text = text;
    file->c_header = header;
    if (header) program->c_headers[header] = true;
    file->directory = representative ? representative : file;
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

static int source_name(const struct dirent *entry)
{
    size_t n = strlen(entry->d_name);
    return n > 3 && strcmp(entry->d_name + n - 3, ".at") == 0;
}

static int sort_names(const struct dirent **left, const struct dirent **right)
{
    return strcmp((*left)->d_name, (*right)->d_name);
}

SourceFile *load_directory(Program *program, const char *path, const struct AtPackage *owner)
{
    struct stat dir;
    if (stat(path, &dir) < 0) { perror(path); return NULL; }
    SourceFile *result = NULL;
    for (SourceFile *f = program->files; f; f = f->next)
        if (f->package == owner && f->directory_device == dir.st_dev && f->directory_inode == dir.st_ino) {
            result = f->directory;
            if (result->discovered) return result;
            break;
        }
    struct dirent **entries;
    int count = scandir(path, &entries, source_name, sort_names);
    if (count < 0) { perror(path); return NULL; }
    bool ok = true;
    for (int i = 0; i < count; ++i) {
        if (ok) {
            const char *name = entries[i]->d_name;
            char *file = malloc(strlen(path) + strlen(name) + 2);
            if (!file) { perror("at"); ok = false; }
            else {
                sprintf(file, "%s/%s", path, name);
                struct stat info;
                if (stat(file, &info) < 0) { perror(file); free(file); ok = false; }
                else if (!S_ISREG(info.st_mode)) free(file);
                else {
                    SourceFile *loaded = load_source(program, file, NULL, owner, path);
                    if (!loaded) ok = false;
                    else result = loaded->directory;
                }
            }
        }
        free(entries[i]);
    }
    free(entries);
    if (ok && result) result->discovered = true;
    return ok ? result : NULL;
}

void free_sources(Program *program) {
    SourceFile *file = program->files;
    while (file) {
        SourceFile *next = file->next;
        free(file->names);
        free(file->text);
        free(file->path);
        free(file);
        file = next;
    }
}
