#include "program.h"

#include <inttypes.h>

static void name(FILE *out, const char *prefix, Token token)
{
    fputs(prefix, out);
    fwrite(token.text, 1, token.length, out);
}

static void function_name(FILE *out, const Function *f) {
    if (f->file->id)
        fprintf(out, "at_file%zu_fn_", f->file->id);
    else
        fputs("at_fn_", out);
    fwrite(f->name.text, 1, f->name.length, out);
}

static void emit_type(FILE *out, const Structure *s)
{
    if (s) {
        fprintf(out, "struct at_s%zu_", s->file->id);
        name(out, "", s->name);
    } else {
        fputs("int64_t", out);
    }
}

static void signature(FILE *out, const Function *f)
{
    fputs("static ", out);
    emit_type(out, f->result.structure);
    fputc(' ', out);
    function_name(out, f);
    fputc('(', out);
    if (!f->parameters)
        fputs("void", out);
    for (Member *p = f->parameters; p; p = p->next) {
        emit_type(out, p->type.structure);
        fputc(' ', out);
        name(out, "at_var_", p->name);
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
    case NAME_REF:
        name(out, "at_var_", expr->token);
        break;
    case ASSIGN:
    case ARITHMETIC:
        fputc('(', out);
        if (expr->operands.left)
            emit_expr(out, expr->operands.left);
        fprintf(out, " %c ", expr->token.kind);
        emit_expr(out, expr->operands.right);
        fputc(')', out);
        break;
    case FIELD:
        emit_expr(out, expr->operands.left);
        name(out, ".at_field_", expr->token);
        break;
    case CONSTRUCT:
        fputc('(', out);
        emit_type(out, expr->type);
        fputs("){", out);
        if (!expr->construct.items)
            fputc('0', out);
        for (Expr *item = expr->construct.items; item; item = item->next_argument) {
            if (item->label.text) {
                name(out, ".at_field_", item->label);
                fputs(" = ", out);
            }
            emit_expr(out, item);
            if (item->next_argument)
                fputs(", ", out);
        }
        fputc('}', out);
        break;
    case CALL:
        function_name(out, expr->call.target);
        fputc('(', out);
        if (expr->call.spread.kind) {
            Expr *source = expr->call.arguments;
            /* emit_inputs has already captured any computed operand. */
            for (Member *field = source->type->fields; field; field = field->next) {
                emit_expr(out, source);
                name(out, ".at_field_", field->name);
                if (field->next)
                    fputs(", ", out);
            }
        } else {
            for (Expr *arg = expr->call.arguments; arg; arg = arg->next_argument) {
                emit_expr(out, arg);
                if (arg->next_argument)
                    fputs(", ", out);
            }
        }
        fputc(')', out);
        break;
    }
}

static void emit_inputs(FILE *out, Expr *expr, size_t *counter);

static void emit_temporary(FILE *out, Expr *expr, size_t *counter, bool capture_names) {
    if (expr->kind == LITERAL || (expr->kind == NAME_REF && !capture_names))
        return;
    emit_inputs(out, expr, counter);
    size_t id = ++*counter;
    fprintf(out, "#line %zu\n    ", expr->token.line);
    emit_type(out, expr->type);
    fprintf(out, " at_tmp_%zu = ", id);
    expr->temporary = 0;
    emit_expr(out, expr);
    fputs(";\n", out);
    expr->temporary = id;
}

/* Evaluate nested operations once in source order before emitting the root. */
static void emit_inputs(FILE *out, Expr *expr, size_t *counter) {
    if (expr->kind == ASSIGN) {
        emit_inputs(out, expr->operands.right, counter);
    } else if (expr->kind == ARITHMETIC) {
        if (expr->operands.left)
            emit_temporary(out, expr->operands.left, counter,
                           expr->operands.right->contains_assignment);
        emit_temporary(out, expr->operands.right, counter, false);
    } else if (expr->kind == FIELD) {
        emit_inputs(out, expr->operands.left, counter);
    } else if (expr->kind == CALL || expr->kind == CONSTRUCT) {
        Expr *first = expr->kind == CALL ? expr->call.arguments : expr->construct.items;
        for (Expr *arg = first; arg; arg = arg->next_argument)
            emit_temporary(out, arg, counter, expr->contains_assignment);
    }
}

/* Leave the final expression for the caller's return or exit-status conversion. */
static Expr *emit_statements(FILE *out, const Body *body, size_t *counter) {
    Expr *result = body_result(body);
    Statement *stop = result ? body->last : NULL;
    for (Statement *s = body->first; s != stop; s = s->next) {
        emit_inputs(out, s->expr, counter);
        if (s->name.text) {
            fprintf(out, "#line %zu\n    %s", s->name.line, s->writable ? "" : "const ");
            emit_type(out, s->expr->type);
            fputc(' ', out);
            name(out, "at_var_", s->name);
            fputs(" = ", out);
        } else {
            fprintf(out, "#line %zu\n    (void)", s->expr->token.line);
        }
        emit_expr(out, s->expr);
        fputs(";\n", out);
    }
    return result;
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

static void emit_function(FILE *out, Function *f) {
    fprintf(out, "\n#line %zu\n", f->name.line);
    signature(out, f);
    fputs("\n{\n", out);
    size_t counter = 0;
    Expr *result = emit_statements(out, &f->body, &counter);
    emit_inputs(out, result, &counter);
    fprintf(out, "#line %zu\n    return ", result->token.line);
    emit_expr(out, result);
    fputs(";\n}\n", out);
}

void emit_program(FILE *out, Program *program) {
    fputs("#include <stdint.h>\n#include <limits.h>\n", out);
    if (program->runtime_exit_check)
        fputs("#include <stdio.h>\n#include <stdlib.h>\n", out);
    fputc('\n', out);
    for (Structure *s = program->layouts; s; s = s->next_layout) {
        source_file(out, s->file->path);
        fprintf(out, "#line %zu\n", s->name.line);
        emit_type(out, s);
        fputs(" {\n", out);
        for (Member *m = s->fields; m; m = m->next) {
            fputs("    ", out);
            emit_type(out, m->type.structure);
            name(out, " at_field_", m->name);
            fputs(";\n", out);
        }
        fputs("};\n", out);
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        source_file(out, file->path);
        for (Function *f = file->functions; f; f = f->next) {
            fprintf(out, "#line %zu\n", f->name.line);
            signature(out, f);
            fputs(";\n", out);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        source_file(out, file->path);
        for (Function *f = file->functions; f; f = f->next)
            emit_function(out, f);
    }

    source_file(out, program->files->path);
    fputs("\nint main(void)\n{\n", out);
    size_t counter = 0;
    Expr *entry = emit_statements(out, &program->entry, &counter);
    if (!entry) {
        fputs("    return 0;\n", out);
    } else if (program->runtime_exit_check) {
        emit_inputs(out, entry, &counter);
        fprintf(out, "#line %zu\n    int64_t result = ", entry->token.line);
        emit_expr(out, entry);
        fputs(";\n    if (result < INT_MIN || result > INT_MAX) {\n"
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
