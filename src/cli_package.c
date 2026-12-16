#define _XOPEN_SOURCE 700
#include "cli_package.h"
#include "lexer.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static AtPackage *find_package(PackageArgs *args, const char *id)
{
    for (size_t i = 0; i < args->count; ++i)
        if (!strcmp(args->packages[i].id, id)) return &args->packages[i].package;
    return NULL;
}

static bool available_name(const char *root, const char *name)
{
    char *path = malloc(strlen(root) + strlen(name) + sizeof "//root.at");
    if (!path) { perror("at"); return false; }
    const char *suffixes[] = {".at", "/root.at"};
    for (size_t i = 0; i < 2; ++i) {
        sprintf(path, "%s/%s%s", root, name, suffixes[i]);
        struct stat info;
        if (stat(path, &info) == 0) {
            fprintf(stderr, "at: dependency namespace '%s' conflicts with %s (choose an alias)\n", name, path);
            free(path);
            return false;
        }
        if (errno != ENOENT && errno != ENOTDIR) {
            perror(path);
            free(path);
            return false;
        }
    }
    free(path);
    return true;
}

static bool valid_namespace(const char *kind, const char *name)
{
    Lexer lexer = {name, name, 1};
    Token token = next_token(&lexer);
    if (token.kind == TOK_NAME && token.length == strlen(name)) return true;
    fprintf(stderr, "at: %s '%s' must be an At identifier\n", kind, name);
    return false;
}

bool resolve_packages(PackageArgs *args, bool exclude_c_runtime)
{
    for (size_t i = 0; i < args->count; ++i) {
        NamedPackage *p = &args->packages[i];
        p->package.id = p->id;
        if (find_package(args, p->id) != &p->package) {
            fprintf(stderr, "at: duplicate package ID '%s'\n", p->id);
            return false;
        }
        const char *alias = p->package.alias;
        if (alias && (!valid_namespace("package alias", alias) ||
                      (!exclude_c_runtime && !available_name(AT_LIBRARY_DIR, alias))))
            return false;
        struct stat info;
        if (stat(p->package.source_dir, &info) < 0 || !S_ISDIR(info.st_mode)) {
            fprintf(stderr, "at: expected a package directory at %s\n", p->package.source_dir);
            return false;
        }
    }
    for (size_t i = 0; i < args->edge_count; ++i) {
        PackageEdge e = args->edges[i];
        AtPackage *owner = find_package(args, e.owner), *target = find_package(args, e.target);
        if (!owner || !target) {
            fprintf(stderr, "at: unknown package ID '%s'\n", owner ? e.target : e.owner);
            return false;
        }
        if (!valid_namespace("dependency namespace", e.name)) return false;
        if (owner->alias && !strcmp(owner->alias, e.name)) {
            fprintf(stderr, "at: dependency namespace '%s' conflicts with package alias\n", e.name);
            return false;
        }
        for (size_t n = 0; n < owner->dependency_count; ++n)
            if (!strcmp(owner->dependencies[n].name, e.name)) {
                fprintf(stderr, "at: duplicate dependency namespace '%s'\n", e.name);
                return false;
            }
        if (!exclude_c_runtime && !available_name(AT_LIBRARY_DIR, e.name)) return false;
        AtDependency *items = realloc(owner->dependencies, (owner->dependency_count + 1) * sizeof *items);
        if (!items) { perror("at"); return false; }
        owner->dependencies = items;
        char *path = NULL;
        if (e.path) {
            char *root = realpath(target->source_dir, NULL);
            path = realpath(e.path, NULL);
            size_t n = root ? strlen(root) : 0;
            struct stat info;
            bool valid = root && path && !strncmp(root, path, n) &&
                         (n == 1 || path[n] == '/' || path[n] == '\0') &&
                         stat(path, &info) == 0 && (e.file ? S_ISREG(info.st_mode) : S_ISDIR(info.st_mode));
            free(root);
            if (valid && e.file) {
                const char *base = strrchr(path, '/');
                size_t len = strlen(path);
                valid = len >= 3 && !strcmp(path + len - 3, ".at") && strcmp(base + 1, "main.at");
            }
            if (!valid) {
                fprintf(stderr, "at: module alias '%s' needs %s inside its package source root\n",
                        e.name, e.file ? "a non-entry .at file" : "a directory");
                free(path);
                return false;
            }
        }
        items[owner->dependency_count++] = (AtDependency){e.name, target, e.file ? NULL : path, e.file ? path : NULL};
    }
    return true;
}

void free_packages(PackageArgs *args)
{
    for (size_t i = 0; i < args->count; ++i) {
        AtPackage *p = &args->packages[i].package;
        for (size_t n = 0; n < p->dependency_count; ++n) {
            free(p->dependencies[n].directory);
            free(p->dependencies[n].file);
        }
        free(p->dependencies);
    }
    free(args->packages);
    free(args->edges);
}
