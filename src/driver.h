#ifndef AT_DRIVER_H
#define AT_DRIVER_H

#include "compile.h"

typedef struct {
    char **paths;
    size_t count;
} LinkInputs;

enum { DEFAULT_EXCEPTION_SLOTS = 1024 };
bool parse_exception_slots(const char *arg, size_t *slots);
bool build_program(const char *input, const char *output, bool emit_c, LinkInputs objects,
                   const char *const *import_dirs, const AtPackage *package, size_t exception_slots);

#endif
