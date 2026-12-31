#ifndef AT_COMPILE_H
#define AT_COMPILE_H

/* Starts every compiler message that has no source location. */
#define ATC "atc: "

#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

typedef struct Compilation Compilation;

typedef struct AtPackage AtPackage;

typedef struct {
    const char *name; /* Namespace visible in the declaring package. */
    const AtPackage *target;
    char *directory; /* Canonical directory for a $-only alias in the owner. */
    char *file; /* Canonical file for a $-only alias in the owner. */
} AtDependency;

struct AtPackage {
    const char *source_dir;
    const char *id; /* Stable across builds in different checkout directories. */
    const char *alias; /* Explicit namespace for imports within this package. */
    AtDependency *dependencies;
    size_t dependency_count;
};

/* import_dirs is null-terminated. A supplied package graph lives until at_free. */
Compilation *at_compile(const char *entry_path, const char *const *import_dirs, const AtPackage *package,
                        size_t exception_slots, bool exclude_c_runtime, bool separate, bool testing);
bool at_is_input(const Compilation *unit, const struct stat *info);
bool at_needs_libm(const Compilation *unit);
bool at_write_interface(Compilation *unit, FILE *output);
bool at_write_c(Compilation *unit, FILE *output);
void at_free(Compilation *unit);

#endif
