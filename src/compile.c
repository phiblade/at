#define _POSIX_C_SOURCE 200809L
#include "compile.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* A node contains a literal, a unary operator (right), or a binary operator. */
typedef struct Expr {
    char op;
    unsigned height;
    int64_t value;
    struct Expr *left;
    struct Expr *right;
} Expr;

typedef struct {
    const char *path;
    size_t line;
    const char *start;
    const char *cursor;
} Parser;

enum { MAX_DEPTH = 256 };

static void diagnostic(const Parser *p, const char *message)
{
    fprintf(stderr, "%s:%zu:%zu: error: %s\n%s\n", p->path, p->line,
            (size_t)(p->cursor - p->start) + 1, message, p->start);
    for (const char *s = p->start; s < p->cursor; ++s)
        fputc(*s == '\t' ? '\t' : ' ', stderr);
    fputs("^\n", stderr);
}

static void skip_space(Parser *p)
{
    p->cursor += strspn(p->cursor, " \t");
}

static void free_expr(Expr *expr)
{
    if (expr) {
        free_expr(expr->left);
        free_expr(expr->right);
        free(expr);
    }
}

static Expr *node(Parser *p, char op, Expr *left, Expr *right, int64_t value)
{
    unsigned height = right ? right->height + 1 : 1;
    if (left && left->height >= height)
        height = left->height + 1;
    Expr *expr = NULL;
    if (height > MAX_DEPTH) {
        diagnostic(p, "expression is too deeply nested");
    } else {
        expr = malloc(sizeof *expr);
        if (expr) {
            *expr = (Expr){op, height, value, left, right};
            return expr;
        }
        perror("at: allocating expression");
    }
    free_expr(left);
    free_expr(right);
    return NULL;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static Expr *integer(Parser *p, bool negative)
{
    uint64_t magnitude = 0;
    uint64_t limit = (uint64_t)INT64_MAX + (negative ? 1u : 0u);
    while (digit(*p->cursor)) {
        unsigned d = (unsigned)(*p->cursor - '0');
        if (magnitude > (limit - d) / 10) {
            diagnostic(p, "integer literal exceeds I64 range");
            return NULL;
        }
        magnitude = magnitude * 10 + d;
        ++p->cursor;
    }
    int64_t value;
    if (magnitude > INT64_MAX)
        value = INT64_MIN;
    else
        value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
    return node(p, 0, NULL, NULL, value);
}

static Expr *expression(Parser *p, int minimum, unsigned depth);

static Expr *operand(Parser *p, unsigned depth)
{
    skip_space(p);
    if (depth > MAX_DEPTH) {
        diagnostic(p, "expression is too deeply nested");
        return NULL;
    }
    char c = *p->cursor;
    if (digit(c))
        return integer(p, false);
    if (c == '+' || c == '-') {
        ++p->cursor;
        skip_space(p);
        if (digit(*p->cursor))
            return integer(p, c == '-');
        Expr *right = operand(p, depth + 1);
        return right ? node(p, c, NULL, right, 0) : NULL;
    }
    if (c == '(') {
        ++p->cursor;
        Expr *inner = expression(p, 1, depth + 1);
        if (!inner)
            return NULL;
        if (*p->cursor != ')') {
            diagnostic(p, "expected ')'");
            free_expr(inner);
            return NULL;
        }
        ++p->cursor;
        return inner;
    }
    diagnostic(p, "expected an expression");
    return NULL;
}

static int precedence(char op)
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
    while (left) {
        skip_space(p);
        char op = *p->cursor;
        int level = precedence(op);
        if (level < minimum)
            break;
        ++p->cursor;
        Expr *right = expression(p, level + 1, depth + 1);
        if (!right) {
            free_expr(left);
            return NULL;
        }
        left = node(p, op, left, right, 0);
    }
    return left;
}

static void emit_expr(FILE *out, const Expr *expr)
{
    if (!expr) {
        fputc('0', out);
    } else if (!expr->op) {
        if (expr->value == INT64_MIN)
            fputs("INT64_MIN", out);
        else if (expr->value < 0)
            fprintf(out, "(-INT64_C(%" PRId64 "))", -expr->value);
        else
            fprintf(out, "INT64_C(%" PRId64 ")", expr->value);
    } else {
        fputc('(', out);
        if (expr->left)
            emit_expr(out, expr->left);
        fprintf(out, " %c ", expr->op);
        emit_expr(out, expr->right);
        fputc(')', out);
    }
}

static void emit_program(FILE *out, const Expr *expr, const char *path, size_t line)
{
    fputs("#include <stdint.h>\n#include <limits.h>\n\n#define AT_RESULT ", out);
    emit_expr(out, expr);
    fprintf(out, "\n\nint main(void)\n{\n#line %zu \"", line);
    for (const unsigned char *s = (const unsigned char *)path; *s; ++s) {
        if (*s < ' ' || *s > '~' || *s == '"' || *s == '\\' || *s == '?')
            fprintf(out, "\\%03o", (unsigned)*s);
        else
            fputc(*s, out);
    }
    fputs("\"\n    _Static_assert(AT_RESULT >= INT_MIN && AT_RESULT <= INT_MAX,\n"
          "                   \"entry result must fit a C int\");\n", out);
    fprintf(out, "#line %zu\n    return (int)AT_RESULT;\n}\n", line);
}

bool at_compile(FILE *source, const char *path, FILE *output)
{
    char *line = NULL;
    size_t capacity = 0, line_number = 0, result_line = 1;
    Expr *result = NULL;
    bool success = false;
    ssize_t length;
    while ((length = getline(&line, &capacity, source)) >= 0) {
        ++line_number;
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            line[--length] = '\0';
        Parser p = {path, line_number, line, line};
        const char *nul = memchr(line, '\0', (size_t)length);
        if (nul) {
            p.cursor = nul;
            diagnostic(&p, "unexpected NUL byte");
            goto done;
        }
        skip_space(&p);
        if (*p.cursor == '\0' || *p.cursor == '#')
            continue;
        if (result) {
            diagnostic(&p, "only one top-level expression is supported");
            goto done;
        }
        result = expression(&p, 1, 1);
        if (!result)
            goto done;
        if (*p.cursor != '\0' && *p.cursor != '#') {
            diagnostic(&p, "unexpected text after expression");
            goto done;
        }
        result_line = line_number;
    }
    if (!feof(source) || ferror(source)) {
        perror(path);
        goto done;
    }
    emit_program(output, result, path, result_line);
    success = !ferror(output);
    if (!success)
        perror("at: writing generated C");
done:
    free_expr(result);
    free(line);
    return success;
}
