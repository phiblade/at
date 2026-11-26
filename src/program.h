#ifndef AT_PROGRAM_H
#define AT_PROGRAM_H

#include "lexer.h"
#include <stdint.h>
#include <stdio.h>

typedef enum { LITERAL, PARAMETER, CALL, ARITHMETIC } ExprKind;

typedef struct Expr {
    ExprKind kind;
    Token token;
    unsigned height;
    size_t temporary;
    struct Expr *next_argument;
    union {
        int64_t value;
        struct Expr *arguments;
        struct { struct Expr *left, *right; } operands;
    };
} Expr;

typedef struct Parameter {
    Token name;
    struct Parameter *next;
} Parameter;

typedef struct Function {
    Token name;
    Parameter *parameters;
    Expr *body;
    struct Function *next;
} Function;

typedef struct {
    Function *functions;
    Expr *entry;
    bool entry_calls_function;
} Program;

void emit_program(FILE *out, const char *path, Program *program);

#endif
