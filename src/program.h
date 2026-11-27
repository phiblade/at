#ifndef AT_PROGRAM_H
#define AT_PROGRAM_H

#include "lexer.h"
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>

typedef struct SourceFile SourceFile;
typedef struct Function Function;

typedef struct Structure Structure;
typedef enum { NO_POINTER, READ_POINTER, WRITE_POINTER } PointerAccess;

typedef struct Type {
    Token name;
    Structure *record;
    struct Type *element; /* For arrays. Length zero marks an inferred-length annotation. */
    struct Type *pointee;
    PointerAccess pointer_access;
    int64_t length;
    size_t array_id;
    struct Type *next;
} Type;

static inline bool unsized_array(const Type *type) {
    return type && type->element && !type->length;
}

extern Type i64_type;
extern Type bool_type;

typedef struct {
    Token name;
    Token qualifier;
    PointerAccess pointer_access;
    Type *resolved;
} TypeRef;

typedef struct Member {
    Token name;
    TypeRef type;
    bool writable;
    struct Member *next;
} Member;

struct Structure {
    Type type;
    SourceFile *file;
    Member *fields;
    bool visiting;
    bool complete;
    Structure *next;
    Structure *next_layout;
};

typedef enum { LITERAL, NAME_REF, CALL, ARITHMETIC, COMPARE, LOGICAL_NOT, ASSIGN, CONSTRUCT, FIELD, CONDITIONAL,
               ARRAY_LITERAL, INDEX, ITER_ELEMENT, DEREFERENCE, ADDRESS_OF, MATCH } ExprKind;

typedef struct Expr {
    ExprKind kind;
    Token token;
    unsigned height;
    bool contains_assignment;
    bool contains_call;
    bool grouped;
    size_t temporary;
    SourceFile *file;
    Type *type;
    struct Expr *type_source; /* First dependency for type inference. */
    struct Expr *second_type_source;
    struct Expr *next_check;
    struct Expr *next_return_check;
    Type *expected;
    bool discarded;
    bool inferring;
    bool type_known;
    bool return_checked;
    bool writable;
    Token label; /* Field label when this expression initializes a named member. */
    struct Expr *next_argument;
    union {
        int64_t value;
        struct Statement *binding; /* NULL for a parameter. */
        struct Conditional *branch;
        struct Match *match;
        struct { TypeRef type; struct Expr *items; } construct;
        struct { struct Expr *items; int64_t length; } array;
        struct {
            Token qualifier;
            Token spread; /* When present, arguments holds the one struct operand. */
            Function *target;
            struct Expr *arguments;
        } call;
        struct { struct Expr *left, *right; } operands;
    };
} Expr;

typedef struct Statement {
    Token name; /* Present for a local declaration. */
    Expr *expr; /* Expression or initializer. NULL for a loop. */
    struct Loop *loop;
    struct Statement *next;
    struct Statement *previous_binding;
    size_t local_id;
    bool used;
    TypeRef type;
    bool reassigned;
    bool array_annotation;
    Expr *length;
    bool writable;
    bool integer_known;
    int64_t integer_value;
} Statement;

typedef struct {
    Statement *first;
    Statement *last;
} Body;

typedef struct {
    Statement variable; /* Initializer is the range start or the current array element. */
    Expr *stop; /* Present for integer ranges. */
    Expr *step;
    bool runtime_step_check;
} ForLoop;

typedef struct Loop {
    Token keyword;
    Expr *precondition; /* For do/while, the body's final expression supplies the test. */
    ForLoop *iteration;
    Body body;
} Loop;

typedef struct Conditional {
    Expr *condition;
    bool scalar_operand; /* An operator expects a numeric or pointer value from either arm. */
    /* For and/or, yes evaluates the RHS and the other path retains the LHS. */
    Body yes;
    Body no;
} Conditional;

typedef struct MatchArm {
    Token token;
    Expr *labels; /* NULL for the wildcard. */
    Expr *guard;
    bool lambda;
    Statement *parameter;
    Body body;
    struct MatchArm *next;
} MatchArm;

typedef struct Match {
    Expr *subject;
    MatchArm *arms;
    Body cleanup;
} Match;

static inline bool retains_condition(const Expr *expr) {
    return expr->token.kind == TOK_AND || expr->token.kind == TOK_OR;
}

/* A declaration's expression is its initializer. Only an expression statement has a value. */
static inline Expr *body_result(const Body *body) {
    Statement *last = body->last;
    return last && !last->name.text ? last->expr : NULL;
}

struct Function {
    Token name;
    SourceFile *file;
    Member *parameters;
    TypeRef result;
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
    Structure *structures;
    Expr *checks;
    Import *imports;
    SourceFile *next;
};

typedef struct {
    SourceFile *files; /* The entry file is first. */
    SourceFile *last_file;
    Body entry;
    Structure *layouts; /* Dependencies precede their containing structs. */
    Type *arrays;
    bool runtime_exit_check;
    bool runtime_step_check;
} Program;

void emit_program(FILE *out, Program *program);
bool known_integer(const Expr *expr, int64_t *value);
bool constant_integer(const Expr *expr, int64_t *value);
/* Takes ownership of path, including on failure or a cache hit. */
SourceFile *load_source(Program *program, char *path);
SourceFile *find_input(const Program *program, const struct stat *info);
void free_sources(Program *program);

#endif
