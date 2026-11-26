#ifndef AT_COMPILE_H
#define AT_COMPILE_H

#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

typedef struct Compilation Compilation;

/* Load and check the entry file and its imports. Diagnostics go to stderr. */
Compilation *at_compile(const char *entry_path);
bool at_is_input(const Compilation *unit, const struct stat *info);
bool at_write_c(Compilation *unit, FILE *output);
void at_free(Compilation *unit);

#endif
