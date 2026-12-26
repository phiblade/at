#include "program.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static void name(FILE *out, const char *prefix, Token token)
{
    fputs(prefix, out);
    fwrite(token.text, 1, token.length, out);
}

/* A specialization belongs to its use site. Only named, concrete At
   declarations have external linkage across separate translation units. */
static bool linked_function(const Function *f)
{
    return f->file->separate && f->name.kind == TOK_NAME && !f->instance_id && !f->registers_callback &&
           (!is_external(f) || f->interface_decl);
}

static void function_name(FILE *out, const Function *f) {
    if (is_external(f) && !f->interface_decl) {
        /* Parentheses select the actual C function even if its header defines a macro. */
        name(out, "(", f->name);
        fputc(')', out);
        return;
    }
    if (f->instance_id) fprintf(out, "at_inst_%zu_", f->instance_id);
    if (f->name.kind == '(') {
        fprintf(out, "at_lambda_%zu_%td", f->file->id, f->name.text - f->file->text);
        return;
    }
    if (f->file->id)
        fprintf(out, "at_file%zu_fn_", f->file->id);
    else
        fputs("at_fn_", out);
    fwrite(f->name.text, 1, f->name.length, out);
}

static void emit_type(FILE *out, const Type *type)
{
    if (type->slice) type = type->slice_layout;
    if (type->pointee) {
        bool read_only = type->pointer_access == READ_POINTER;
        if (read_only && !type->pointee->pointee)
            fputs("const ", out);
        emit_type(out, type->pointee);
        if (read_only && type->pointee->pointee)
            fputs(" const", out);
        fputs(" *", out);
    } else if (type->native_decl) {
        fprintf(out, "at_native_%zu_", type->native_decl->file->id);
        name(out, "", type->name);
    } else if (type == &void_type) {
        fputs("void", out);
    } else if (type->closure) {
        fprintf(out, "struct at_closure_%zu", type->callable_id);
    } else if (type->call_result) {
        fprintf(out, "at_callable_%zu", type->callable_id);
    } else if (type->element) {
        fprintf(out, "struct at_array_%zu", type->array_id);
    } else if (type->record && type->record->shape_id) {
        fprintf(out, "struct at_shape_%zu", type->record->shape_id);
    } else if (type->record) {
        if (!type->record->native) fprintf(out, "struct at_s%zu_", type->record->file->id);
        name(out, "", type->name);
    } else if (is_table(type)) {
        fputs("struct at_table", out);
    } else if (type->custom_layout) {
        fprintf(out, "struct at_variant_%zu", type->variant_id);
    } else if (type->alternatives) {
        fputs("struct at_value", out);
    } else if (type == &u8_type) {
        fputs("uint8_t", out);
    } else if (type == &rune_type) {
        fputs("uint32_t", out);
    } else if (native_info(type)) {
        fputs(native_info(type)->c_name, out);
    } else {
        fputs(type == &bool_type ? "_Bool" : "int64_t", out);
    }
}

static void variable_name(FILE *out, size_t id, Token token)
{
    if (id)
        fprintf(out, "at_local_%zu_", id);
    else
        fputs("at_var_", out);
    name(out, "", token);
}

static void binding_name(FILE *out, const Statement *s)
{
    if (s->module) {
        fprintf(out, "at_file%zu_var_", s->module->id);
        name(out, "", s->name);
    } else variable_name(out, s->local_id, s->name);
}

static void parameters(FILE *out, Member *first, bool names, Type *result_out, Type *environment, bool variadic)
{
    fputc('(', out);
    if (result_out == &void_type) result_out = NULL;
    if (environment) {
        emit_type(out, environment);
        if (names) fputs(" at_env", out);
        if (first || result_out) fputs(", ", out);
    }
    if (!environment && !first && !result_out)
        fputs("void", out);
    for (Member *p = first; p; p = p->next) {
        emit_type(out, p->type.resolved);
        if (names) {
            fputc(' ', out);
            variable_name(out, 0, p->name);
        }
        if (p->next || result_out)
            fputs(", ", out);
    }
    if (result_out) {
        emit_type(out, result_out);
        fputs(" *at_result", out);
    }
    if (variadic) fputs(", ...", out);
    fputc(')', out);
}

static void callable_result(FILE *out, Type *result, const FailureSpec *errors)
{
    if (errors) fputs("struct at_exception *", out);
    else emit_type(out, result);
}

static void signature(FILE *out, const Function *f)
{
    if (linked_function(f)) {
        if (f->file->imported) fputs("extern ", out);
    } else fputs(is_external(f) ? "extern " : "static ", out);
    callable_result(out, f->result.resolved, f->errors);
    fputc(' ', out);
    function_name(out, f);
    parameters(out, f->parameters, true, f->errors ? f->result.resolved : NULL, f->closure_type, f->c_variadic);
}

static bool array_decays(const Expr *expr)
{
    Type *destination = expr->injection ? expr->injection : expr->expected;
    return expr->type->element && borrows_items(destination);
}

static void emit_expr(FILE *out, const Expr *expr);
static void emit_value(FILE *out, const Expr *expr);
static void emit_type_pattern(FILE *out, const Expr *subject, const Type *pattern);
/* The same test without its own parentheses, for use as a whole condition. */
static void emit_type_test(FILE *out, const Expr *subject, const Type *pattern);

static void payload_name(FILE *out, const Type *type)
{
    unsigned tag = value_tag(type);
    if (tag == RANGE_TEXT) fputs("text", out);
    else if (tag == RANGE_BOOL) fputs("boolean", out);
    else if (tag == TAG_BYTE) fputs("byte", out);
    else if (tag == TAG_RUNE) fputs("rune", out);
    else if (native_info(type)) name(out, "n_", type->name);
    else if (tag == RANGE_INTEGER || tag == TAG_ORDINAL) fputs("number", out);
    else fprintf(out, "member_%u", tag);
}

static void emit_payload(FILE *out, const Type *type)
{
    if (!type->alternatives) {
        fputs(".data.", out);
        payload_name(out, type);
    }
}

static void begin_injection(FILE *out, const Type *to, const Type *member)
{
    fputc('(', out);
    emit_type(out, to);
    fprintf(out, "){.tag = %u, .data.", value_tag(member));
    payload_name(out, member);
    fputs(" = ", out);
}

/* Wrap one already type-checked expression, field, or narrowed match input. */
static const char *begin_conversion(FILE *out, const Type *to, const Type *from)
{
    if (!to || !to->alternatives || to == from)
        return "";
    if (from->alternatives) {
        if (!from->custom_layout && !to->custom_layout)
            return "";
        fprintf(out, "at_convert_%zu_%zu(", from->variant_id, to->variant_id);
        return ")";
    }
    begin_injection(out, to, variant_member(to, from));
    return "}";
}

/* A successful type test preserves the active tag, including when a range
   pattern admits only some of the keys of an ordinal. */
static void emit_narrowed(FILE *out, const Expr *subject, Type *type)
{
    Type *source = subject->type;
    if (!source->alternatives && type->alternatives) {
        begin_injection(out, type, source);
        emit_expr(out, subject);
        fputc('}', out);
    } else {
        const char *end = begin_conversion(out, type, source);
        emit_expr(out, subject);
        if (source->alternatives) emit_payload(out, type);
        fputs(end, out);
    }
}

static void operand_cast(FILE *out, const Expr *operation, const Expr *operand)
{
    bool arithmetic = operation->kind == ARITHMETIC || operation->kind == BITWISE;
    if ((operation->i64_operands || (arithmetic && operation->type == &i64_type)) && native_info(operand->type)) {
        fputs("(int64_t)", out);
    } else if (arithmetic || operation->token.kind == TOK_COMPOUND_ASSIGN) {
        if (unsigned_integer(operation->type))
            fputs("(uintmax_t)", out);
    }
}

static void emit_shift(FILE *out, const Expr *expr, const Expr *left)
{
    const Expr *count = expr->operands.right;
    fputs("((", out);
    emit_type(out, expr->type);
    fputs(")(", out);
    if (*expr->token.text == '<' && !unsigned_integer(expr->type)) {
        if (expr->c_constant) {
            /* Keep literal entry results valid in a C11 static assertion. */
            int64_t n = 0;
            constant_integer(count, &n);
            emit_expr(out, left);
            fputs(" * (INTMAX_C(1) << (", out);
            emit_expr(out, count);
            fputs(n == 63 ? " - 1)) * 2" : "))", out);
        } else {
            fputs("at_signed_shl(", out);
            emit_expr(out, left);
            fputs(", ", out);
            emit_expr(out, count);
            fputc(')', out);
        }
    } else {
        if (unsigned_integer(expr->type)) fputs("(uintmax_t)", out);
        emit_expr(out, left);
        fputs(*expr->token.text == '<' ? " << " : " >> ", out);
        emit_expr(out, count);
    }
    fputs("))", out);
}

static void emit_comparison(FILE *out, const Expr *expr, bool parentheses)
{
    if (parentheses) fputc('(', out);
    if (expr->operands.left) {
        operand_cast(out, expr, expr->operands.left);
        emit_expr(out, expr->operands.left);
    }
    name(out, " ", expr->token);
    fputc(' ', out);
    operand_cast(out, expr, expr->operands.right);
    emit_value(out, expr->operands.right);
    if (parentheses) fputc(')', out);
}

static void emit_condition(FILE *out, const Expr *value)
{
    if (value->kind == COMPARE && !value->operands.left->type->closure &&
        !value->operands.right->type->closure) {
        emit_comparison(out, value, false);
        return;
    }
    if (value->kind == TYPE_TEST) {
        emit_type_test(out, value->operands.left, value->operands.right->type);
        return;
    }
    if (value->type->closure) fputs("((void)(", out);
    emit_expr(out, value);
    if (value->type->closure) fputs("), 1)", out);
}

/* Both permissions share a C structure, which stores a writable pointer. */
static void begin_slice(FILE *out, const Type *type)
{
    fputc('(', out);
    emit_type(out, type);
    fputs("){(", out);
    emit_type(out, type->slice_layout->slice);
    fputc(')', out);
}

static void emit_call(FILE *out, const Expr *expr, size_t result)
{
    Function *target = expr->call.target ? expr->call.target : expr->call.callee->type->closure;
    if (target)
        function_name(out, target);
    else
        emit_expr(out, expr->call.callee);
    fputc('(', out);
    if (target && target->captures) {
        emit_expr(out, expr->call.callee);
        if (expr->call.arguments || result) fputs(", ", out);
    }
    const Member *param = target && target->c_variadic ? target->parameters : NULL;
    for (Expr *arg = expr->call.arguments; arg; arg = arg->next_argument) {
        if (arg->native_callback) fprintf(out, "at_bind_%zu(", arg->native_callback->id);
        /* C has no prototype to convert a variadic number to its At type. */
        if (param) param = param->next;
        else if (target && target->c_variadic && !arg->type->pointee && !arg->type->element) {
            fputc('(', out);
            emit_type(out, arg->type);
            fputc(')', out);
        }
        emit_value(out, arg);
        if (arg->native_callback) fputc(')', out);
        if (arg->next_argument)
            fputs(", ", out);
    }
    if (result) {
        if (expr->call.arguments) fputs(", ", out);
        fprintf(out, "&at_tmp_%zu", result);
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
    case STATIC_DECAY:
        fputc('(', out);
        emit_expr(out, expr->operands.right);
        fputs(".items)", out);
        break;
    case STATIC_VARIANT:
        abort(); /* Emitted as a brace initializer. */
    case SIZE_OF: case ALIGN_OF:
        fputs(expr->kind == ALIGN_OF ? "((int64_t)_Alignof(" : "((int64_t)sizeof(", out);
        emit_type(out, size_operand(expr));
        fputs("))", out);
        break;
    case REALLOCATE:
        abort(); /* emit_inputs stores the allocation in a temporary. */
    case REAL_LITERAL:
        if (expr->value < 0) fputc('-', out);
        name(out, "", expr->token);
        if (single_precision(expr->type))
            fputc('f', out);
        break;
    case WIDE_INTEGER:
    case LITERAL:
        if (expr->type == &rune_type) {
            fprintf(out, "UINT32_C(%" PRId64 ")", expr->value);
            break;
        }
        if (native_info(expr->type))
            fprintf(out, "(%s)", native_info(expr->type)->c_name);
        if (expr->kind == WIDE_INTEGER)
            fprintf(out, "UINT64_C(%" PRIu64 ")", expr->magnitude);
        else
            emit_integer(out, expr->value);
        break;
    case ASSOCIATED:
        emit_member_text(out, expr->entry);
        break;
    case TEXT_LITERAL:
        if (expr->type->element) {
            fputc('(', out);
            emit_type(out, expr->type);
            fputs("){.items = ", out);
        } else {
            fputs("((", out);
            emit_type(out, expr->type);
            fputc(')', out);
        }
        emit_text(out, expr->text.spelling);
        fputc(expr->type->element ? '}' : ')', out);
        break;
    case TABLE_REF:
        fprintf(out, "at_table_%zu", expr->range->id);
        break;
    case TYPE_TEST:
        emit_type_pattern(out, expr->operands.left, expr->operands.right->type);
        break;
    case RETURN: case JUMP: case ASSERT: case RESULT_BLOCK: case RAISE: case TYPE_PATTERN: case TYPE_OF: case PARAMS_OF: case NAME_OF: case FIELDS_OF:
        abort(); /* Patterns and control flow have dedicated emitters. */
    case ITER_VALUE:
        fputs("at_iter.items[at_cursor]", out);
        emit_payload(out, expr->type);
        break;
    case FUNCTION_REF:
        if (expr->function->captures) {
            fputc('(', out);
            emit_type(out, expr->type);
            fputs("){", out);
            for (Capture *c = expr->function->captures; c; c = c->next) {
                if (c->index) fputs(", ", out);
                emit_expr(out, c->source);
            }
            fputc('}', out);
        } else function_name(out, expr->function);
        break;
    case HEADER_VALUE:
        name(out, "(", expr->binding->name);
        fputc(')', out);
        break;
    case NAME_REF:
        if (expr->unrefined)
            emit_narrowed(out, expr->unrefined, expr->type);
        else if (expr->capture)
            fprintf(out, "at_env.at_c%zu", expr->capture->index);
        else if (expr->binding) binding_name(out, expr->binding);
        else variable_name(out, 0, expr->token);
        break;
    case CONDITIONAL:
    case MATCH:
        abort(); /* Its branch result must already be in a temporary. */
    case POINTER_CAST: case NUMERIC_CAST:
        fputs("((", out);
        emit_type(out, expr->type);
        fputs(")", out);
        emit_value(out, expr->operands.right);
        fputc(')', out);
        break;
    case ADDRESS_OF:
        fputs("(&", out);
        emit_expr(out, expr->operands.right);
        fputc(')', out);
        break;
    case LOGICAL_NOT:
        fputs("(!(", out);
        emit_condition(out, expr->operands.right);
        fputs("))", out);
        break;
    case DEREFERENCE:
        fputs("(*", out);
        emit_expr(out, expr->operands.right);
        fputc(')', out);
        break;
    case FILL:
        emit_expr(out, expr->operands.left);
        break;
    case SLICE: {
        int64_t start;
        begin_slice(out, expr->type);
        emit_value(out, expr->operands.left);
        if (!known_integer(expr->operands.right, &start) || start) {
            fputs(" + ", out);
            emit_expr(out, expr->operands.right);
            fputs(", (int64_t)", out);
            emit_expr(out, expr->operands.stop);
            fputs(" - ", out);
            emit_expr(out, expr->operands.right);
        } else {
            fputs(", ", out);
            emit_expr(out, expr->operands.stop);
        }
        fputc('}', out);
        break;
    }
    case ASSIGN:
    case COMPARE:
    case BITWISE:
    case ARITHMETIC:
        if (expr->kind == COMPARE && (expr->operands.left->type->closure || expr->operands.right->type->closure)) {
            if (expr->token.kind == TOK_EQ) fputc('!', out);
            emit_condition(out, expr->operands.left->type->closure ? expr->operands.left : expr->operands.right);
            break;
        }
        if (expr->kind == COMPARE) {
            emit_comparison(out, expr, true);
            break;
        }
        if (shift_operator(expr->token)) {
            emit_shift(out, expr, expr->operands.left);
            break;
        }
        if (expr->kind == BITWISE || (expr->kind == ARITHMETIC && native_info(expr->type))) {
            fputc('(', out);
            emit_type(out, expr->type);
            fputc(')', out);
        }
        fputc('(', out);
        if (expr->operands.left) {
            if (expr->kind != ASSIGN) operand_cast(out, expr, expr->operands.left);
            emit_expr(out, expr->operands.left);
        }
        if (expr->kind == BITWISE && expr->token.kind == '!') fputc('~', out);
        else name(out, " ", expr->token);
        fputc(' ', out);
        operand_cast(out, expr, expr->operands.right);
        emit_value(out, expr->operands.right);
        fputc(')', out);
        break;
    case FIELD:
        emit_expr(out, expr->operands.left);
        name(out, expr->operands.left->type->record->native ? "." : ".at_field_",
             expr->operands.field ? expr->operands.field->name : expr->token);
        break;
    case ITER_ELEMENT:
    case INDEX:
        if (is_table(expr->operands.left->type)) {
            if (expr->kind == ITER_ELEMENT) {
                fputs("at_key", out);
                break;
            }
            if (expr->known_slot) {
                emit_expr(out, expr->operands.left);
                fprintf(out, ".items[%zu]", expr->known_slot - 1);
            } else {
                fputs("at_lookup(", out);
                emit_expr(out, expr->operands.left);
                fputs(", ", out);
                emit_expr(out, expr->operands.right);
                fprintf(out, ", __FILE__, %zu)", expr->token.line);
            }
            emit_payload(out, expr->type);
            break;
        }
        if (expr->kind == ITER_ELEMENT && expr->expected)
            fputc('&', out);
        if (expr->operands.left->type->slice) {
            fputs("at_iter.at_field_items[at_cursor]", out);
            break;
        }
        emit_expr(out, expr->operands.left);
        fputs(expr->operands.left->type->pointee ? "[" : ".items[", out);
        if (expr->kind == ITER_ELEMENT)
            fputs("at_cursor", out);
        else
            emit_expr(out, expr->operands.right);
        fputc(']', out);
        break;
    case ARRAY_LITERAL:
        fputc('(', out);
        emit_type(out, expr->type);
        fputs("){{", out);
        for (Expr *item = expr->array.items; item; item = item->next_argument) {
            emit_value(out, item);
            if (item->next_argument)
                fputs(", ", out);
        }
        fputs("}}", out);
        break;
    case CONSTRUCT:
        fputc('(', out);
        emit_type(out, expr->type);
        fputs("){", out);
        if (!expr->construct.items)
            fputc('0', out);
        for (Expr *item = expr->construct.items; item; item = item->next_argument) {
            if (item->label.text) {
                name(out, expr->type->record->native ? "." : ".at_field_", item->label);
                fputs(" = ", out);
            }
            emit_value(out, item);
            if (item->next_argument)
                fputs(", ", out);
        }
        fputc('}', out);
        break;
    case CALL:
        emit_call(out, expr, 0);
        break;
    }
}

static void emit_as(FILE *out, const Expr *expr, const Type *destination)
{
    Type *source = expr->injection && destination && destination->alternatives ? expr->injection : expr->type;
    const char *end = begin_conversion(out, destination, source);
    const Type *slice = source->slice ? source : destination && destination->slice ? destination : NULL;
    bool view = slice && expr->type->element;
    if (view) begin_slice(out, slice);
    if (expr->array_backing) {
        fprintf(out, "((at_backing_%zu = ", expr->array_backing);
        emit_expr(out, expr);
        fprintf(out, "), at_backing_%zu.items)", expr->array_backing);
    } else {
        emit_expr(out, expr);
        if (expr->type->element && (borrows_items(destination) || borrows_items(source)))
            fputs(".items", out);
    }
    if (view) fprintf(out, ", %" PRId64 "}", expr->type->length);
    fputs(end, out);
}

static void emit_value(FILE *out, const Expr *expr)
{
    emit_as(out, expr, expr->expected);
}

typedef struct {
    size_t id;
    bool used;
} ErrorTarget;

typedef struct {
    Type *type;
    size_t label, value;
    bool used;
} ReturnTarget;

typedef struct {
    size_t label;
    bool used;
} JumpTarget;

/* Destinations of break and continue in the innermost loop. */
typedef struct {
    JumpTarget stop, next;
} LoopTarget;

typedef struct {
    FILE *out;
    ReturnTarget *on_return;
    LoopTarget *on_jump;
    ErrorTarget *on_failure;
    size_t caught_exception;
    bool fallible, entry, exceptions, separate, testing;
    size_t counter;
    unsigned indent;
} Writer;

static void indent_line(Writer *w)
{
    for (unsigned i = 0; i < w->indent; ++i)
        fputs("    ", w->out);
}

static void statement_line(Writer *w, Token token)
{
    fprintf(w->out, "#line %zu\n", token.line);
    indent_line(w);
}

static void emit_inputs(Writer *w, Expr *expr);
static Expr *emit_statements(Writer *w, const Body *body, bool use_result);

static void emit_temporary(Writer *w, Expr *expr, bool capture_names)
{
    if (expr->kind == LITERAL || expr->kind == WIDE_INTEGER || expr->kind == REAL_LITERAL ||
        (expr->kind == FUNCTION_REF && !expr->function->captures) ||
        (expr->kind == NAME_REF && (!capture_names || !expr->writable)) ||
        (expr->kind == FIELD && expr->operands.left->type->slice && expr->operands.left->kind == NAME_REF &&
         !expr->operands.left->temporary && (!capture_names || !expr->operands.left->writable)))
        return;
    expr->temporary = 0;
    emit_inputs(w, expr);
    if (expr->temporary)
        return;
    size_t id = ++w->counter;
    statement_line(w, expr->token);
    emit_type(w->out, expr->type);
    fprintf(w->out, " at_tmp_%zu = ", id);
    emit_expr(w->out, expr);
    fputs(";\n", w->out);
    expr->temporary = id;
}

static void emit_body_result(Writer *w, const Body *arm, const Expr *choice)
{
    size_t result = choice->temporary;
    Expr *value = emit_statements(w, arm, result != 0);
    if (value) {
        emit_inputs(w, value);
        if (transfers_control(value) || value->type == &never_type) return;
        statement_line(w, value->token);
        fprintf(w->out, "at_tmp_%zu = ", result);
        if (choice->type->alternatives || choice->type->slice)
            emit_as(w->out, value, choice->type);
        else
            emit_expr(w->out, value);
        fputs(";\n", w->out);
    }
}

static void jump_to(Writer *w, JumpTarget *target)
{
    target->used = true;
    fprintf(w->out, "goto at_jump_%zu;\n", target->label);
}

static LoopTarget loop_target(Writer *w)
{
    LoopTarget target = {.stop.label = ++w->counter};
    target.next.label = ++w->counter;
    return target;
}

static void emit_arm(Writer *w, const Body *arm, const Expr *choice)
{
    ++w->indent;
    emit_body_result(w, arm, choice);
    --w->indent;
    indent_line(w);
    fputc('}', w->out);
}

static void emit_type_pattern(FILE *out, const Expr *subject, const Type *pattern)
{
    fputc('(', out);
    emit_type_test(out, subject, pattern);
    fputc(')', out);
}

static void emit_type_test(FILE *out, const Expr *subject, const Type *pattern)
{
    bool tagged = subject->type->alternatives != NULL;
    if (pattern->alternatives) {
        bool first = true;
        for (Alternative *a = pattern->alternatives; a; a = a->next) {
            if (!type_pattern_overlaps(a->type, subject->type)) continue;
            if (!first) fputs(" || ", out);
            emit_type_pattern(out, subject, a->type);
            first = false;
        }
    } else {
        if (tagged) {
            emit_expr(out, subject);
            fprintf(out, ".tag == %u", value_tag(pattern));
            if (pattern->keys) fputs(" && ", out);
        }
        if (pattern->keys) {
            fprintf(out, "at_slot(at_table_%zu, ", pattern->keys->id);
            emit_expr(out, subject);
            if (tagged) emit_payload(out, pattern);
            fputs(") != UINT64_MAX", out);
        } else if (!tagged) {
            fputs("(void)(", out);
            emit_expr(out, subject);
            fputs("), 1", out);
        }
    }
}

static void emit_pattern(FILE *out, const Expr *subject, const Expr *label)
{
    if (label->kind == TYPE_PATTERN) {
        emit_type_pattern(out, subject, label->type);
        return;
    }
    fputc('(', out);
    if (subject->type->alternatives) {
        emit_expr(out, subject);
        fprintf(out, ".tag == %u && ", value_tag(label->type));
    }
    emit_expr(out, subject);
    if (subject->type->alternatives) emit_payload(out, label->type);
    fputs(" == ", out);
    emit_expr(out, label);
    fputc(')', out);
}

static void emit_match(Writer *w, Expr *expr)
{
    FILE *out = w->out;
    Match *match = expr->match;
    emit_temporary(w, match->subject, true);
    if (!expr->discarded && expr->type != &void_type) {
        expr->temporary = ++w->counter;
        statement_line(w, expr->token);
        emit_type(out, expr->type);
        fprintf(out, " at_tmp_%zu;\n", expr->temporary);
    }
    statement_line(w, expr->token);
    fputs("do {\n", out);
    ++w->indent;
    for (MatchArm *arm = match->arms; arm; arm = arm->next) {
        statement_line(w, arm->token);
        if (arm->labels) {
            bool single = !arm->labels->next_argument;
            fputs(single ? "if " : "if (", out);
            for (Expr *label = arm->labels; label; label = label->next_argument) {
                emit_pattern(out, match->subject, label);
                if (label->next_argument)
                    fputs(" || ", out);
            }
            if (!single) fputc(')', out);
            fputc(' ', out);
        }
        fputs("{\n", out);
        ++w->indent;
        if (arm->guard) {
            emit_inputs(w, arm->guard);
            statement_line(w, arm->guard->token);
            fputs("if (", out);
            emit_condition(out, arm->guard);
            fputs(") {\n", out);
            ++w->indent;
        }
        if (arm->parameter && arm->parameter->used) {
            Statement *param = arm->parameter;
            indent_line(w);
            emit_type(out, param->type.resolved ? param->type.resolved : match->subject->type);
            fputs(" const ", out);
            variable_name(out, param->local_id, param->name);
            fputs(" = ", out);
            Type *input = arm->input_type ? arm->input_type : match->subject->type;
            const char *end = begin_conversion(out, param->type.resolved, input);
            emit_narrowed(out, match->subject, input);
            fputs(end, out);
            fputs(";\n", out);
        }
        emit_body_result(w, &arm->body, expr);
        indent_line(w);
        fputs("break;\n", out);
        if (arm->guard) {
            --w->indent;
            indent_line(w);
            fputs("}\n", out);
        }
        --w->indent;
        indent_line(w);
        fputs("}\n", out);
    }
    --w->indent;
    indent_line(w);
    fputs("} while (0);\n", out);
}

static void emit_conditional(Writer *w, Expr *expr)
{
    Conditional *branch = expr->branch;
    FILE *out = w->out;
    bool keep_left = retains_condition(expr) && !expr->discarded;
    bool tagged_left = keep_left && expr->type->alternatives;
    emit_statements(w, &branch->binding, false);
    if (tagged_left)
        emit_temporary(w, branch->condition, true);
    else
        emit_inputs(w, branch->condition);
    if (!expr->discarded && expr->type != &void_type) {
        expr->temporary = ++w->counter;
        statement_line(w, expr->token);
        emit_type(out, expr->type);
        fprintf(out, " at_tmp_%zu", expr->temporary);
        if (keep_left) {
            fputs(" = ", out);
            if (tagged_left) emit_as(out, branch->condition, expr->type);
            else emit_expr(out, branch->condition);
        }
        fputs(";\n", out);
    }
    bool negated = expr->token.kind == TOK_OR;
    statement_line(w, expr->token);
    fputs(negated ? "if (!(" : "if (", out);
    if (keep_left && !tagged_left && expr->type->closure)
        fputc('1', out);
    else if (keep_left && !tagged_left)
        fprintf(out, "at_tmp_%zu", expr->temporary);
    else
        emit_condition(out, branch->condition);
    fputs(negated ? ")) {\n" : ") {\n", out);
    emit_arm(w, &branch->yes, expr);
    if (branch->no.first) {
        fputs(" else {\n", out);
        emit_arm(w, &branch->no, expr);
    }
    fputc('\n', out);
}

/* The RHS may call a function that writes through an alias of the target. */
static void emit_compound_store(Writer *w, Expr *expr)
{
    FILE *out = w->out;
    size_t id = ++w->counter;
    statement_line(w, expr->token);
    emit_type(out, expr->type);
    fprintf(out, " *const at_dest_%zu = &(", id);
    emit_expr(out, expr->operands.left);
    fputs(");\n", out);
    indent_line(w);
    emit_type(out, expr->type);
    fprintf(out, " at_tmp_%zu = *at_dest_%zu;\n", id, id);
    emit_inputs(w, expr->operands.right);
    statement_line(w, expr->token);
    fprintf(out, "at_tmp_%zu ", id);
    if (shift_operator(expr->token)) {
        fputs("= ", out);
        emit_shift(out, expr, &(Expr){.temporary = id});
    } else {
        name(out, "", expr->token);
        fputc(' ', out);
        operand_cast(out, expr, expr->operands.right);
        emit_expr(out, expr->operands.right);
    }
    fputs(";\n", out);
    indent_line(w);
    fprintf(out, "*at_dest_%zu = at_tmp_%zu;\n", id, id);
    expr->temporary = id;
}

static bool may_write(const Expr *expr)
{
    return expr->contains_assignment || expr->contains_call;
}

static void reserve_array_backing(Writer *w, Expr *expr)
{
    Expr *base = storage_base(expr);
    if (expr->array_backing || base->kind == NAME_REF || base->kind == DEREFERENCE || base->kind == INDEX)
        return;
    expr->array_backing = ++w->counter;
    statement_line(w, expr->token);
    emit_type(w->out, expr->type);
    fprintf(w->out, " at_backing_%zu;\n", expr->array_backing);
}

/* A computed array borrowed by a result must outlive the generated C arm.
   Reserve its storage outside the entire choice, but initialize only the taken arm. */
static void reserve_branch_arrays(Writer *w, Expr *expr)
{
    if (!expr) return;
    if (array_decays(expr)) {
        reserve_array_backing(w, expr);
    } else if (expr->kind == POINTER_CAST) {
        reserve_branch_arrays(w, expr->operands.right);
    } else if (expr->kind == SLICE) {
        reserve_branch_arrays(w, expr->operands.left);
    } else if (expr->type->alternatives || borrows_items(expr->type)) {
        if (expr->kind == CONDITIONAL) {
            reserve_branch_arrays(w, body_result(&expr->branch->yes));
            reserve_branch_arrays(w, body_result(&expr->branch->no));
        } else if (expr->kind == MATCH) {
            for (MatchArm *arm = expr->match->arms; arm; arm = arm->next)
                reserve_branch_arrays(w, body_result(&arm->body));
        }
    }
}

/* A fill can occur in a narrower C block than the binding which borrows
   the computed array. Keep its backing in the declaring block. */
static void reserve_deferred_arrays(Writer *w, Expr *expr)
{
    if (expr->kind == CONSTRUCT || expr->kind == ARRAY_LITERAL) {
        Expr *item = expr->kind == CONSTRUCT ? expr->construct.items : expr->array.items;
        for (; item; item = item->next_argument) reserve_deferred_arrays(w, item);
    }
    reserve_branch_arrays(w, expr);
}

/* Preserve the storage of a field or array, but snapshot an address if later
   side effects (including a write through a pointer-to-pointer) can redirect it. */
static void emit_access_inputs(Writer *w, Expr *expr, bool before_write)
{
    while (expr->kind == FIELD)
        expr = expr->operands.left;
    if (expr->kind == DEREFERENCE) {
        emit_temporary(w, expr->operands.right, before_write);
    } else if (expr->kind == INDEX) {
        Expr *base = expr->operands.left;
        bool capture = before_write || may_write(expr->operands.right);
        if (base->type->element)
            emit_access_inputs(w, base, capture);
        else
            emit_temporary(w, base, capture);
        emit_temporary(w, expr->operands.right, true);
    } else {
        emit_temporary(w, expr, false);
    }
}

static void emit_argument_inputs(Writer *w, Expr *expr)
{
    Expr *first;
    if (expr->kind == CALL)
        first = expr->call.arguments;
    else if (expr->kind == CONSTRUCT)
        first = expr->construct.items;
    else
        first = expr->array.items;
    if (expr->kind == CALL && expr->call.spread_source) {
        Expr *source = expr->call.spread_source;
        if (!expr->call.target || expr->call.target->captures)
            emit_temporary(w, expr->call.callee, may_write(source));
        emit_access_inputs(w, source, false);
        return;
    }
    Expr *last_write = NULL;
    for (Expr *arg = first; arg; arg = arg->next_argument)
        if (may_write(arg))
            last_write = arg;
    if (expr->kind == CALL && (!expr->call.target || expr->call.target->captures))
        emit_temporary(w, expr->call.callee, last_write != NULL);
    for (Expr *arg = first; arg; arg = arg->next_argument) {
        if (arg == last_write)
            last_write = NULL;
        /* A format string stays literal, so the C compiler can check it. */
        if (expr->kind == CALL && expr->call.target && expr->call.target->c_variadic &&
            arg->kind == TEXT_LITERAL && !arg->type->element)
            continue;
        if (array_decays(arg))
            emit_access_inputs(w, arg, last_write != NULL);
        else
            emit_temporary(w, arg, last_write != NULL);
    }
}

/* A destination is always in this C function. Crossing a function boundary
   transfers the same node to the caller through an ordinary C return. */
static void forward_failure(Writer *w, size_t error)
{
    FILE *out = w->out;
    if (w->on_failure) {
        w->on_failure->used = true;
        fprintf(out, "{ at_err_%zu = at_err_%zu; goto at_fail_%zu; }\n",
                w->on_failure->id, error, w->on_failure->id);
    } else if (w->fallible) {
        fprintf(out, "return at_err_%zu;\n", error);
    } else if (w->entry) {
        fprintf(out, "return at_uncaught(at_err_%zu);\n", error);
    } else {
        fputs("abort();\n", out); /* An exhaustive handler covers the declared contract. */
    }
}

static ErrorTarget error_target(Writer *w)
{
    ErrorTarget target = {.id = ++w->counter};
    indent_line(w);
    fprintf(w->out, "struct at_exception *at_err_%zu = NULL;\n", target.id);
    return target;
}

static void landing(FILE *out, ErrorTarget target)
{
    if (target.used) fprintf(out, "at_fail_%zu: ;\n", target.id);
}

static void emit_raise(Writer *w, Expr *expr)
{
    Expr *payload = expr->raised.payload;
    emit_temporary(w, payload, true);
    size_t id = ++w->counter;
    statement_line(w, expr->token);
    fprintf(w->out, "struct at_exception *at_err_%zu = at_raise(%u, %d, \"",
            id, payload->type->tag, expr->token.kind == TOK_PANIC);
    name(w->out, "", payload->type->name);
    fputs("\", __FILE__, __LINE__", w->out);
    if (w->separate) {
        fputs(", sizeof(", w->out);
        emit_type(w->out, payload->type);
        fputc(')', w->out);
    }
    fputs(");\n", w->out);
    indent_line(w);
    if (w->separate) {
        fputs("*(", w->out);
        emit_type(w->out, payload->type);
        fprintf(w->out, " *)at_err_%zu->data = ", id);
    } else fprintf(w->out, "at_err_%zu->data.e%u = ", id, payload->type->tag);
    emit_expr(w->out, payload);
    fputs(";\n", w->out);
    indent_line(w);
    if (expr->raised.wrapper) {
        fprintf(w->out, "at_err_%zu->cause = at_err_%zu;\n", id, w->caught_exception);
        indent_line(w);
    }
    forward_failure(w, id);
}

static void emit_fallible_call(Writer *w, Expr *expr)
{
    FILE *out = w->out;
    Match *handlers = expr->call.handlers;
    size_t result = 0;
    if (expr->type != &void_type) {
        result = ++w->counter;
        statement_line(w, expr->token);
        emit_type(out, expr->type);
        fprintf(out, " at_tmp_%zu;\n", result);
    }
    ErrorTarget *outer = w->on_failure;
    ErrorTarget caught;
    if (handlers) {
        caught = error_target(w);
        w->on_failure = &caught;
    }
    emit_argument_inputs(w, expr);
    size_t err = ++w->counter;
    statement_line(w, expr->token);
    fprintf(out, "struct at_exception *at_err_%zu = ", err);
    emit_call(out, expr, result);
    fputs(";\n", out);
    indent_line(w);
    fprintf(out, "if (at_err_%zu) ", err);
    forward_failure(w, err);
    expr->temporary = result;
    if (!handlers) return;

    w->on_failure = outer;
    indent_line(w);
    fprintf(out, "goto at_done_%zu;\n", caught.id);
    landing(out, caught);
    if (expr->call.argument_panic_bypasses_handlers) {
        indent_line(w);
        fprintf(out, "if (at_err_%zu->panic) ", caught.id);
        forward_failure(w, caught.id);
    }
    indent_line(w);
    fprintf(out, "switch (at_err_%zu->tag) {\n", caught.id);
    bool wildcard = false;
    for (MatchArm *arm = handlers->arms; arm; arm = arm->next) {
        statement_line(w, arm->token);
        if (arm->labels) {
            for (Alternative *a = arm->caught_types; a; a = a->next)
                fprintf(out, "case %u: ", a->type->tag);
            fputs("{\n", out);
        } else {
            fputs("default: {\n", out);
            wildcard = true;
        }
        ++w->indent;
        if (arm->parameter && arm->parameter->used) {
            indent_line(w);
            emit_type(out, arm->input_type);
            fputc(' ', out);
            variable_name(out, arm->parameter->local_id, arm->parameter->name);
            fputs(" = ", out);
            for (Alternative *a = arm->caught_types; a; a = a->next) {
                Type *type = a->type;
                if (a->next)
                    fprintf(out, "at_err_%zu->tag == %u ? ", caught.id, type->tag);
                const char *end = begin_conversion(out, arm->input_type, type);
                if (w->separate) {
                    fputs("*(", out);
                    emit_type(out, type);
                    fprintf(out, " *)at_err_%zu->data%s", caught.id, end);
                } else fprintf(out, "at_err_%zu->data.e%u%s", caught.id, type->tag, end);
                if (a->next) fputs(" : ", out);
            }
            fputs(";\n", out);
        }
        size_t outer_caught = w->caught_exception;
        w->caught_exception = caught.id;
        ReturnTarget *dest = w->on_return;
        ReturnTarget leaving = {0};
        if (dest && expr->contains_return) {
            leaving = *dest;
            leaving.label = ++w->counter;
            leaving.used = false;
            w->on_return = &leaving;
        }
        LoopTarget *loop = w->on_jump;
        LoopTarget jumping = {0};
        if (loop && expr->contains_jump) {
            jumping = loop_target(w);
            w->on_jump = &jumping;
        }
        Expr *value = emit_statements(w, &arm->body, !expr->discarded);
        if (value) {
            emit_inputs(w, value);
            if (!transfers_control(value) && value->type != &never_type) {
                statement_line(w, value->token);
                fprintf(out, "at_tmp_%zu = ", result);
                emit_value(out, value);
                fputs(";\n", out);
            }
        }
        w->caught_exception = outer_caught;
        w->on_return = dest;
        w->on_jump = loop;
        Expr *outcome = body_result(&arm->body);
        if (!outcome || outcome->kind != RAISE || !outcome->raised.wrapper) {
            indent_line(w);
            fprintf(out, "at_release(at_err_%zu);\n", caught.id);
        }
        indent_line(w);
        fputs("break;\n", out);
        if (leaving.used) {
            dest->used = true;
            fprintf(out, "at_return_%zu: at_release(at_err_%zu); goto at_return_%zu;\n",
                    leaving.label, caught.id, dest->label);
        }
        for (int next = 0; next < 2; ++next) {
            JumpTarget *from = next ? &jumping.next : &jumping.stop;
            if (!from->used) continue;
            fprintf(out, "at_jump_%zu: at_release(at_err_%zu); ", from->label, caught.id);
            jump_to(w, next ? &loop->next : &loop->stop);
        }
        --w->indent;
        indent_line(w);
        fputs("}\n", out);
    }
    if (!wildcard) {
        indent_line(w);
        fputs("default: ", out);
        forward_failure(w, caught.id);
    }
    indent_line(w);
    fprintf(out, "}\nat_done_%zu: ;\n", caught.id);
}

static ReturnTarget return_target(Writer *w, Type *type, bool keep)
{
    ReturnTarget target = {.type = type, .label = ++w->counter};
    if (keep && type != &void_type) {
        target.value = ++w->counter;
        indent_line(w);
        emit_type(w->out, type);
        fprintf(w->out, " at_tmp_%zu;\n", target.value);
    }
    return target;
}

static void jump_to_return(Writer *w)
{
    w->on_return->used = true;
    fprintf(w->out, "goto at_return_%zu;\n", w->on_return->label);
}

/* Capture the successful value before any cleanup can change its source. */
static void store_return_value(Writer *w, Expr *value)
{
    if (value->token.kind == TOK_RETURN && value->kind == LITERAL) return;
    emit_inputs(w, value);
    if (transfers_control(value) || value->type == &never_type) return;
    statement_line(w, value->token);
    if (w->on_return->value)
        fprintf(w->out, "at_tmp_%zu = ", w->on_return->value);
    else
        fputs("(void)", w->out);
    emit_as(w->out, value, w->on_return->type);
    fputs(";\n", w->out);
}

static void emit_result_block(Writer *w, Expr *expr)
{
    ReturnTarget *outer = w->on_return;
    ReturnTarget target = return_target(w, expr->type, !expr->discarded);
    w->on_return = &target;
    ReturnBlock *block = expr->result_block;
    Expr *tail = emit_statements(w, &block->body, expr->type != &void_type && !block->sites);
    if (tail) store_return_value(w, tail);
    if (target.used) fprintf(w->out, "at_return_%zu: ;\n", target.label);
    expr->temporary = target.value;
    w->on_return = outer;
}

/* Ordinary completion and a pending exception both enter cleanup here.
   A return adds one more incoming edge, carrying its saved result. Break
   and continue each add another. */
static void returning_edge(Writer *w, ReturnTarget *target, LoopTarget *jumps, size_t flag)
{
    if (jumps->stop.used || jumps->next.used) {
        fprintf(w->out, "goto at_landed_%zu;\n", target->label);
        if (jumps->stop.used)
            fprintf(w->out, "at_jump_%zu: at_leaving_%zu = 2; goto at_landed_%zu;\n",
                    jumps->stop.label, flag, target->label);
        if (jumps->next.used)
            fprintf(w->out, "at_jump_%zu: at_leaving_%zu = 3;\n", jumps->next.label, flag);
        fprintf(w->out, "at_landed_%zu: ;\n", target->label);
    }
    if (target->used)
        fprintf(w->out, "goto at_next_%zu;\nat_return_%zu: at_leaving_%zu = 1;\nat_next_%zu: ;\n",
                target->label, target->label, flag, target->label);
}

/* A failure in the protected expression converges with success before cleanup.
   Cleanup has its own destination so a second failure can be attached. */
static void emit_protected(Writer *w, Expr *expr, Body *cleanup)
{
    ErrorTarget *outer = w->on_failure;
    ReturnTarget *dest = w->on_return;
    bool clean = cleanup && cleanup->first;
    LoopTarget *loop = w->on_jump;
    bool returns = clean && dest && expr->contains_return;
    bool jumps = clean && loop && expr->contains_jump;
    bool unwind = returns || jumps;
    ReturnTarget leaving = {0};
    LoopTarget jumping = {0};
    if (unwind) {
        if (returns) leaving = return_target(w, dest->type, dest->value != 0);
        else leaving.label = ++w->counter;
        fprintf(w->out, "int at_leaving_%zu = 0;\n", leaving.label);
        if (returns) w->on_return = &leaving;
        if (jumps) {
            jumping = loop_target(w);
            w->on_jump = &jumping;
        }
    }
    ErrorTarget pending = {0};
    if (clean && w->exceptions) {
        pending = error_target(w);
        w->on_failure = &pending;
    }
    if (expr->kind == MATCH) emit_match(w, expr);
    else emit_fallible_call(w, expr);
    w->on_failure = outer;
    if (!clean) return;

    landing(w->out, pending);
    if (pending.id && !pending.used) fprintf(w->out, "(void)at_err_%zu;\n", pending.id);
    ReturnTarget done = leaving;
    LoopTarget jumped = {0};
    if (unwind) {
        returning_edge(w, &leaving, &jumping, leaving.label);
        done.label = ++w->counter;
        done.used = false;
        if (returns) w->on_return = &done;
        if (jumps) {
            jumped = loop_target(w);
            w->on_jump = &jumped;
        }
    }
    ErrorTarget secondary = {0};
    if (pending.used) {
        secondary = error_target(w);
        w->on_failure = &secondary;
    }
    emit_statements(w, cleanup, false);
    w->on_failure = outer;
    w->on_return = dest;
    w->on_jump = loop;
    if (unwind) returning_edge(w, &done, &jumped, leaving.label);
    if (pending.used) {
        landing(w->out, secondary);
        indent_line(w);
        fprintf(w->out, "if (at_err_%zu) at_attach(&at_err_%zu, at_err_%zu);\n",
                secondary.id, pending.id, secondary.id);
        indent_line(w);
        fprintf(w->out, "if (at_err_%zu) ", pending.id);
        forward_failure(w, pending.id);
    }
    for (int next = 0; next < 2; ++next) {
        if (!(next ? jumping.next.used || jumped.next.used : jumping.stop.used || jumped.stop.used)) continue;
        fprintf(w->out, "if (at_leaving_%zu == %d) ", leaving.label, 2 + next);
        jump_to(w, next ? &loop->next : &loop->stop);
    }
    if (returns) {
        fprintf(w->out, "if (at_leaving_%zu) { ", leaving.label);
        if (dest->value) fprintf(w->out, "at_tmp_%zu = at_tmp_%zu; ", dest->value, leaving.value);
        jump_to_return(w);
        fputs("}\n", w->out);
    }
}

static void emit_initialization(Writer *w, Statement *slot, Expr *value)
{
    emit_inputs(w, value);
    statement_line(w, value->token);
    variable_name(w->out, slot->local_id, slot->name);
    fputs(" = ", w->out);
    emit_value(w->out, value);
    fputs(";\n", w->out);
}

/* Evaluate nested operations once in source order before emitting the root.
   Conditional arms emit their own inputs inside their respective C blocks. */
static void emit_inputs(Writer *w, Expr *expr) {
    if (expr->kind == REALLOCATE) {
        Expr *count = expr->memory.count;
        Expr *operand = expr->memory.operand;
        emit_temporary(w, operand, true);
        emit_temporary(w, count, true);
        size_t id = ++w->counter;
        statement_line(w, expr->token);
        emit_type(w->out, expr->type);
        fprintf(w->out, " at_tmp_%zu = at_realloc((void *)(", id);
        emit_expr(w->out, operand);
        fputs("), ", w->out);
        if (!unsigned_integer(count->type)) {
            emit_expr(w->out, count);
            fputs(" > 0 ? ", w->out);
        }
        fputs("(uintmax_t)(", w->out);
        emit_expr(w->out, count);
        fputs(unsigned_integer(count->type) ? ")" : ") : 0", w->out);
        fprintf(w->out, ", sizeof(*at_tmp_%zu));\n", id);
        expr->temporary = id;
    } else if (expr->kind == RESULT_BLOCK) {
        emit_result_block(w, expr);
    } else if (expr->kind == RETURN) {
        store_return_value(w, expr->returned.value);
        indent_line(w);
        jump_to_return(w);
    } else if (expr->kind == JUMP) {
        statement_line(w, expr->token);
        jump_to(w, expr->token.kind == TOK_BREAK ? &w->on_jump->stop : &w->on_jump->next);
    } else if (expr->kind == RAISE) {
        emit_raise(w, expr);
    } else if (expr->kind == CALL && expr->call.failure_suffix) {
        emit_protected(w, expr, expr->call.handlers ? &expr->call.handlers->cleanup : NULL);
    } else if (expr->kind == MATCH) {
        reserve_branch_arrays(w, expr);
        emit_protected(w, expr, &expr->match->cleanup);
    } else if (expr->kind == CONDITIONAL) {
        reserve_branch_arrays(w, expr);
        emit_conditional(w, expr);
    } else if (expr->kind == TYPE_TEST) {
        Expr *subject = expr->operands.left;
        Type *pattern = expr->operands.right->type;
        if (pattern->alternatives || (subject->type->alternatives && pattern->keys))
            emit_temporary(w, subject, false);
        else
            emit_inputs(w, subject);
    } else if (expr->kind == FILL) {
        emit_initialization(w, expr->operands.left->binding, expr->operands.right);
        for (Initialization *i = expr->operands.ready; i; i = i->next)
            emit_initialization(w, i->target, i->target->expr);
    } else if (expr->kind == ASSIGN) {
        emit_access_inputs(w, expr->operands.left, may_write(expr->operands.right));
        if (shift_operator(expr->token) || (expr->token.kind == TOK_COMPOUND_ASSIGN && expr->operands.right->contains_call))
            emit_compound_store(w, expr);
        else
            emit_inputs(w, expr->operands.right);
    } else if (expr->kind == ARITHMETIC || expr->kind == BITWISE || expr->kind == COMPARE || expr->kind == LOGICAL_NOT) {
        if (expr->operands.left)
            emit_temporary(w, expr->operands.left, may_write(expr->operands.right));
        emit_temporary(w, expr->operands.right, false);
    } else if (expr->kind == NUMERIC_CAST || expr->kind == POINTER_CAST) {
        emit_inputs(w, expr->operands.right);
    } else if (expr->kind == ADDRESS_OF) {
        /* Prepare indices in place so the address refers to the original object. */
        emit_inputs(w, expr->operands.right);
    } else if (expr->kind == SLICE) {
        Expr *source = expr->operands.left, *start = expr->operands.right, *stop = expr->operands.stop;
        bool capture = may_write(start) || may_write(stop);
        if (source->kind == FIELD && stop->kind == FIELD && source->operands.left == stop->operands.left) {
            /* An open end reads the pointer and count from one evaluation. */
            emit_temporary(w, source->operands.left, may_write(start));
            emit_temporary(w, start, false);
            return;
        }
        if (source->type->element) emit_access_inputs(w, source, capture);
        else emit_temporary(w, source, capture);
        emit_temporary(w, start, may_write(stop));
        emit_temporary(w, stop, false);
    } else if (expr->kind == FIELD || expr->kind == INDEX || expr->kind == DEREFERENCE) {
        emit_access_inputs(w, expr, false);
    } else if (expr->kind == CALL || expr->kind == CONSTRUCT || expr->kind == ARRAY_LITERAL) {
        emit_argument_inputs(w, expr);
    }
}

static void emit_range_input(Writer *w, const char *declaration, Expr *expr)
{
    emit_inputs(w, expr);
    statement_line(w, expr->token);
    fputs(declaration, w->out);
    emit_expr(w->out, expr);
    fputs(";\n", w->out);
}

static void emit_range_header(Writer *w, const Loop *loop)
{
    const ForLoop *range = loop->iteration;
    FILE *out = w->out;
    emit_range_input(w, "int64_t at_cursor = ", range->variable.expr);
    emit_range_input(w, "const int64_t at_stop = ", range->stop);
    emit_range_input(w, "const int64_t at_step = ", range->step);
    if (range->runtime_step_check) {
        statement_line(w, range->step->token);
        fputs("if (at_step == 0) at_zero_step(__FILE__, __LINE__);\n", out);
    }
    statement_line(w, loop->keyword);
    fputs("while (at_step > 0 ? at_cursor < at_stop : at_cursor > at_stop) {\n", out);
}

static void emit_range_advance(Writer *w, Token keyword)
{
    FILE *out = w->out;
    statement_line(w, keyword);
    /* An unrepresentable successor has already passed any possible stop. */
    fputs("if ((at_cursor > 0 && at_step > INT64_MAX - at_cursor) ||\n", out);
    indent_line(w);
    fputs("    (at_cursor < 0 && at_step < INT64_MIN - at_cursor)) break;\n", out);
    indent_line(w);
    fputs("at_cursor += at_step;\n", out);
}

/* Emit a loop body and the point where 'continue' rejoins it. A do loop
   returns its trailing condition, which still runs after a continue. */
static Expr *emit_loop_body(Writer *w, const Body *body, LoopTarget *target, bool use_result)
{
    LoopTarget *outer = w->on_jump;
    w->on_jump = target;
    Expr *result = emit_statements(w, body, use_result);
    w->on_jump = outer;
    if (target->next.used) fprintf(w->out, "at_jump_%zu: ;\n", target->next.label);
    return result;
}

static void emit_for(Writer *w, const Loop *loop, LoopTarget *target)
{
    const ForLoop *iteration = loop->iteration;
    const Statement *variable = &iteration->variable;
    FILE *out = w->out;
    bool table = !iteration->stop && is_table(variable->expr->operands.left->type);
    statement_line(w, loop->keyword);
    fputs("{\n", out);
    ++w->indent;
    if (iteration->stop) {
        emit_range_header(w, loop);
    } else if (table) {
        Expr *source = variable->expr->operands.left;
        emit_inputs(w, source);
        statement_line(w, loop->keyword);
        fputs("struct at_table at_iter = ", out);
        emit_expr(out, source);
        fputs(";\n", out);
        if (variable->used) {
            indent_line(w);
            fputs("int64_t at_key = at_iter.start;\n", out);
        }
        indent_line(w);
        fputs("for (uint64_t at_cursor = 0; at_cursor < at_iter.count; ++at_cursor) {\n", out);
    } else if (variable->expr->operands.left->type->slice) {
        Expr *source = variable->expr->operands.left;
        emit_inputs(w, source);
        statement_line(w, loop->keyword);
        emit_type(out, source->type);
        fputs(" const at_iter = ", out);
        emit_expr(out, source);
        fputs(";\n", out);
        indent_line(w);
        fputs("for (int64_t at_cursor = 0; at_cursor < at_iter.at_field_count; ++at_cursor) {\n", out);
    } else {
        Expr *array = variable->expr->operands.left;
        /* Keep named storage live and capture a computed array before the loop. */
        emit_access_inputs(w, array, true);
        statement_line(w, loop->keyword);
        fputs("for (uint64_t at_cursor = 0; at_cursor < sizeof ", out);
        emit_expr(out, array);
        fputs(".items / sizeof ", out);
        emit_expr(out, array);
        fputs(".items[0]; ++at_cursor) {\n", out);
    }
    ++w->indent;
    if (variable->used) {
        indent_line(w);
        emit_type(out, iteration->stop ? &i64_type : variable->expr->type);
        fputs(" const ", out);
        variable_name(out, variable->local_id, variable->name);
        fputs(" = ", out);
        if (iteration->stop)
            fputs("at_cursor", out);
        else
            emit_expr(out, variable->expr);
        fputs(";\n", out);
    }
    const Statement *value = iteration->value_variable;
    if (value && value->used) {
        indent_line(w);
        emit_type(out, value->expr->type);
        fputs(" const ", out);
        variable_name(out, value->local_id, value->name);
        fputs(" = ", out);
        emit_expr(out, value->expr);
        fputs(";\n", out);
    }
    emit_loop_body(w, &loop->body, target, false);
    if (table && variable->used) {
        indent_line(w);
        fputs("if (at_cursor + 1 < at_iter.count) at_key += at_iter.step;\n", out);
    }
    if (iteration->stop)
        emit_range_advance(w, loop->keyword);
    --w->indent;
    indent_line(w);
    fputs("}\n", out);
    --w->indent;
    indent_line(w);
    fputs("}\n", out);
}

static void emit_loop_code(Writer *w, const Loop *loop, LoopTarget *target)
{
    if (loop->fields) {
        statement_line(w, loop->keyword);
        fputs("{\n", w->out);
        ++w->indent;
        emit_statements(w, &loop->fields->storage, false);
        for (FieldBody *field = loop->fields->bodies; field; field = field->next) {
            emit_loop_body(w, &field->body, target, false);
            if (target->next.used) target->next = (JumpTarget){.label = ++w->counter};
        }
        --w->indent;
        indent_line(w);
        fputs("}\n", w->out);
        return;
    }
    if (loop->iteration) {
        emit_for(w, loop, target);
        return;
    }
    statement_line(w, loop->keyword);
    fputs("for (;;) {\n", w->out);
    ++w->indent;
    Expr *test = loop->precondition;
    if (!test)
        test = emit_loop_body(w, &loop->body, target, true);
    emit_inputs(w, test);
    if (!transfers_control(test)) {
        statement_line(w, test->token);
        fputs("if (!(", w->out);
        emit_condition(w->out, test);
        fputs(")) break;\n", w->out);
    }
    if (loop->precondition)
        emit_loop_body(w, &loop->body, target, false);
    --w->indent;
    indent_line(w);
    fputs("}\n", w->out);
}

static void emit_loop(Writer *w, const Loop *loop)
{
    LoopTarget target = {0};
    if (loop->breaks || loop->first_continue.text) target = loop_target(w);
    emit_loop_code(w, loop, &target);
    if (target.stop.used) fprintf(w->out, "at_jump_%zu: ;\n", target.stop.label);
}

static void binding_declaration(FILE *out, const Statement *s)
{
    Type *type = s->type.resolved;
    emit_type(out, type && !unsized_array(type) ? type : s->expr->type);
    if (!s->writable && !s->delayed && !s->placeholder)
        fputs(" const", out);
    fputc(' ', out);
    binding_name(out, s);
}

/* C11 aggregate definitions take brace initializers. A compound literal
   copied as a whole would require a run-time read on a strict C compiler. */
static void static_initializer(FILE *out, const Expr *v)
{
    if (v->kind == FUNCTION_REF && v->capture_values) {
        fputc('{', out);
        for (Expr *item = v->capture_values; item; item = item->next_argument) {
            static_initializer(out, item);
            if (item->next_argument) fputs(", ", out);
        }
        fputc('}', out);
        return;
    }
    if (v->kind == STATIC_VARIANT) {
        const Expr *member = v->operands.right;
        fprintf(out, "{.tag = %u, .data.", value_tag(member->type));
        payload_name(out, member->type);
        fputs(" = ", out);
        static_initializer(out, member);
        fputc('}', out);
    } else if (v->kind == TABLE_REF) {
        emit_table_initializer(out, v->range);
    } else if (v->kind == TEXT_LITERAL && v->type->element) {
        fputs("{.items = ", out);
        emit_text(out, v->text.spelling);
        fputc('}', out);
    } else if (v->kind == CONSTRUCT || v->kind == ARRAY_LITERAL) {
        bool array = v->kind == ARRAY_LITERAL;
        Expr *item = array ? v->array.items : v->construct.items;
        fputs(array ? "{{" : "{", out);
        if (!item) fputc('0', out);
        for (; item; item = item->next_argument) {
            if (item->label.text) {
                name(out, v->type->record->native ? "." : ".at_field_", item->label);
                fputs(" = ", out);
            }
            static_initializer(out, item);
            if (item->next_argument) fputs(", ", out);
        }
        fputs(array ? "}}" : "}", out);
    } else emit_expr(out, v);
}

static void static_definition(FILE *out, const Statement *s)
{
    if (!s->module) fputs("static ", out);
    binding_declaration(out, s);
    fputs(" = ", out);
    static_initializer(out, s->static_value);
    fputs(";\n", out);
}

/* Show an operand of a failed comparison, if C can format its type. */
static void emit_assert_operand(Writer *w, const char *side, const Expr *operand)
{
    const Type *t = operand->type;
    bool integer = t == &i64_type || t == &u8_type || is_ordinal(t) || (native_info(t) && !is_float(t));
    if (!integer && t != &bool_type && t != &rune_type && !is_float(t) && !t->pointee) return;
    FILE *out = w->out;
    indent_line(w);
    fprintf(out, "fprintf(stderr, \"  %s: ", side);
    if (t == &bool_type) fputs("%s\\n\", ", out);
    else if (t == &rune_type) fputs("U+%04jX\\n\", (uintmax_t)", out);
    else if (t->pointee) fputs("%p\\n\", (const void *)", out);
    else if (is_float(t)) fprintf(out, "%%.%dg\\n\", (double)", single_precision(t) ? 9 : 17);
    else fputs(unsigned_integer(t) ? "%ju\\n\", (uintmax_t)" : "%jd\\n\", (intmax_t)", out);
    fputc('(', out);
    emit_expr(out, operand);
    fputs(t == &bool_type ? ") ? \"true\" : \"false\");\n" : "));\n", out);
}

static void emit_assert(Writer *w, const Expr *assertion)
{
    FILE *out = w->out;
    Expr *condition = assertion->operands.right;
    indent_line(w);
    fputs("{\n", out);
    ++w->indent;
    if (condition->kind == COMPARE) {
        emit_temporary(w, condition->operands.left, true);
        emit_temporary(w, condition->operands.right, true);
    } else {
        emit_inputs(w, condition);
    }
    statement_line(w, assertion->token);
    fputs("if (!(", out);
    emit_condition(out, condition);
    fputs(")) {\n", out);
    ++w->indent;
    indent_line(w);
    fprintf(out, "at_assert_failed(__FILE__, %zu, \"", assertion->token.line);
    Token text = assertion->label;
    for (size_t i = 0; i < text.length; ++i) {
        unsigned char c = (unsigned char)text.text[i];
        if (c == '\n' || c == '\r') {
            /* Join a wrapped condition with single spaces. */
            while (i + 1 < text.length && strchr(" \t\r\n", text.text[i + 1])) ++i;
            c = ' ';
        }
        if (c < 32 || c > 126 || c == '"' || c == '\\' || c == '?') fprintf(out, "\\%03o", c);
        else fputc(c, out);
    }
    fputs("\");\n", out);
    if (condition->kind == COMPARE) {
        emit_assert_operand(w, "left", condition->operands.left);
        emit_assert_operand(w, "right", condition->operands.right);
    }
    indent_line(w);
    fputs("exit(EXIT_FAILURE);\n", out);
    --w->indent;
    indent_line(w);
    fputs("}\n", out);
    --w->indent;
    indent_line(w);
    fputs("}\n", out);
}

/* The caller consumes the final expression when this body supplies a value. */
static Expr *emit_statements(Writer *w, const Body *body, bool use_result) {
    FILE *out = w->out;
    Expr *result = use_result ? body_result(body) : NULL;
    Statement *stop = result ? body->last : NULL;
    for (Statement *s = body->first; s != stop; s = s->next) {
        if (s->type_value) continue;
        if (s->loop) {
            emit_loop(w, s->loop);
            continue;
        }
        for (Placeholder *i = s->inputs; i; i = i->next) {
            if (!i->declares) continue;
            for (Expr *fill = i->slot->fills; fill; fill = fill->operands.next_fill)
                reserve_deferred_arrays(w, fill->operands.right);
            statement_line(w, i->slot->name);
            binding_declaration(out, i->slot);
            fputs(";\n", out);
        }
        if (s->delayed) {
            reserve_deferred_arrays(w, s->expr);
            statement_line(w, s->name);
            binding_declaration(out, s);
            fputs(";\n", out);
            continue;
        }
        if (s->expr->kind == ASSERT) {
            if (w->testing) emit_assert(w, s->expr);
            continue;
        }
        emit_inputs(w, s->expr);
        if (s->expr->kind == FILL) continue;
        if (transfers_control(s->expr) || (s->expr->kind == CALL && s->expr->discarded &&
            s->expr->call.failure_suffix)) continue;
        if ((s->expr->kind == CONDITIONAL || s->expr->kind == MATCH || s->expr->kind == RESULT_BLOCK) &&
            (s->expr->discarded || s->expr->type == &void_type))
            continue;
        statement_line(w, s->expr->token);
        if (s->name.text) {
            binding_declaration(out, s);
            fputs(" = ", out);
        } else {
            fputs("(void)", out);
        }
        emit_value(out, s->expr);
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

static void emit_function(FILE *out, Function *f, const Program *program) {
    fprintf(out, "\n#line %zu\n", f->name.line);
    signature(out, f);
    fputs("\n{\n", out);
    Writer w = {.out = out, .indent = 1, .fallible = f->errors != NULL,
                .exceptions = program->exception_types != NULL, .separate = program->separate, .testing = program->testing};
    if (f->result.resolved == &void_type) {
        emit_statements(&w, &f->body, false);
        if (f->errors) fputs("    return NULL;\n", out);
        fputs("}\n", out);
        return;
    }
    Expr *result = emit_statements(&w, &f->body, true);
    /* A single return at the end needs no temporary or jump target. */
    if (result->kind == RESULT_BLOCK) {
        ReturnBlock *block = result->result_block;
        if (block->sites && !block->sites->returned.next && block->sites == body_result(&block->body))
            result = emit_statements(&w, &block->body, true)->returned.value;
    }
    emit_inputs(&w, result);
    if (result->kind != RAISE) {
        fprintf(out, "#line %zu\n    %s", result->token.line, f->errors ? "*at_result = " : "return ");
        emit_value(out, result);
        fputs(";\n", out);
        if (f->errors) fputs("    return NULL;\n", out);
    }
    fputs("}\n", out);
}

static void emit_variant_layout(FILE *out, const Type *v)
{
    emit_type(out, v);
    fputs(" { unsigned tag; union {\n", out);
    bool number = false;
    for (Alternative *a = v->alternatives; a; a = a->next) {
        Type *t = a->type;
        if (t == &i64_type || is_ordinal(t)) {
            if (number) continue;
            number = true;
            t = &i64_type;
        }
        fputs("    ", out);
        emit_type(out, t);
        fputc(' ', out);
        payload_name(out, t);
        fputs(";\n", out);
    }
    fputs("} data; };\n", out);
}

static void emit_variant_conversion(FILE *out, const VariantConversion *c)
{
    fputs("static inline ", out);
    emit_type(out, c->to);
    fprintf(out, " at_convert_%zu_%zu(", c->from->variant_id, c->to->variant_id);
    emit_type(out, c->from);
    fputs(" v) {\n    switch (v.tag) {\n", out);
    bool ordinal = false;
    for (Alternative *a = c->from->alternatives; a; a = a->next) {
        /* A narrowed conversion is called only after the tag test succeeds. */
        if (!type_pattern_overlaps(a->type, c->to)) continue;
        if (is_ordinal(a->type)) {
            if (ordinal) continue;
            ordinal = true;
        }
        fprintf(out, "    case %u: return (", value_tag(a->type));
        emit_type(out, c->to);
        fputs("){.tag = v.tag, .data.", out);
        payload_name(out, a->type);
        fputs(" = v", out);
        emit_payload(out, a->type);
        fputs("};\n", out);
    }
    fputs("    default: abort();\n    }\n}\n", out);
}

static void emit_callable_types(FILE *out, const Program *program)
{
    if (!program->callables) return;
    /* A signature may mention an incomplete aggregate, including a struct
       that stores this very callback. Its tag must have file scope in C. */
    for (Type *layout = program->layouts; layout; layout = layout->next_layout) {
        if (layout->record && layout->record->native) continue;
        emit_type(out, layout);
        fputs(";\n", out);
    }
    if (program->exception_types) fputs("struct at_exception;\n", out);
    for (Type *t = program->callables; t; t = t->next) {
        fputs("typedef ", out);
        callable_result(out, t->call_result, t->errors);
        fprintf(out, " (*at_callable_%zu)", t->callable_id);
        parameters(out, t->parameters, false, t->errors ? t->call_result : NULL, NULL, false);
        fputs(";\n", out);
    }
}

static void emit_native_literal_check(FILE *out, const Expr *e)
{
    const NativeType *n = native_info(e->injection ? e->injection : e->type);
    if (!n || n->fixed.max || (e->kind != LITERAL && e->kind != WIDE_INTEGER) || e->token.kind != TOK_INTEGER)
        return;
    bool negative = e->kind == LITERAL && e->value < 0;
    uint64_t magnitude = e->kind == WIDE_INTEGER ? e->magnitude :
                         negative ? 0 - (uint64_t)e->value : (uint64_t)e->value;
    if (!n->maximum) {
        /* An integer literal converted to a binary float must be exact. */
        if (magnitude < 256) return;
        while (!(magnitude & 1)) magnitude >>= 1;
        unsigned bits = 0;
        while (magnitude) { ++bits; magnitude >>= 1; }
        fprintf(out, "#line %zu\n_Static_assert(FLT_RADIX == 2 && %u <= %s, "
                "\"integer literal cannot be represented exactly as %s\");\n", e->token.line, bits,
                strcmp(n->c_name, "float") == 0 ? "FLT_MANT_DIG" : "DBL_MANT_DIG", n->type.name.text);
        return;
    }
    if (!negative && magnitude <= 127) return;
    fprintf(out, "#line %zu\n_Static_assert(", e->token.line);
    if (negative) {
        emit_integer(out, e->value);
        fprintf(out, " >= %s", n->minimum);
    } else {
        fprintf(out, "UINT64_C(%" PRIu64 ") <= %s", magnitude, n->maximum);
    }
    fprintf(out, ", \"literal outside target %s range\");\n", n->type.name.text);
}

/* The target C compiler supplies native widths and target-dependent constants. */
static void emit_native_float_cast_check(FILE *out, const Expr *e)
{
    const NativeType *n = native_info(e->type);
    double x;
    if (e->kind != NUMERIC_CAST || !n || !n->maximum || n->fixed.max ||
        !known_float(e->operands.right, &x)) return;
    uint64_t magnitude;
    int shift = float_integer_magnitude(x, &magnitude);
    /* Nonfinite constants have already failed the frontend check. */
    if (shift == 0 && (!magnitude || (x > 0 && magnitude <= 127))) return;
    fprintf(out, "#line %zu\n_Static_assert((", e->token.line);
    if (x < 0) fprintf(out, "(UINTMAX_C(0) - (uintmax_t)(%s))", n->minimum);
    else fprintf(out, "(uintmax_t)%s", n->maximum);
    /* uintmax_t may be wider on the target. Each individual shift is valid
       even when it is only 64 bits wide. */
    while (shift > 0) {
        int step = shift > 63 ? 63 : shift;
        fprintf(out, " >> %d", step);
        shift -= step;
    }
    fprintf(out, ") >= UINT64_C(%" PRIu64 "), \"float-to-integer cast outside %s range\");\n",
            magnitude, n->type.name.text);
}

static void emit_shift_count_check(FILE *out, const Expr *e)
{
    if (!shift_operator(e->token)) return;
    const Expr *count = e->operands.right;
    const Expr *source = integer_constant_source(count);
    int64_t n;
    bool known = known_integer(count, &n);
    if (known && fixed_integer_range(e->type)) return;
    uint64_t wide;
    bool wide_known = !known && known_wide_integer(count, &wide);
    if (!known && !wide_known && !source) return;
    fprintf(out, "#line %zu\n_Static_assert((uintmax_t)(", count->token.line);
    if (known) emit_integer(out, n);
    else if (wide_known) fprintf(out, "UINT64_C(%" PRIu64 ")", wide);
    else emit_expr(out, source);
    fputs(") < sizeof(", out);
    emit_type(out, e->type);
    fputs(") * CHAR_BIT, \"shift count must be nonnegative and less than the left operand's width\");\n", out);
}

/* Inspect the stored payload only when reporting an uncaught failure. No
   extra data travels with a throw or occupies space in the exception pool. */
static void emit_exception_line(FILE *out, const Program *program)
{
    bool messages = false;
    for (Alternative *a = program->exception_types; a; a = a->next) {
        const Type *type = a->type;
        const Member *m = type->record->fields;
        while (m && !token_is(m->name, "message")) m = m->next;
        if (!m) continue;
        const Type *field = m->type.resolved;
        if (field->pointee != &native_types[N_CHAR].type &&
            field->element != &native_types[N_CHAR].type) continue;

        if (!messages) {
            fputs("        const char *at_message = NULL;\n"
                  "        size_t at_limit = SIZE_MAX;\n"
                  "        switch (e->tag) {\n", out);
            messages = true;
        }
        fprintf(out, "        case %u: at_message = ", type->tag);
        if (program->separate) {
            fputs("((const ", out);
            emit_type(out, type);
            fputs(" *)e->data)->", out);
        } else fprintf(out, "e->data.e%u.", type->tag);
        name(out, type->record->native ? "" : "at_field_", m->name);
        if (field->element) fprintf(out, ".items; at_limit = %" PRId64, field->length);
        fputs("; break;\n", out);
    }
    if (!messages) {
        fputs("        fprintf(stderr, \"%s:%d: %s%s\\n\", e->file, e->line, kind, e->name);\n", out);
        return;
    }
    fputs("        }\n"
          "        fprintf(stderr, \"%s:%d: %s%s\", e->file, e->line, kind, e->name);\n"
          "        if (at_message && *at_message) {\n"
          "            size_t n = 0;\n"
          "            while (n < at_limit && at_message[n]) ++n;\n"
          "            fputs(\": \", stderr);\n"
          "            fwrite(at_message, 1, n, stderr);\n"
          "        }\n"
          "        fputc('\\n', stderr);\n", out);
}

static void emit_exception_runtime(FILE *out, const Program *program)
{
    if (!program->exception_types) return;
    fputs("struct at_exception {\n"
          "    struct at_exception *next, *cause;\n"
          "    unsigned tag;\n"
          "    _Bool panic;\n"
          "    const char *file, *name;\n"
          "    int line;\n", out);
    /* An object may see only a subset of the failure types. Keep the wire
       layout uniform. The entry object owns both the slots and payloads. */
    if (program->separate) fputs("    void *data;\n};\n", out);
    if (program->library) {
        fputs("extern struct at_exception *at_raise(unsigned, _Bool, const char *, const char *, int, size_t);\n"
              "extern void at_release(struct at_exception *);\n", out);
    } else {
        fputs(program->separate ? "union at_payload {\n" : "    union {\n", out);
        for (Alternative *a = program->exception_types; a; a = a->next) {
            fputs("        ", out);
            emit_type(out, a->type);
            fprintf(out, " e%u;\n", a->type->tag);
        }
        fputs(program->separate ? "};\n" : "    } data;\n};\n", out);
    }
    fputs("static void at_report(const struct at_exception *e, const char *kind)\n"
          "{\n    for (; e; e = e->next) {\n", out);
    emit_exception_line(out, program);
    fputs("        if (e->cause) at_report(e->cause, e->cause->panic ? \"caused by panic \" : \"caused by \");\n"
          "        if (e->next) kind = e->next->panic ? \"cleanup also panicked with \" : \"cleanup also raised \";\n"
          "    }\n}\n"
          "static inline int at_uncaught(const struct at_exception *e)\n"
          "{\n    at_report(e, e->panic ? \"uncaught panic \" : \"uncaught \");\n    return EXIT_FAILURE;\n}\n"
          "static inline void at_attach(struct at_exception **head, struct at_exception *extra)\n"
          "{\n    while (*head) head = &(*head)->next;\n    *head = extra;\n}\n", out);
    if (program->library) return;
    if (!program->separate && !program->raises) {
        /* All fallible functions in this translation unit return success. */
        fputs("static inline void at_release(struct at_exception *e) { (void)e; }\n", out);
        return;
    }
    fputs("#include <stdatomic.h>\n", out);
    if (program->separate && !program->exception_slots) {
        fputs("void at_release(struct at_exception *e) { (void)e; }\n"
              "struct at_exception *at_raise(unsigned tag, _Bool panic, const char *name, const char *file, int line, size_t size)\n"
              "{ fprintf(stderr, \"%s:%d: exception storage disabled raising %s\\n\", file, line, name); exit(EXIT_FAILURE); }\n", out);
        return;
    }
    if (program->separate)
        fprintf(out, "static union at_payload at_payloads[%zu];\n", program->exception_slots);
    fprintf(out, "static struct at_exception at_slots[%zu];\n", program->exception_slots);
    fputs("static size_t at_slots_used;\n"
          "static struct at_exception *at_free_slot;\n"
          "static atomic_flag at_slot_lock = ATOMIC_FLAG_INIT;\n"
          "static inline void at_lock_slots(void)\n"
          "{\n    while (atomic_flag_test_and_set_explicit(&at_slot_lock, memory_order_acquire)) { }\n}\n"
          "static inline void at_unlock_slots(void)\n"
          "{\n    atomic_flag_clear_explicit(&at_slot_lock, memory_order_release);\n}\n", out);
    fputs(program->separate ?
          "struct at_exception *at_raise(unsigned tag, _Bool panic, const char *name, const char *file, int line, size_t size)\n"
          "{\n    if (size > sizeof(union at_payload)) { fputs(\"incompatible exception payload\\n\", stderr); exit(EXIT_FAILURE); }\n" :
          "static struct at_exception *at_raise(unsigned tag, _Bool panic, const char *name, const char *file, int line)\n{\n", out);
    fputs("    at_lock_slots();\n    struct at_exception *e = at_free_slot;\n"
          "    if (e) at_free_slot = e->next;\n"
          "    else if (at_slots_used < sizeof at_slots / sizeof *at_slots) e = &at_slots[at_slots_used++];\n"
          "    at_unlock_slots();\n"
          "    if (!e) {\n        fprintf(stderr, \"%s:%d: exception pool exhausted raising %s\\n\", file, line, name);\n"
          "        exit(EXIT_FAILURE);\n    }\n", out);
    if (program->separate) fputs("    e->data = &at_payloads[e - at_slots];\n", out);
    fputs("    e->next = NULL;\n    e->cause = NULL;\n    e->tag = tag;\n    e->panic = panic;\n    e->name = name;\n    e->file = file;\n    e->line = line;\n"
          "    return e;\n}\n", out);
    if (!program->separate) fputs("static inline ", out);
    fputs("void at_release(struct at_exception *e)\n"
          "{\n    at_lock_slots();\n"
          "    while (e) {\n        struct at_exception *next = e->next;\n"
          "        if (e->cause) { at_attach(&e->cause, next); next = e->cause; }\n"
          "        e->next = at_free_slot;\n        at_free_slot = e;\n        e = next;\n    }\n    at_unlock_slots();\n}\n", out);
}

static void emit_native_callback(FILE *out, const NativeCallback *cb)
{
    Function *f = cb->argument->type->closure;
    size_t id = cb->id;
    source_file(out, cb->call->file->path);
    fprintf(out, "#line %zu\nstatic ", cb->argument->token.line);
    emit_type(out, f->closure_type);
    fprintf(out, " at_env_%zu[%zu];\n", id, cb->slots);
    for (size_t i = 0; i < cb->slots; ++i) {
        fputs("static ", out);
        callable_result(out, f->result.resolved, f->errors);
        fprintf(out, " at_callback_%zu_%zu", id, i);
        parameters(out, f->parameters, true, f->errors ? f->result.resolved : NULL, NULL, false);
        fputs(" { ", out);
        if (f->result.resolved != &void_type || f->errors) fputs("return ", out);
        function_name(out, f);
        fprintf(out, "(at_env_%zu[%zu]", id, i);
        for (Member *m = f->parameters; m; m = m->next) {
            fputs(", ", out);
            variable_name(out, 0, m->name);
        }
        if (f->errors && f->result.resolved != &void_type) fputs(", at_result", out);
        fputs("); }\n", out);
    }
    fputs("static ", out);
    emit_type(out, cb->signature);
    fprintf(out, " at_bind_%zu(", id);
    emit_type(out, f->closure_type);
    fputs(" env) {\n", out);
    if (cb->slots == 1) {
        fprintf(out, "    at_env_%zu[0] = env; return at_callback_%zu_0;\n", id, id);
    } else {
        fputs("    static ", out);
        emit_type(out, cb->signature);
        fputs(" const wrappers[] = {", out);
        for (size_t i = 0; i < cb->slots; ++i)
            fprintf(out, "%sat_callback_%zu_%zu", i ? ", " : "", id, i);
        fprintf(out, "};\n    static size_t next;\n    size_t slot = next++;\n"
                     "    at_env_%zu[slot] = env; return wrappers[slot];\n", id);
    }
    fputs("}\n", out);
}

/* Run one test by its number from --list, or every test until one fails.
   An assertion exits, so a runner that needs all results starts a process per test. */
static void emit_tests(FILE *out, const Program *program)
{
    size_t count = 0;
    source_file(out, program->files->path);
    for (Test *t = program->files->tests; t; t = t->next) {
        fprintf(out, "#line %zu\nstatic int at_test_%zu(void)\n{\n", t->name.line, ++count);
        Writer w = {.out = out, .indent = 1, .entry = true, .exceptions = program->exception_types != NULL,
                    .separate = program->separate, .testing = true};
        emit_statements(&w, &t->body, false);
        fputs("    return 0;\n}\n", out);
    }
    fputs("static const struct { const char *name; int (*run)(void); } at_tests[] = {\n", out);
    size_t i = 0;
    for (Test *t = program->files->tests; t; t = t->next) {
        fputs("    {", out);
        emit_text(out, t->name);
        fprintf(out, ", at_test_%zu},\n", ++i);
    }
    fprintf(out, "};\n\nint main(int argc, char **argv)\n{\n"
            "    size_t first = 0, stop = %zu;\n"
            "    if (argc == 2 && argv[1][0] == '-') {\n"
            "        for (size_t i = 0; i < stop; ++i) puts(at_tests[i].name);\n"
            "        return 0;\n    }\n"
            "    if (argc > 1) {\n"
            "        first = strtoul(argv[1], NULL, 10) - 1;\n"
            "        if (first >= stop) { fputs(\"expected --list or a test number\\n\", stderr); return 2; }\n"
            "        return at_tests[first].run();\n    }\n"
            "    for (size_t i = first; i < stop; ++i) {\n"
            "        int status = at_tests[i].run();\n"
            "        if (status) return status;\n"
            "        printf(\"ok %%s\\n\", at_tests[i].name);\n"
            "        fflush(stdout);\n    }\n    return 0;\n}\n", count);
}

void emit_program(FILE *out, Program *program) {
    bool signed_shift_helper = false, asserts = false;
    for (SourceFile *file = program->files; file; file = file->next)
        for (Expr *e = file->checks; e; e = e->next_check) {
            e->temporary = 0;
            e->array_backing = 0;
            asserts |= program->testing && e->kind == ASSERT;
            if (shift_operator(e->token) && *e->token.text == '<' && !unsigned_integer(e->type) && !e->c_constant)
                signed_shift_helper = true;
        }
    fputs("#include <stdint.h>\n#include <stddef.h>\n#include <float.h>\n#include <limits.h>\n", out);
    /* Shift unsigned bits. For a representable negative result the complement
       fits intmax_t, allowing reconstruction without an out-of-range cast. */
    if (signed_shift_helper)
        fputs("static inline intmax_t at_signed_shl(intmax_t x, uintmax_t n)\n"
              "{\n    uintmax_t bits = (uintmax_t)x << n;\n"
              "    return x < 0 ? -1 - (intmax_t)~bits : (intmax_t)bits;\n}\n", out);
    if (program->uses_f32)
        fputs("_Static_assert(sizeof(float) * CHAR_BIT == 32, \"F32 requires a 32-bit float\");\n", out);
    if (program->uses_f64)
        fputs("_Static_assert(sizeof(double) * CHAR_BIT == 64, \"F64 requires a 64-bit double\");\n", out);
    for (size_t i = 0; i < N_COUNT; ++i) {
        const NativeType *n = &native_types[i];
        uint32_t inputs = program->native_integer_inputs[i];
        for (size_t j = 0; inputs; ++j, inputs >>= 1) {
            if (!(inputs & 1)) continue;
            const NativeType *from = &native_types[j];
            fprintf(out, "_Static_assert((intmax_t)%s >= (intmax_t)%s && (uintmax_t)%s <= (uintmax_t)%s, "
                    "\"target %s does not fit %s\");\n", from->minimum, n->minimum, from->maximum, n->maximum,
                    from->type.name.text, n->type.name.text);
        }
        if (!(program->widen_to_i64 & (UINT32_C(1) << i))) continue;
        fprintf(out, "_Static_assert(%s >= INT64_MIN && %s <= INT64_MAX, "
                "\"target %s does not fit I64\");\n", n->minimum, n->maximum, n->type.name.text);
    }
    if (program->conversions || program->uses_realloc)
        program->c_headers[C_STDLIB] = true;
    if (program->exception_types || program->runtime_exit_check || program->runtime_step_check || program->tables || program->uses_range_type ||
        program->testing)
        program->c_headers[C_STDIO] = program->c_headers[C_STDLIB] = true;
    for (SourceFile *file = program->files; file; file = file->next) {
        Token h = file->native_header;
        if (h.text) fprintf(out, "#include <%.*s>\n", (int)(h.length - 2), h.text + 1);
    }
    for (CHeader i = C_STDIO; i < C_HEADER_COUNT; ++i)
        if (program->c_headers[i]) fprintf(out, "#include <%s>\n", c_bindings[i].header);
    if (program->uses_realloc)
        fputs("static inline size_t at_allocation_size(uintmax_t count, size_t size)\n"
              "{\n    return count <= SIZE_MAX / size ? (size_t)count * size : 0;\n}\n", out);
    if (program->uses_realloc)
        fputs("static inline void *at_realloc(void *base, uintmax_t count, size_t size)\n"
              "{\n    size_t bytes = at_allocation_size(count, size);\n"
              "    return bytes ? realloc(base, bytes) : NULL;\n}\n", out);
    if (program->variants || program->tables || program->uses_range_type)
        fputs("struct at_value { unsigned tag; union { int64_t number; _Bool boolean; uint8_t byte; uint32_t rune; const uint8_t *text; } data; };\n", out);
    if (program->tables || program->uses_range_type)
        emit_tables(out, program);
    if (asserts)
        fputs("static void at_assert_failed(const char *file, int line, const char *condition)\n{\n"
              "    fflush(stdout);\n"
              "    fprintf(stderr, \"%s:%d: assertion failed: %s\\n\", file, line, condition);\n}\n", out);
    if (program->runtime_step_check)
        fputs("\nstatic void at_zero_step(const char *file, int line)\n{\n"
              "    fprintf(stderr, \"%s:%d: range step must be nonzero\\n\", file, line);\n"
              "    exit(EXIT_FAILURE);\n}\n", out);
    fputc('\n', out);
    for (SourceFile *file = program->files; file; file = file->next) {
        for (TypeAlias *a = file->aliases; a; a = a->next) {
            if (a->value_file || a->resolved->native_decl != a) continue;
            source_file(out, file->path);
            fprintf(out, "#line %zu\n", a->name.line);
            name(out, "typedef ", a->name);
            fputc(' ', out);
            emit_type(out, a->resolved);
            fputs(";\n", out);
        }
    }
    emit_callable_types(out, program);
    for (Type *layout = program->layouts; layout; layout = layout->next_layout) {
        if (layout->closure) {
            emit_type(out, layout);
            fputs(" {", out);
            for (Capture *c = layout->closure->captures; c; c = c->next) {
                fputc(' ', out);
                emit_type(out, c->source->type);
                fprintf(out, " at_c%zu;", c->index);
            }
            fputs(" };\n", out);
            continue;
        }
        if (layout->element) {
            emit_type(out, layout);
            fputs(" { ", out);
            emit_type(out, layout->element);
            fprintf(out, " items[%" PRId64 "]; };\n", layout->length);
            if (layout->element->element) {
                /* Each inline row must have exactly the stride of its C array. */
                size_t row = layout->element->array_id;
                fprintf(out, "_Static_assert(sizeof(struct at_array_%zu) == sizeof(((struct at_array_%zu *)0)->items), "
                             "\"array rows must be contiguous\");\n", row, row);
            }
            continue;
        }
        if (layout->custom_layout) {
            emit_variant_layout(out, layout);
            continue;
        }
        Structure *s = layout->record;
        source_file(out, s->file->path);
        fprintf(out, "#line %zu\n", s->type.name.line);
        if (s->native) {
            for (Member *m = s->fields; m; m = m->next) {
                fprintf(out, "#line %zu\n_Static_assert(_Generic(&((", m->name.line);
                emit_type(out, &s->type);
                name(out, " *)0)->", m->name);
                fputs(", ", out);
                emit_type(out, m->type.resolved);
                fputs(" *: 1", out);
                if (!m->writable) {
                    fputs(", ", out);
                    emit_type(out, m->type.resolved);
                    fputs(" const *: 1", out);
                }
                name(out, ", default: 0), \"incompatible native field ", m->name);
                fputs("\");\n", out);
            }
            continue;
        }
        emit_type(out, &s->type);
        fputs(" {\n", out);
        /* A zero-argument callback still needs a valid C11 object type. */
        if (!s->fields) fputs("    unsigned char at_empty;\n", out);
        for (Member *m = s->fields; m; m = m->next) {
            fputs("    ", out);
            emit_type(out, m->type.resolved);
            name(out, " at_field_", m->name);
            fputs(";\n", out);
        }
        fputs("};\n", out);
    }
    emit_exception_runtime(out, program);
    for (VariantConversion *c = program->conversions; c; c = c->next)
        emit_variant_conversion(out, c);
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        source_file(out, file->path);
        for (Statement *s = file->bindings.first; s; s = s->next) {
            fprintf(out, "#line %zu\n%s ", s->name.line, s->module ? "extern" : "static");
            binding_declaration(out, s);
            fputs(";\n", out);
        }
    }
    /* Check header declarations before an At prototype can introduce the name. */
    for (SourceFile *file = program->files; file; file = file->next) {
        source_file(out, file->path);
        if (has_header(file)) {
            for (Statement *s = file->header_values.first; s; s = s->next) {
                fprintf(out, "#line %zu\n_Static_assert(_Generic((", s->name.line);
                name(out, "", s->name);
                fputs("), ", out);
                emit_type(out, s->type.resolved);
                name(out, ": 1, default: 0), \"incompatible C binding for ", s->name);
                fputs("\");\n", out);
                if (s->static_value) {
                    fputs("static ", out);
                    emit_type(out, s->type.resolved);
                    fprintf(out, " const at_header_%zu_", file->id);
                    name(out, "", s->name);
                    fputs(" = ", out);
                    emit_expr(out, s->static_value);
                    fputs(";\n", out);
                }
            }
            for (Function *f = file->functions; f; f = f->next) {
                if (!is_external(f) || f->interface_decl) continue;
                fprintf(out, "#line %zu\n_Static_assert(_Generic(&", f->name.line);
                function_name(out, f);
                fputs(", ", out);
                callable_result(out, f->result.resolved, f->errors);
                fputs(" (*)", out);
                parameters(out, f->parameters, false, f->errors ? f->result.resolved : NULL, NULL, f->c_variadic);
                name(out, ": 1, default: 0), \"incompatible C binding for ", f->name);
                fputs("\");\n", out);
            }
        }
        for (Expr *e = file->checks; e; e = e->next_check) {
            emit_native_literal_check(out, e);
            emit_native_float_cast_check(out, e);
            emit_shift_count_check(out, e);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        if (has_header(file) && !file->interface_file) continue;
        source_file(out, file->path);
        for (Function *f = file->functions; f; f = f->next) {
            if (!is_external(f) || (has_header(file) && !f->interface_decl)) continue;
            fprintf(out, "#line %zu\n", f->name.line);
            signature(out, f);
            fputs(";\n", out);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        source_file(out, file->path);
        for (Function *f = file->functions; f; f = f->next) {
            if (is_external(f) || f->generic || f->unevaluated_lambda || f->deferred) continue;
            fprintf(out, "#line %zu\n", f->name.line);
            signature(out, f);
            fputs(";\n", out);
        }
    }
    for (NativeCallback *cb = program->native_callbacks; cb; cb = cb->next)
        if (cb->slots) emit_native_callback(out, cb);
    for (Statement *s = program->static_backings.first; s; s = s->next)
        static_definition(out, s);
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        if (file->imported) continue;
        source_file(out, file->path);
        for (Statement *s = file->bindings.first; s; s = s->next) {
            fprintf(out, "#line %zu\n", s->name.line);
            static_definition(out, s);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        source_file(out, file->path);
        for (Function *f = file->functions; f; f = f->next)
            if (!is_external(f) && !f->generic && !f->unevaluated_lambda &&
                !f->deferred && !(file->imported && linked_function(f)))
                emit_function(out, f, program);
    }

    if (program->library) return;
    if (program->testing) {
        emit_tests(out, program);
        return;
    }
    source_file(out, program->files->path);
    fputs("\nint main(void)\n{\n", out);
    Writer w = {.out = out, .indent = 1, .entry = true, .exceptions = program->exception_types != NULL, .separate = program->separate};
    Expr *entry = emit_statements(&w, &program->entry, true);
    if (!entry) {
        fputs("    return 0;\n", out);
    } else if (entry->kind == RAISE) {
        emit_inputs(&w, entry);
    } else if (program->runtime_exit_check) {
        emit_inputs(&w, entry);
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
