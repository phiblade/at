#define _POSIX_C_SOURCE 200809L
#include "compile.h"
#include "program.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 256 };

/* Names and locations borrow the source buffer. Nodes live until the file is done. */
typedef union { Expr expr; Function function; Parameter parameter; } Node;
typedef struct Block {
    struct Block *next;
    size_t used;
    Node nodes[64];
} Block;

typedef struct {
    const char *path;
    Lexer lexer;
    Token token;
    Program program;
    Block *blocks;
    jmp_buf failed;
} Parser;

static _Noreturn void fail(Parser *p, Token where, const char *message)
{
    source_error(p->path, where, message);
    longjmp(p->failed, 1);
}

static Node *allocate(Parser *p)
{
    Block *b = p->blocks;
    if (!b || b->used == sizeof b->nodes / sizeof b->nodes[0]) {
        b = calloc(1, sizeof *b);
        if (!b) {
            perror("at: allocating syntax tree");
            longjmp(p->failed, 1);
        }
        b->next = p->blocks;
        p->blocks = b;
    }
    return &b->nodes[b->used++];
}

static Token take(Parser *p)
{
    Token old = p->token;
    p->token = next_token(&p->lexer);
    return old;
}

static bool accept(Parser *p, int kind)
{
    if (p->token.kind != kind)
        return false;
    take(p);
    return true;
}

static Token expect(Parser *p, int kind, const char *message)
{
    if (p->token.kind != kind)
        fail(p, p->token, message);
    return take(p);
}

static void newlines(Parser *p)
{
    while (accept(p, TOK_NEWLINE))
        ;
}

/* After a list item, a line break is legal after a comma or before ')'. */
static bool more_items(Parser *p)
{
    bool comma = accept(p, ',');
    newlines(p);
    if (accept(p, ')'))
        return false;
    if (!comma)
        fail(p, p->token, "expected ',' or ')'");
    return true;
}

static Expr *node(Parser *p, ExprKind kind, Token token)
{
    Expr *expr = &allocate(p)->expr;
    expr->kind = kind;
    expr->token = token;
    expr->height = 1;
    return expr;
}

static void include_child(Parser *p, Expr *parent, const Expr *child)
{
    if (child->height >= MAX_DEPTH)
        fail(p, parent->token, "expression is too deeply nested");
    if (parent->height <= child->height)
        parent->height = child->height + 1;
}

static Expr *integer(Parser *p, bool negative)
{
    Token t = take(p);
    uint64_t magnitude = 0;
    uint64_t limit = (uint64_t)INT64_MAX + (negative ? 1u : 0u);
    for (size_t i = 0; i < t.length; ++i) {
        unsigned digit = (unsigned)(t.text[i] - '0');
        if (magnitude > (limit - digit) / 10) {
            t.text += i;
            fail(p, t, "integer literal exceeds I64 range");
        }
        magnitude = magnitude * 10 + digit;
    }
    Expr *expr = node(p, LITERAL, t);
    if (magnitude > INT64_MAX)
        expr->value = INT64_MIN;
    else
        expr->value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
    return expr;
}

static Expr *expression(Parser *p, int minimum, unsigned depth);

static Expr *operand(Parser *p, unsigned depth)
{
    Token t = p->token;
    if (depth > MAX_DEPTH)
        fail(p, t, "expression is too deeply nested");
    if (t.kind == TOK_INTEGER)
        return integer(p, false);
    if (accept(p, '+') || accept(p, '-')) {
        if (p->token.kind == TOK_INTEGER)
            return integer(p, t.kind == '-');
        Expr *expr = node(p, ARITHMETIC, t);
        expr->operands.right = operand(p, depth + 1);
        include_child(p, expr, expr->operands.right);
        return expr;
    }
    if (accept(p, '(')) {
        Expr *inner = expression(p, 1, depth + 1);
        expect(p, ')', "expected ')'");
        return inner;
    }
    if (t.kind != TOK_NAME)
        fail(p, t, "expected an expression");
    take(p);
    if (!accept(p, '('))
        return node(p, PARAMETER, t);

    Expr *call = node(p, CALL, t);
    Expr **tail = &call->arguments;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Expr *arg = expression(p, 1, depth + 1);
            include_child(p, call, arg);
            *tail = arg;
            tail = &arg->next_argument;
        } while (more_items(p));
    }
    return call;
}

static int precedence(int op)
{
    switch (op) {
    case '+': case '-': return 1;
    case '*': case '/': case '%': return 2;
    default: return 0;
    }
}

static Expr *expression(Parser *p, int minimum, unsigned depth)
{
    Expr *left = operand(p, depth);
    for (;;) {
        int level = precedence(p->token.kind);
        if (level < minimum)
            return left;
        Token op = take(p);
        Expr *right = expression(p, level + 1, depth + 1);
        Expr *expr = node(p, ARITHMETIC, op);
        expr->operands.left = left;
        expr->operands.right = right;
        include_child(p, expr, left);
        include_child(p, expr, right);
        left = expr;
    }
}

static void integer_type(Parser *p)
{
    if (!token_is(p->token, "I64"))
        fail(p, p->token, "expected I64");
    take(p);
}

static Parameter *find_parameter(Function *f, Token name)
{
    for (Parameter *param = f->parameters; param; param = param->next)
        if (same_name(param->name, name))
            return param;
    return NULL;
}

static Function *find_function(Program *program, Token name)
{
    for (Function *f = program->functions; f; f = f->next)
        if (same_name(f->name, name))
            return f;
    return NULL;
}

static Function *function_definition(Parser *p)
{
    Token keyword = take(p);
    Token name = expect(p, TOK_NAME, "expected a function name");
    if (find_function(&p->program, name))
        fail(p, name, "duplicate function name");
    Function *f = &allocate(p)->function;
    f->name = name;
    expect(p, '(', "expected '(' after function name");
    Parameter **tail = &f->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Token param = expect(p, TOK_NAME, "expected a parameter name");
            if (find_parameter(f, param))
                fail(p, param, "duplicate parameter name");
            expect(p, ':', "expected ':' after parameter name");
            integer_type(p);
            *tail = &allocate(p)->parameter;
            (*tail)->name = param;
            tail = &(*tail)->next;
        } while (more_items(p));
    }
    expect(p, ':', "expected ':' after parameter list");
    Lexer lookahead = p->lexer;
    if (p->token.kind == TOK_NAME && next_token(&lookahead).kind == ':') {
        integer_type(p);
        take(p); /* Colon before the annotated function's body. */
    }
    if (accept(p, TOK_NEWLINE)) {
        newlines(p);
        if (p->token.kind == TOK_END ||
            p->token.text - p->token.line_start <= keyword.text - keyword.line_start)
            fail(p, p->token, "expected an indented function body");
    }
    f->body = expression(p, 1, 1);
    return f;
}

static void parse_file(Parser *p)
{
    p->token = next_token(&p->lexer);
    newlines(p);
    ptrdiff_t top_indent = p->token.text - p->token.line_start;
    Function **tail = &p->program.functions;
    while (p->token.kind != TOK_END) {
        if (p->token.text - p->token.line_start != top_indent)
            fail(p, p->token, "unexpected indentation at file scope");
        if (p->token.kind == TOK_FUNCTION) {
            *tail = function_definition(p);
            tail = &(*tail)->next;
        } else {
            if (p->program.entry)
                fail(p, p->token, "only one top-level expression is supported");
            p->program.entry = expression(p, 1, 1);
        }
        if (p->token.kind != TOK_END && p->token.kind != TOK_NEWLINE)
            fail(p, p->token, "unexpected text after expression");
        newlines(p);
    }
}

/* All declarations are indexed before any body is checked. */
static void resolve(Parser *p, Function *scope, Expr *expr)
{
    switch (expr->kind) {
    case LITERAL:
        break;
    case ARITHMETIC:
        if (expr->operands.left)
            resolve(p, scope, expr->operands.left);
        resolve(p, scope, expr->operands.right);
        break;
    case PARAMETER:
        if (!scope || !find_parameter(scope, expr->token))
            fail(p, expr->token, "unknown parameter");
        break;
    case CALL: {
        if (scope && find_parameter(scope, expr->token))
            fail(p, expr->token, "I64 parameter cannot be called");
        Function *f = find_function(&p->program, expr->token);
        if (!f)
            fail(p, expr->token, "unknown function");
        if (!scope)
            p->program.entry_calls_function = true;
        Parameter *param = f->parameters;
        for (Expr *arg = expr->arguments; arg; arg = arg->next_argument) {
            if (!param)
                fail(p, arg->token, "too many arguments");
            resolve(p, scope, arg);
            param = param->next;
        }
        if (param)
            fail(p, expr->token, "too few arguments");
        break;
    }
    }
}

static bool translate(Parser *p, FILE *output)
{
    /* Syntax errors abandon this file. The caller owns the source and all blocks. */
    if (setjmp(p->failed))
        return false;
    parse_file(p);
    for (Function *f = p->program.functions; f; f = f->next)
        resolve(p, f, f->body);
    if (p->program.entry)
        resolve(p, NULL, p->program.entry);
    emit_program(output, p->path, &p->program);
    if (ferror(output)) {
        perror("at: writing generated C");
        return false;
    }
    return true;
}

bool at_compile(FILE *source, const char *path, FILE *output)
{
    /* A NUL delimiter either reads the entire source or locates an invalid byte. */
    char *buffer = NULL;
    size_t capacity = 0;
    ssize_t length = getdelim(&buffer, &capacity, '\0', source);
    const char *text = length < 0 ? "" : buffer;
    Parser p = {.path = path, .lexer = {text, text, 1}};
    bool success = false;
    if (ferror(source) || (length < 0 && !feof(source))) {
        perror(path);
    } else if (length > 0 && buffer[length - 1] == '\0') {
        Token end;
        do { end = next_token(&p.lexer); } while (end.kind != TOK_END);
        source_error(path, end, "unexpected NUL byte");
    } else {
        success = translate(&p, output);
    }
    while (p.blocks) {
        Block *next = p.blocks->next;
        free(p.blocks);
        p.blocks = next;
    }
    free(buffer);
    return success;
}
