#ifndef AT_COMPILE_H
#define AT_COMPILE_H

#include <stdbool.h>
#include <stdio.h>

/* Translate a single entry file. Diagnostics go to stderr. */
bool at_compile(FILE *source, const char *path, FILE *output);

#endif
