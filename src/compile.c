#define _POSIX_C_SOURCE 200809L
#include "compile.h"
#include "program.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 256 };

/* Names borrow their source buffers. All nodes live until emission finishes. */
typedef union {
    Expr expr;
    Statement statement;
    Function function;
    Member member;
    Structure structure;
    Import import;
} Node;
typedef struct Block {
    struct Block *next;
    size_t used;
    Node nodes[64];
} Block;

struct Compilation {
    Program program;
    Block *blocks;
};

typedef struct {
    Compilation *unit;
    SourceFile *file;
    Lexer lexer;
    Token token;
    jmp_buf failed;
} Parser;

static _Noreturn void fail(Parser *p, Token where, const char *message)
{
    source_error(p->file->path, where, message);
    longjmp(p->failed, 1);
}

static Node *allocate(Parser *p)
{
    Block *b = p->unit->blocks;
    if (!b || b->used == sizeof b->nodes / sizeof b->nodes[0]) {
        b = calloc(1, sizeof *b);
        if (!b) {
            perror("at: allocating syntax tree");
            longjmp(p->failed, 1);
        }
        b->next = p->unit->blocks;
        p->unit->blocks = b;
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

static bool more_items(Parser *p, int close)
{
    bool comma = accept(p, ',');
    newlines(p);
    if (accept(p, close))
        return false;
    if (!comma)
        fail(p, p->token, close == ')' ? "expected ',' or ')'" : "expected ',' or '}'");
    return true;
}

static Expr *node(Parser *p, ExprKind kind, Token token)
{
    Expr *expr = &allocate(p)->expr;
    expr->kind = kind;
    expr->token = token;
    expr->height = 1;
    expr->contains_assignment = kind == ASSIGN;
    return expr;
}

static void include_child(Parser *p, Expr *parent, const Expr *child)
{
    parent->contains_assignment |= child->contains_assignment;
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

static Expr *items(Parser *p, Expr *parent, int close, unsigned depth)
{
    Expr *first = NULL;
    Expr **tail = &first;
    newlines(p);
    if (!accept(p, close)) {
        do {
            if (parent->kind == CALL) {
                if (first && (parent->call.spread.kind || p->token.kind == TOK_SPREAD))
                    fail(p, p->token, "spread must supply the entire argument list");
                if (p->token.kind == TOK_SPREAD)
                    parent->call.spread = take(p);
            }
            Token label = {0};
            Lexer lookahead = p->lexer;
            if (p->token.kind == TOK_NAME && next_token(&lookahead).kind == '=') {
                if (parent->kind == CALL)
                    fail(p, p->token, "labeled arguments are not supported yet");
                label = take(p);
                take(p);
            }
            Expr *item = expression(p, 1, depth + 1);
            item->label = label;
            include_child(p, parent, item);
            *tail = item;
            tail = &item->next_argument;
        } while (more_items(p, close));
    }
    return first;
}

static Expr *primary(Parser *p, unsigned depth)
{
    Token t = p->token;
    if (t.kind == TOK_INTEGER)
        return integer(p, false);
    if (accept(p, '(')) {
        Expr *inner = expression(p, 1, depth + 1);
        expect(p, ')', "expected ')'");
        return inner;
    }
    TypeRef type = {0};
    if (t.kind == TOK_NAME) {
        type.name = take(p);
        Lexer peek = p->lexer;
        if (p->token.kind == '.' && next_token(&peek).kind == TOK_NAME) {
            int after = next_token(&peek).kind;
            if (after == '(' || after == '{') {
                take(p);
                type.qualifier = t;
                type.name = take(p);
            }
        }
        if (accept(p, '(')) {
            Expr *call = node(p, CALL, type.name);
            call->call.qualifier = type.qualifier;
            call->call.arguments = items(p, call, ')', depth);
            return call;
        }
        if (p->token.kind != '{')
            return node(p, NAME_REF, t);
    }
    if (accept(p, '{')) {
        Expr *value = node(p, CONSTRUCT, t);
        value->construct.type = type;
        value->construct.items = items(p, value, '}', depth);
        return value;
    }
    fail(p, t, "expected an expression");
}

static Expr *operand(Parser *p, unsigned depth)
{
    Token t = p->token;
    if (depth > MAX_DEPTH)
        fail(p, t, "expression is too deeply nested");
    if (accept(p, '+') || accept(p, '-')) {
        if (p->token.kind == TOK_INTEGER)
            return integer(p, t.kind == '-');
        Expr *expr = node(p, ARITHMETIC, t);
        expr->operands.right = operand(p, depth + 1);
        include_child(p, expr, expr->operands.right);
        return expr;
    }
    Expr *base = primary(p, depth);
    while (accept(p, '.')) {
        Token field = expect(p, TOK_NAME, "expected a field name after '.'");
        Expr *access = node(p, FIELD, field);
        access->operands.left = base;
        include_child(p, access, base);
        base = access;
    }
    return base;
}

static int precedence(int op)
{
    switch (op) {
    case '=': return 1;
    case '+': case '-': return 2;
    case '*': case '/': case '%': return 3;
    default: return 0;
    }
}

static Expr *expression(Parser *p, int minimum, unsigned depth)
{
    Expr *left = operand(p, depth);
    for (;;) {
        if (p->token.kind == TOK_BIND)
            fail(p, p->token, "':=' starts a declaration and cannot be used in an expression");
        int level = precedence(p->token.kind);
        if (level < minimum)
            return left;
        Token op = take(p);
        Expr *right = expression(p, level + 1, depth + 1);
        ExprKind kind = ARITHMETIC;
        if (op.kind == '=') {
            if (left->contains_assignment || right->contains_assignment)
                fail(p, op, "assignments cannot be nested");
            if (left->kind != NAME_REF && left->kind != FIELD)
                fail(p, op, "expected a writable name on the left of '='");
            kind = ASSIGN;
        }
        Expr *expr = node(p, kind, op);
        expr->operands.left = left;
        expr->operands.right = right;
        include_child(p, expr, left);
        include_child(p, expr, right);
        left = expr;
    }
}

static TypeRef parse_type(Parser *p)
{
    TypeRef type = {.name = expect(p, TOK_NAME, "expected a type name")};
    if (accept(p, '.')) {
        type.qualifier = type.name;
        type.name = expect(p, TOK_NAME, "expected a type name after '.'");
    }
    return type;
}

static Member *find_member(Member *members, Token name)
{
    for (Member *m = members; m; m = m->next)
        if (same_name(m->name, name))
            return m;
    return NULL;
}

static Structure *find_structure(SourceFile *file, Token name)
{
    for (Structure *s = file->structures; s; s = s->next)
        if (same_name(s->name, name))
            return s;
    return NULL;
}

static Function *find_function(SourceFile *file, Token name)
{
    for (Function *f = file->functions; f; f = f->next)
        if (same_name(f->name, name))
            return f;
    return NULL;
}

static Import *find_import(SourceFile *file, Token name) {
    for (Import *i = file->imports; i; i = i->next)
        if (same_name(i->name, name))
            return i;
    return NULL;
}

static void parse_statement(Parser *p, Body *body) {
    Statement *s = &allocate(p)->statement;
    if (p->token.kind == TOK_NAME) {
        Lexer lookahead = p->lexer;
        int next = next_token(&lookahead).kind;
        if (next == TOK_BIND || next == ':') {
            s->name = take(p);
            if (accept(p, ':')) {
                s->writable = accept(p, '~');
                s->type = parse_type(p);
            }
            expect(p, TOK_BIND, "expected ':=' in binding");
        }
    }
    s->expr = expression(p, 1, 1);
    if (body->last)
        body->last->next = s;
    else
        body->first = s;
    body->last = s;
}

/* Returns true when the next statement starts a new logical line. */
static bool end_statement(Parser *p) {
    if (p->token.kind == ';') {
        Token separator = take(p);
        if (p->token.kind == TOK_NEWLINE || p->token.kind == TOK_END)
            fail(p, separator, "expected a statement after ';'");
        return false;
    }
    if (p->token.kind != TOK_END && p->token.kind != TOK_NEWLINE)
        fail(p, p->token, "unexpected text after expression");
    newlines(p);
    return true;
}

static ptrdiff_t column(Token t) {
    return t.text - t.line_start;
}

static Structure *struct_definition(Parser *p, ptrdiff_t top_indent)
{
    take(p);
    Token name = expect(p, TOK_NAME, "expected a struct name");
    if (token_is(name, "I64") || find_structure(p->file, name) ||
        find_import(p->file, name) || find_function(p->file, name))
        fail(p, name, "struct name already in use");
    Structure *s = &allocate(p)->structure;
    s->name = name;
    s->file = p->file;
    expect(p, ':', "expected ':' after struct name");
    bool indented = accept(p, TOK_NEWLINE);
    newlines(p);
    if (p->token.kind == TOK_END || (indented && column(p->token) <= top_indent))
        fail(p, p->token, "expected a struct field");
    ptrdiff_t indent = column(p->token);
    Member **tail = &s->fields;
    for (;;) {
        Token field = expect(p, TOK_NAME, "expected a field name");
        if (find_member(s->fields, field))
            fail(p, field, "duplicate field name");
        expect(p, ':', "expected ':' after field name");
        Member *m = &allocate(p)->member;
        m->name = field;
        m->writable = accept(p, '~');
        m->type = parse_type(p);
        if (p->token.kind == '=')
            fail(p, p->token, "declared field defaults are not supported yet");
        *tail = m;
        tail = &m->next;
        if (!end_statement(p))
            continue;
        if (!indented || p->token.kind == TOK_END || column(p->token) < indent)
            break;
        if (column(p->token) > indent)
            fail(p, p->token, "unexpected indentation in struct");
    }
    return s;
}

/* Distinguish a result annotation from an inline typed local declaration. */
static bool has_result_type(Parser *p, Function *f)
{
    if (p->token.kind != TOK_NAME)
        return false;
    Lexer peek = p->lexer;
    Token next = next_token(&peek);
    if (next.kind == '.')
        return next_token(&peek).kind == TOK_NAME && next_token(&peek).kind == ':';
    if (next.kind != ':')
        return false;
    next = next_token(&peek);
    if (next.kind == '~')
        return false;
    if (next.kind != TOK_NAME)
        return true;
    next = next_token(&peek);
    if (next.kind == '.')
        return !(next_token(&peek).kind == TOK_NAME && next_token(&peek).kind == TOK_BIND);
    /* 'A: b := ...' can declare local A of type b, or return A and bind b.
       Start with the local interpretation until file declarations are known. */
    f->ambiguous_header = next.kind == TOK_BIND;
    return !f->ambiguous_header;
}

static Function *function_definition(Parser *p, ptrdiff_t top_indent) {
    take(p);
    Token name = expect(p, TOK_NAME, "expected a function name");
    if (find_function(p->file, name))
        fail(p, name, "duplicate function name");
    if (find_import(p->file, name))
        fail(p, name, "function name conflicts with an import");
    if (find_structure(p->file, name))
        fail(p, name, "function name conflicts with a struct");
    Function *f = &allocate(p)->function;
    f->name = name;
    f->file = p->file;
    expect(p, '(', "expected '(' after function name");
    Member **tail = &f->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Token param = expect(p, TOK_NAME, "expected a parameter name");
            if (find_member(f->parameters, param))
                fail(p, param, "duplicate parameter name");
            expect(p, ':', "expected ':' after parameter name");
            *tail = &allocate(p)->member;
            (*tail)->name = param;
            (*tail)->writable = accept(p, '~');
            (*tail)->type = parse_type(p);
            tail = &(*tail)->next;
        } while (more_items(p, ')'));
    }
    expect(p, ':', "expected ':' after parameter list");
    if (has_result_type(p, f)) {
        f->result = parse_type(p);
        take(p);
    }
    bool indented = accept(p, TOK_NEWLINE);
    if (indented) {
        newlines(p);
        if (p->token.kind == TOK_END || column(p->token) <= top_indent)
            fail(p, p->token, "expected an indented function body");
    }
    ptrdiff_t indent = column(p->token);
    for (;;) {
        parse_statement(p, &f->body);
        if (!end_statement(p))
            continue;
        if (!indented || p->token.kind == TOK_END || column(p->token) < indent)
            break;
        if (column(p->token) > indent)
            fail(p, p->token, "unexpected indentation in function body");
    }
    return f;
}

static char *import_path(Parser *p, Token first, Token last) {
    const char *slash = strrchr(p->file->path, '/');
    size_t dir = slash ? (size_t)(slash + 1 - p->file->path) : 0;
    const char *end = last.text + last.length;
    size_t span = (size_t)(end - first.text);
    char *path = malloc(dir + span + sizeof ".at");
    if (!path) {
        perror("at: allocating import path");
        longjmp(p->failed, 1);
    }
    memcpy(path, p->file->path, dir);
    char *dest = path + dir;
    for (const char *s = first.text; s < end; ++s) {
        if (*s != ' ' && *s != '\t')
            *dest++ = *s == '.' ? '/' : *s;
    }
    strcpy(dest, ".at");
    return path;
}

static void import_files(Parser *p, ptrdiff_t top_indent) {
    take(p);
    for (;;) {
        Token first = expect(p, TOK_NAME, "expected a file name after import");
        Token last = first;
        while (accept(p, '.'))
            last = expect(p, TOK_NAME, "expected a path component after '.'");
        Token name = accept(p, TOK_AS) ? expect(p, TOK_NAME, "expected an import alias") : last;
        if (token_is(last, "main"))
            fail(p, last, "cannot import the entry file main.at");
        if (find_import(p->file, name) || find_function(p->file, name) || find_structure(p->file, name))
            fail(p, name, "import name already in use");
        Import *import = &allocate(p)->import;
        import->name = name;
        import->file = load_source(&p->unit->program, import_path(p, first, last));
        if (!import->file)
            fail(p, first, "could not load imported file");
        if (import->file == p->unit->program.files)
            fail(p, first, "cannot import the entry file main.at");
        import->next = p->file->imports;
        p->file->imports = import;
        if (!accept(p, ',') || p->token.kind == TOK_END)
            return;
        if (p->token.kind == TOK_NEWLINE) {
            /* A trailing comma can end the list or introduce an indented continuation. */
            Lexer lookahead = p->lexer;
            Token next;
            do { next = next_token(&lookahead); } while (next.kind == TOK_NEWLINE);
            if (next.kind == TOK_END || column(next) <= top_indent)
                return;
            newlines(p);
        }
    }
}

static void parse_file(Parser *p)
{
    p->token = next_token(&p->lexer);
    newlines(p);
    ptrdiff_t top_indent = column(p->token);
    bool line_start = true;
    Function **tail = &p->file->functions;
    while (p->token.kind != TOK_END) {
        if (line_start && column(p->token) != top_indent)
            fail(p, p->token, "unexpected indentation at file scope");
        if (p->token.kind == TOK_FUNCTION) {
            *tail = function_definition(p, top_indent);
            tail = &(*tail)->next;
            line_start = true;
        } else if (p->token.kind == TOK_STRUCT) {
            Structure *s = struct_definition(p, top_indent);
            s->next = p->file->structures;
            p->file->structures = s;
            line_start = true;
        } else {
            if (p->token.kind == TOK_IMPORT)
                import_files(p, top_indent);
            else if (p->file == p->unit->program.files)
                parse_statement(p, &p->unit->program.entry);
            else
                fail(p, p->token, "imported files currently support functions, structs and imports only");
            line_start = end_statement(p);
        }
    }
}

typedef struct {
    Function *function;
    Statement *locals;
    Statement *current;
} Scope;

static Statement *find_local(const Scope *scope, Token name) {
    for (Statement *s = scope->locals; s; s = s->previous_binding)
        if (same_name(s->name, name))
            return s;
    return NULL;
}

static _Noreturn void unbound(Parser *p, const Scope *scope, Token name, const char *message) {
    for (Statement *s = scope->current; s; s = s->next)
        if (s->name.text && same_name(s->name, name))
            fail(p, name, "local used before its declaration");
    fail(p, name, message);
}

static void resolve_type(Parser *p, TypeRef *type)
{
    if (!type->name.text || (!type->qualifier.text && token_is(type->name, "I64")))
        return;
    SourceFile *file = p->file;
    if (type->qualifier.text) {
        Import *import = find_import(file, type->qualifier);
        if (!import)
            fail(p, type->qualifier, "unknown import namespace");
        import->used = true;
        file = import->file;
    }
    type->structure = find_structure(file, type->name);
    if (!type->structure)
        fail(p, type->name, "unknown type");
}

static Structure **resolve_layout(Parser *p, Structure *s, Structure **tail)
{
    if (s->complete)
        return tail;
    s->visiting = true;
    for (Member *m = s->fields; m; m = m->next) {
        p->file = s->file;
        resolve_type(p, &m->type);
        Structure *nested = m->type.structure;
        if (nested) {
            if (nested->visiting)
                fail(p, m->type.name, "recursive struct has no finite by-value layout");
            tail = resolve_layout(p, nested, tail);
        }
    }
    s->visiting = false;
    s->complete = true;
    *tail = s;
    return &s->next_layout;
}

static void resolve_name(Parser *p, const Scope *scope, Expr *expr)
{
    Statement *local = find_local(scope, expr->token);
    if (local) {
        local->used = true;
        expr->writable = local->writable;
        expr->type = local->type.structure;
        if (!local->type.name.text)
            expr->type_source = local->expr;
        return;
    }
    Member *param = scope->function ? find_member(scope->function->parameters, expr->token) : NULL;
    if (!param)
        unbound(p, scope, expr->token, "unknown name");
    expr->writable = param->writable;
    expr->type = param->type.structure;
}

static Function *call_target(Parser *p, const Scope *scope, Expr *expr)
{
    Token qualifier = expr->call.qualifier;
    Token receiver = qualifier.text ? qualifier : expr->token;
    if (find_local(scope, receiver))
        fail(p, receiver, qualifier.text ? "local has no callable members" : "local cannot be called");
    if (scope->function && find_member(scope->function->parameters, receiver))
        fail(p, receiver, qualifier.text ? "parameter has no callable members" : "parameter cannot be called");
    SourceFile *file = p->file;
    if (qualifier.text) {
        Import *import = find_import(file, qualifier);
        if (!import)
            unbound(p, scope, qualifier, "unknown import namespace");
        import->used = true;
        file = import->file;
    }
    Function *f = find_function(file, expr->token);
    if (!f) {
        if (qualifier.text)
            fail(p, expr->token, "unknown function in imported file");
        unbound(p, scope, expr->token, "unknown function");
    }
    return f;
}

static bool resolve(Parser *p, const Scope *scope, Expr *expr, const TypeRef *expected);

static void resolve_constructor(Parser *p, const Scope *scope, Expr *expr)
{
    TypeRef *type = &expr->construct.type;
    resolve_type(p, type);
    expr->type = type->name.text ? type->structure : expr->expected;
    if (!expr->type)
        fail(p, expr->token, "initializer needs a struct type");
    Expr *first = expr->construct.items;
    Member *field = expr->type->fields;
    for (Expr *item = first; item; item = item->next_argument) {
        if ((item->label.text != NULL) != (first->label.text != NULL))
            fail(p, item->token, "cannot mix positional and labeled struct fields");
        if (item->label.text) {
            for (Expr *prev = first; prev != item; prev = prev->next_argument)
                if (same_name(prev->label, item->label))
                    fail(p, item->label, "duplicate field initializer");
            field = find_member(expr->type->fields, item->label);
            if (!field)
                fail(p, item->label, "unknown struct field");
        }
        if (!field)
            fail(p, item->token, "too many struct initializers");
        resolve(p, scope, item, &field->type);
        field = field->next;
    }
    if (first && !first->label.text && field)
        fail(p, expr->token, "too few struct initializers");
}

/* Bind names and contextual types. The return value identifies literal arithmetic. */
static bool resolve(Parser *p, const Scope *scope, Expr *expr, const TypeRef *expected)
{
    static const TypeRef integer = {0};
    expr->file = p->file;
    expr->next_check = p->file->checks;
    p->file->checks = expr;
    expr->has_expected = expected != NULL;
    expr->expected = expected ? expected->structure : NULL;
    bool constant = false;
    switch (expr->kind) {
    case LITERAL:
        constant = true;
        break;
    case ARITHMETIC: {
        bool left = !expr->operands.left || resolve(p, scope, expr->operands.left, &integer);
        bool right = resolve(p, scope, expr->operands.right, &integer);
        constant = left && right;
        break;
    }
    case NAME_REF:
        resolve_name(p, scope, expr);
        break;
    case FIELD:
        resolve(p, scope, expr->operands.left, NULL);
        expr->type_source = expr->operands.left;
        break;
    case ASSIGN:
        resolve(p, scope, expr->operands.left, &integer);
        resolve(p, scope, expr->operands.right, &integer);
        break;
    case CONSTRUCT:
        resolve_constructor(p, scope, expr);
        break;
    case CALL: {
        Function *f = call_target(p, scope, expr);
        expr->call.target = f;
        if (f->result.name.text)
            expr->type = f->result.structure;
        else
            expr->type_source = body_result(&f->body);
        if (expr->call.spread.kind) {
            resolve(p, scope, expr->call.arguments, NULL);
            break;
        }
        Member *param = f->parameters;
        for (Expr *arg = expr->call.arguments; arg; arg = arg->next_argument) {
            if (!param)
                fail(p, arg->token, "too many arguments");
            resolve(p, scope, arg, &param->type);
            param = param->next;
        }
        if (param)
            fail(p, expr->token, "too few arguments");
        break;
    }
    }
    expr->type_known = !expr->type_source;
    return constant;
}

/* Follow type dependencies, then fill them in backwards. Keeping the pending
   chain on the nodes avoids C stack growth for long runs of locals or calls.
   A recursive return cycle with no type information keeps the original I64 default. */
static void infer_type(Parser *p, Expr *expr)
{
    Expr *pending = NULL;
    while (!expr->type_known && !expr->inferring) {
        Expr *source = expr->type_source;
        expr->inferring = true;
        expr->type_source = pending;
        pending = expr;
        expr = source;
    }
    Structure *type = expr->type;
    while (pending) {
        expr = pending;
        pending = expr->type_source;
        if (expr->kind == FIELD) {
            p->file = expr->file;
            if (!type)
                fail(p, expr->token, "field access requires a struct");
            Member *field = find_member(type->fields, expr->token);
            if (!field)
                fail(p, expr->token, "unknown struct field");
            expr->writable = expr->operands.left->writable && field->writable;
            type = field->type.structure;
        }
        expr->type = type;
        expr->type_known = true;
        expr->inferring = false;
        expr->type_source = NULL;
    }
}

static bool resolve_body(Parser *p, Body *body, Function *function) {
    Scope scope = {.function = function};
    Expr *result = body_result(body);
    bool runtime_result = false;
    for (Statement *s = body->first; s; s = s->next) {
        scope.current = s;
        if (s->name.text && (find_local(&scope, s->name) ||
                             (function && find_member(function->parameters, s->name))))
            fail(p, s->name, "duplicate local name");
        resolve_type(p, &s->type);
        const TypeRef *expected = s->type.name.text ? &s->type : NULL;
        if (s->expr == result) {
            static const TypeRef exit_type = {0};
            if (!function)
                expected = &exit_type;
            else if (function->result.name.text)
                expected = &function->result;
        }
        bool constant = resolve(p, &scope, s->expr, expected);
        if (s == body->last && result)
            runtime_result = !constant;
        if (s->name.text) {
            s->previous_binding = scope.locals;
            scope.locals = s;
        }
    }
    if (function && !result)
        fail(p, body->last->name, "function must end with an expression that produces a value");
    for (Statement *s = body->first; s; s = s->next)
        if (s->name.text && !s->used)
            source_warning(p->file->path, s->name, "unused local");
    return runtime_result;
}

static void check_type(Parser *p, Token where, Structure *wanted, Structure *found)
{
    if (wanted == found)
        return;
    Token integer = {.text = "I64", .length = 3};
    Token actual = found ? found->name : integer;
    Token expected = wanted ? wanted->name : integer;
    if (same_name(actual, expected))
        fail(p, where, "expected type and actual type come from different struct declarations");
    char message[256];
    snprintf(message, sizeof message, "expected type '%.*s', got '%.*s'",
             (int)(expected.length < 100 ? expected.length : 100), expected.text,
             (int)(actual.length < 100 ? actual.length : 100), actual.text);
    fail(p, where, message);
}

static void check_spread(Parser *p, const Expr *call)
{
    Token where = call->call.spread;
    Structure *source = call->call.arguments->type;
    if (!source)
        fail(p, where, "argument spread requires a struct");
    Member *param = call->call.target->parameters;
    for (Member *field = source->fields; field; field = field->next) {
        if (!param)
            fail(p, where, "too many arguments from struct spread");
        check_type(p, where, param->type.structure, field->type.structure);
        param = param->next;
    }
    if (param)
        fail(p, where, "too few arguments from struct spread");
}

static bool check_files(Parser *p) {
    if (setjmp(p->failed))
        return false;
    Program *program = &p->unit->program;
    /* Parsing an import appends a previously unseen file to this work list. */
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        const char *text = file->text ? file->text : "";
        p->lexer = (Lexer){text, text, 1};
        parse_file(p);
    }
    Structure **tail = &program->layouts;
    for (SourceFile *file = program->files; file; file = file->next) {
        for (Structure *s = file->structures; s; s = s->next)
            tail = resolve_layout(p, s, tail);
        p->file = file;
        for (Function *f = file->functions; f; f = f->next) {
            if (f->ambiguous_header) {
                Statement *first = f->body.first;
                if (token_is(first->name, "I64") || find_structure(file, first->name)) {
                    f->result.name = first->name;
                    first->name = first->type.name;
                    first->type = (TypeRef){0};
                }
            }
            for (Member *m = f->parameters; m; m = m->next)
                resolve_type(p, &m->type);
            resolve_type(p, &f->result);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        for (Function *f = file->functions; f; f = f->next)
            resolve_body(p, &f->body, f);
        if (file == program->files)
            program->runtime_exit_check = resolve_body(p, &program->entry, NULL);
        for (Import *i = file->imports; i; i = i->next)
            if (!i->used)
                source_warning(file->path, i->name, "unused import");
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        for (Expr *e = file->checks; e; e = e->next_check) {
            infer_type(p, e);
            p->file = file;
            if (e->has_expected)
                check_type(p, e->token, e->expected, e->type);
            if (e->kind == CALL && e->call.spread.kind)
                check_spread(p, e);
            if (e->kind == ASSIGN && !e->operands.left->writable)
                fail(p, e->operands.left->token, "assignment requires writable storage");
        }
        for (Function *f = file->functions; f; f = f->next)
            f->result.structure = body_result(&f->body)->type;
    }
    return true;
}

Compilation *at_compile(const char *entry_path) {
    Compilation *unit = calloc(1, sizeof *unit);
    if (!unit) {
        perror("at: allocating compilation");
        return NULL;
    }
    char *path = strdup(entry_path);
    if (!path) {
        perror("at: allocating entry path");
    } else if (load_source(&unit->program, path)) {
        Parser p = {.unit = unit};
        if (check_files(&p))
            return unit;
    }
    at_free(unit);
    return NULL;
}

bool at_is_input(const Compilation *unit, const struct stat *info) {
    return find_input(&unit->program, info) != NULL;
}

bool at_write_c(Compilation *unit, FILE *output) {
    emit_program(output, &unit->program);
    if (ferror(output)) {
        perror("at: writing generated C");
        return false;
    }
    return true;
}

void at_free(Compilation *unit) {
    if (!unit)
        return;
    free_sources(&unit->program);
    while (unit->blocks) {
        Block *next = unit->blocks->next;
        free(unit->blocks);
        unit->blocks = next;
    }
    free(unit);
}
