#ifndef AT_COMPILE_H
#define AT_COMPILE_H

#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

typedef struct Compilation Compilation;

/* Search the null-terminated list of additional import directories in order. */
Compilation *at_compile(const char *entry_path, const char *const *import_dirs);
bool at_is_input(const Compilation *unit, const struct stat *info);
bool at_write_c(Compilation *unit, FILE *output);
void at_free(Compilation *unit);

#endif
