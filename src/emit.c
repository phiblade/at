#include "program.h"

#include <inttypes.h>

static void name(FILE *out, const char *prefix, Token token)
{
    fputs(prefix, out);
    fwrite(token.text, 1, token.length, out);
}

static void signature(FILE *out, const Function *f)
{
    fputs("static int64_t ", out);
    name(out, "at_fn_", f->name);
    fputc('(', out);
    if (!f->parameters)
        fputs("void", out);
    for (Parameter *p = f->parameters; p; p = p->next) {
        fputs("int64_t ", out);
        name(out, "at_arg_", p->name);
        if (p->next)
            fputs(", ", out);
    }
    fputc(')', out);
}

static void emit_expr(FILE *out, const Expr *expr)
{
    if (expr->temporary) {
        fprintf(out, "at_tmp_%zu", expr->temporary);
        return;
    }
    switch (expr->kind) {
    case LITERAL:
        if (expr->value == INT64_MIN)
            fputs("INT64_MIN", out);
        else if (expr->value < 0)
            fprintf(out, "(-INT64_C(%" PRId64 "))", -expr->value);
        else
            fprintf(out, "INT64_C(%" PRId64 ")", expr->value);
        break;
    case PARAMETER:
        name(out, "at_arg_", expr->token);
        break;
    case ARITHMETIC:
        fputc('(', out);
        if (expr->operands.left)
            emit_expr(out, expr->operands.left);
        fprintf(out, " %c ", expr->token.kind);
        emit_expr(out, expr->operands.right);
        fputc(')', out);
        break;
    case CALL:
        name(out, "at_fn_", expr->token);
        fputc('(', out);
        for (Expr *arg = expr->arguments; arg; arg = arg->next_argument) {
            emit_expr(out, arg);
            if (arg->next_argument)
                fputs(", ", out);
        }
        fputc(')', out);
        break;
    }
}

/* Inner operations get temporaries in source order. The root feeds its caller's statement. */
static void emit_statement(FILE *out, Expr *expr, size_t *counter, const char *prefix)
{
    if (expr->kind == ARITHMETIC) {
        if (expr->operands.left)
            emit_statement(out, expr->operands.left, counter, NULL);
        emit_statement(out, expr->operands.right, counter, NULL);
    } else if (expr->kind == CALL) {
        for (Expr *arg = expr->arguments; arg; arg = arg->next_argument)
            emit_statement(out, arg, counter, NULL);
    } else if (!prefix) {
        return;
    }
    fprintf(out, "#line %zu\n    ", expr->token.line);
    size_t id = 0;
    if (prefix) {
        fputs(prefix, out);
    } else {
        id = ++*counter;
        fprintf(out, "int64_t at_tmp_%zu = ", id);
    }
    emit_expr(out, expr);
    fputs(";\n", out);
    expr->temporary = id;
}

static void source_file(FILE *out, const char *path)
{
    fputs("#line 1 \"", out);
    for (const unsigned char *s = (const unsigned char *)path; *s; ++s) {
        if (*s < ' ' || *s > '~' || *s == '"' || *s == '\\' || *s == '?')
            fprintf(out, "\\%03o", (unsigned)*s);
        else
            fputc(*s, out);
    }
    fputs("\"\n", out);
}

void emit_program(FILE *out, const char *path, Program *program)
{
    fputs("#include <stdint.h>\n#include <limits.h>\n", out);
    if (program->entry_calls_function)
        fputs("#include <stdio.h>\n#include <stdlib.h>\n", out);
    fputc('\n', out);
    source_file(out, path);
    for (Function *f = program->functions; f; f = f->next) {
        fprintf(out, "#line %zu\n", f->name.line);
        signature(out, f);
        fputs(";\n", out);
    }
    for (Function *f = program->functions; f; f = f->next) {
        fprintf(out, "\n#line %zu\n", f->name.line);
        signature(out, f);
        fputs("\n{\n", out);
        size_t counter = 0;
        emit_statement(out, f->body, &counter, "return ");
        fputs("}\n", out);
    }

    Expr *entry = program->entry;
    fputs("\nint main(void)\n{\n", out);
    if (!entry) {
        fputs("    return 0;\n", out);
    } else if (program->entry_calls_function) {
        size_t counter = 0;
        emit_statement(out, entry, &counter, "int64_t result = ");
        fputs("    if (result < INT_MIN || result > INT_MAX) {\n"
              "        fputs(\"at: entry result must fit a C int\\n\", stderr);\n"
              "        return EXIT_FAILURE;\n    }\n", out);
        fprintf(out, "#line %zu\n    return (int)result;\n", entry->token.line);
    } else {
        fprintf(out, "#line %zu\n#define AT_RESULT ", entry->token.line);
        emit_expr(out, entry);
        fprintf(out, "\n#line %zu\n", entry->token.line);
        fputs("    _Static_assert(AT_RESULT >= INT_MIN && AT_RESULT <= INT_MAX,\n"
              "                   \"entry result must fit a C int\");\n", out);
        fprintf(out, "#line %zu\n    return (int)AT_RESULT;\n", entry->token.line);
    }
    fputs("}\n", out);
}
