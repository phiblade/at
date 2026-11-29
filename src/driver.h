#ifndef AT_DRIVER_H
#define AT_DRIVER_H

#include "compile.h"

typedef struct {
    char **items;
    size_t count;
} Arguments;

typedef struct {
    Arguments objects, cflags, libs;
} NativeInputs;

/* A non-null output file captures the child's standard output. */
bool run_tool(char *const args[], FILE *output);

enum { DEFAULT_EXCEPTION_SLOTS = 1024 };
bool parse_exception_slots(const char *arg, size_t *slots);
bool build_program(const char *input, const char *output, bool emit_c, NativeInputs native,
                   const char *const *import_dirs, const AtPackage *package, size_t exception_slots);

#endif
