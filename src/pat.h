#ifndef AT_PAT_H
#define AT_PAT_H

#include <stdbool.h>
#include <stdio.h>

typedef struct {
    size_t vertical_params, vertical_exceptions, vertical_imports, vertical_alternatives;
} PatOptions;

/* Format a NUL-terminated source file, preserving significant block boundaries. */
bool pat_format(const char *path, const char *source, FILE *out, const PatOptions *options);

#endif
