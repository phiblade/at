#ifndef AT_PROGRAM_H
#define AT_PROGRAM_H

#include "lexer.h"
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>

typedef struct SourceFile SourceFile;
typedef struct Function Function;

typedef enum { LITERAL, NAME_REF, CALL, ARITHMETIC, ASSIGN } ExprKind;

typedef struct Expr {
    ExprKind kind;
    Token token;
    unsigned height;
    bool contains_assignment;
    size_t temporary;
    struct Expr *next_argument;
    union {
        int64_t value;
        struct {
            Token qualifier;
            Function *target;
            struct Expr *arguments;
        } call;
        struct { struct Expr *left, *right; } operands;
    };
} Expr;

typedef struct Statement {
    Token name; /* Empty for an expression statement. */
    Expr *expr;
    struct Statement *next;
    struct Statement *previous_binding;
    bool used;
    bool writable;
} Statement;

typedef struct {
    Statement *first;
    Statement *last;
} Body;

/* A declaration's expression is its initializer. Only an expression statement has a value. */
static inline Expr *body_result(const Body *body) {
    Statement *last = body->last;
    return last && !last->name.text ? last->expr : NULL;
}

typedef struct Parameter {
    Token name;
    bool writable;
    struct Parameter *next;
} Parameter;

struct Function {
    Token name;
    size_t file_id;
    Parameter *parameters;
    Body body;
    struct Function *next;
};

typedef struct Import {
    Token name;
    SourceFile *file;
    bool used;
    struct Import *next;
} Import;

struct SourceFile {
    char *path;
    char *text;
    dev_t device;
    ino_t inode;
    dev_t directory_device;
    ino_t directory_inode;
    size_t id;
    Function *functions;
    Import *imports;
    SourceFile *next;
};

typedef struct {
    SourceFile *files; /* The entry file is first. */
    SourceFile *last_file;
    Body entry;
    bool runtime_exit_check;
} Program;

void emit_program(FILE *out, Program *program);
/* Takes ownership of path, including on failure or a cache hit. */
SourceFile *load_source(Program *program, char *path);
SourceFile *find_input(const Program *program, const struct stat *info);
void free_sources(Program *program);

#endif
