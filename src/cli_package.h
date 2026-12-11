#ifndef AT_CLI_PACKAGE_H
#define AT_CLI_PACKAGE_H

#include "compile.h"

typedef struct {
    const char *id;
    AtPackage package;
} NamedPackage;

typedef struct {
    const char *owner, *name, *target;
    const char *path;
    bool file;
} PackageEdge;

typedef struct {
    NamedPackage *packages;
    size_t count;
    PackageEdge *edges;
    size_t edge_count;
} PackageArgs;

bool resolve_packages(PackageArgs *args, bool exclude_c_runtime);
void free_packages(PackageArgs *args);

#endif
