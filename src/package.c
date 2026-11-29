#define _XOPEN_SOURCE 700
#include "driver.h"
#include "lexer.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <yaml.h>

/* Retain the YAML document while compiling. Names can borrow its scalars. */
typedef struct Project {
    AtPackage package;
    char *directory, *manifest, *source;
    yaml_document_t document;
    struct Project *next;
} Project;

typedef struct {
    Project *first;
    Project **tail;
} Projects;

static _Noreturn void error(const char *path, size_t line, const char *format, ...)
{
    fprintf(stderr, "%s", path);
    if (line) fprintf(stderr, ":%zu", line);
    fputs(": error: ", stderr);
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    exit(EXIT_FAILURE);
}

static void *allocate(size_t count, size_t size)
{
    void *result = calloc(count, size);
    if (!result) { perror("at-build"); exit(EXIT_FAILURE); }
    return result;
}

static char *join(const char *directory, const char *path)
{
    size_t n = *path == '/' ? 0 : strlen(directory);
    char *result = allocate(n + strlen(path) + 2, 1);
    memcpy(result, directory, n);
    if (n && directory[n - 1] != '/') result[n++] = '/';
    strcpy(result + n, path);
    return result;
}

static char *directory_path(const char *manifest, const char *directory, const char *path)
{
    char *joined = join(directory, path);
    char *absolute = realpath(joined, NULL);
    struct stat info;
    if (!absolute || stat(absolute, &info) < 0)
        error(manifest, 0, "%s: %s", joined, strerror(errno));
    if (!S_ISDIR(info.st_mode)) error(manifest, 0, "expected a directory at %s", absolute);
    free(joined);
    return absolute;
}

/* Intern packages by canonical directory. A diamond shares sources and startup. */
static Project *project_at(Projects *projects, char *directory)
{
    for (Project *p = projects->first; p; p = p->next) {
        if (strcmp(p->directory, directory) == 0) {
            free(directory);
            return p;
        }
    }
    Project *p = allocate(1, sizeof *p);
    p->directory = directory;
    p->manifest = join(directory, "at.yml");
    *projects->tail = p;
    projects->tail = &p->next;
    return p;
}

static yaml_node_t *node(Project *p, int id)
{
    return yaml_document_get_node(&p->document, id);
}

static const char *scalar(Project *p, yaml_node_t *n)
{
    if (n->type != YAML_SCALAR_NODE || !n->data.scalar.length ||
        memchr(n->data.scalar.value, 0, n->data.scalar.length))
        error(p->manifest, n->start_mark.line + 1, "expected a nonempty string");
    return (const char *)n->data.scalar.value;
}

typedef struct { const char *key; yaml_node_t **value; } Field;

static void fields(Project *p, yaml_node_t *n, const Field *allowed)
{
    if (n->type != YAML_MAPPING_NODE)
        error(p->manifest, n->start_mark.line + 1, "expected a mapping");
    for (yaml_node_pair_t *pair = n->data.mapping.pairs.start; pair < n->data.mapping.pairs.top; ++pair) {
        yaml_node_t *key = node(p, pair->key);
        const char *name = scalar(p, key);
        const Field *f = allowed;
        while (f->key && strcmp(name, f->key) != 0) ++f;
        if (!f->key) error(p->manifest, key->start_mark.line + 1, "unsupported manifest field '%s'", name);
        if (*f->value) error(p->manifest, key->start_mark.line + 1, "duplicate field '%s'", name);
        *f->value = node(p, pair->value);
    }
}

static void load_yaml(Project *p)
{
    FILE *file = fopen(p->manifest, "rb");
    if (!file) error(p->manifest, 0, "%s", strerror(errno));
    yaml_parser_t parser;
    if (!yaml_parser_initialize(&parser)) error(p->manifest, 0, "cannot initialize YAML parser");
    yaml_parser_set_input_file(&parser, file);
    yaml_document_t extra;
    if (!yaml_parser_load(&parser, &p->document) || !yaml_parser_load(&parser, &extra))
        error(p->manifest, parser.problem_mark.line + 1, "%s", parser.problem);
    if (yaml_document_get_root_node(&extra)) error(p->manifest, 0, "expected one YAML document");
    yaml_document_delete(&extra);
    yaml_parser_delete(&parser);
    fclose(file);
}

/* A local alias must have one unambiguous meaning under system-first lookup. */
static void check_root_name(Project *p, const char *root, const char *name, size_t line)
{
    char *bare = join(root, name);
    size_t length = strlen(bare);
    char *path = allocate(length + sizeof "/index.at", 1);
    strcpy(path, bare);
    struct stat info;
    const char *suffixes[] = {".at", "/index.at"};
    for (size_t i = 0; i < sizeof suffixes / sizeof suffixes[0]; ++i) {
        strcpy(path + length, suffixes[i]);
        if (stat(path, &info) == 0)
            error(p->manifest, line, "dependency namespace '%s' conflicts with %s (choose an alias with 'as')", name, path);
        if (errno != ENOENT && errno != ENOTDIR)
            error(p->manifest, line, "%s: %s", path, strerror(errno));
    }
    free(path);
    free(bare);
}

static void dependencies(Projects *projects, Project *p, yaml_node_t *mapping)
{
    if (mapping->type != YAML_MAPPING_NODE)
        error(p->manifest, mapping->start_mark.line + 1, "dependencies must be a mapping");
    yaml_node_pair_t *start = mapping->data.mapping.pairs.start, *end = mapping->data.mapping.pairs.top;
    if (start == end) return;
    p->package.dependencies = allocate((size_t)(end - start), sizeof *p->package.dependencies);
    for (yaml_node_pair_t *pair = start; pair < end; ++pair) {
        yaml_node_t *key = node(p, pair->key), *path = NULL, *alias = NULL;
        size_t line = key->start_mark.line + 1;
        const char *name = scalar(p, key);
        for (yaml_node_pair_t *prev = start; prev < pair; ++prev)
            if (strcmp(name, scalar(p, node(p, prev->key))) == 0)
                error(p->manifest, line, "duplicate dependency '%s'", name);
        fields(p, node(p, pair->value), (Field[]){{"path", &path}, {"as", &alias}, {0}});
        if (!path) error(p->manifest, line, "dependency '%s' needs a local path", name);
        if (alias) name = scalar(p, alias);
        Lexer lexer = {name, name, 1};
        Token token = next_token(&lexer);
        if (token.kind != TOK_NAME || token.length != strlen(name))
            error(p->manifest, line, "dependency namespace '%s' must be an At identifier (set 'as')", name);
        for (size_t i = 0; i < p->package.dependency_count; ++i)
            if (strcmp(name, p->package.dependencies[i].name) == 0)
                error(p->manifest, line, "duplicate dependency namespace '%s'", name);
        check_root_name(p, AT_LIBRARY_DIR, name, line);
        check_root_name(p, p->source, name, line);
        char *directory = directory_path(p->manifest, p->directory, scalar(p, path));
        Project *target = project_at(projects, directory);
        p->package.dependencies[p->package.dependency_count++] = (AtDependency){name, &target->package};
    }
}

static void read_project(Projects *projects, Project *p)
{
    load_yaml(p);
    yaml_node_t *root = yaml_document_get_root_node(&p->document);
    if (!root) error(p->manifest, 0, "empty manifest");
    yaml_node_t *name = NULL, *source = NULL, *deps = NULL;
    fields(p, root, (Field[]){{"name", &name}, {"source", &source}, {"dependencies", &deps}, {0}});
    if (!name) error(p->manifest, 0, "missing package name");
    const char *package_name = scalar(p, name);
    if (strchr(package_name, '/') || strcmp(package_name, ".") == 0 || strcmp(package_name, "..") == 0)
        error(p->manifest, name->start_mark.line + 1, "package name must be a single filename");
    p->source = directory_path(p->manifest, p->directory, source ? scalar(p, source) : "src");
    p->package.source_dir = p->source;
    if (deps) dependencies(projects, p, deps);
}

int main(int argc, char **argv)
{
    size_t exception_slots = DEFAULT_EXCEPTION_SLOTS;
    if (argc != 1 && !(argc == 3 && strcmp(argv[1], "--exception-slots") == 0 &&
                       parse_exception_slots(argv[2], &exception_slots))) {
        bool help = argc == 2 && strcmp(argv[1], "--help") == 0;
        fputs("Usage: at-build [--exception-slots N]\nBuild the local at.yml project into bin/main.\n", help ? stdout : stderr);
        return help ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    Projects projects = {.tail = &projects.first};
    Project *app = project_at(&projects, directory_path("at.yml", ".", "."));
    for (Project *p = app; p; p = p->next) read_project(&projects, p);
    char *entry = join(app->source, "main.at");
    if (mkdir("bin", 0777) < 0 && errno != EEXIST) error("bin", 0, "%s", strerror(errno));
    bool ok = build_program(entry, "bin/main", false, (LinkInputs){0}, (const char *[]){NULL}, &app->package, exception_slots);
    free(entry);
    while (projects.first) {
        Project *p = projects.first;
        projects.first = p->next;
        yaml_document_delete(&p->document);
        free(p->package.dependencies);
        free(p->directory);
        free(p->manifest);
        free(p->source);
        free(p);
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
