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

typedef enum { PROFILE_DEFAULT, PROFILE_DEBUG, PROFILE_RELEASE } BuildProfile;
typedef struct {
    BuildProfile profile;
    size_t exception_slots;
    bool emit_c, exclude_c_runtime, compile_only, bounds_checks;
} BuildOptions;

typedef enum { OPTION_UNKNOWN, OPTION_PARSED, OPTION_INVALID } OptionResult;
OptionResult parse_build_option(int argc, char **argv, int *index, BuildOptions *options);
bool link_objects(const char *output, BuildOptions options, NativeInputs native);
bool build_program(const char *input, const char *output, BuildOptions options, NativeInputs native,
                   const char *const *import_dirs, const AtPackage *package);

#endif
