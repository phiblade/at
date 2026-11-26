#ifndef AT_PROGRAM_H
#define AT_PROGRAM_H

#include "lexer.h"
#include <stdint.h>
#include <stdio.h>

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
        struct Expr *arguments;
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

typedef struct Function {
    Token name;
    Parameter *parameters;
    Body body;
    struct Function *next;
} Function;

typedef struct {
    Function *functions;
    Body entry;
    bool runtime_exit_check;
} Program;

void emit_program(FILE *out, const char *path, Program *program);

#endif
