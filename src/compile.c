#define _POSIX_C_SOURCE 200809L
#include "compile.h"
#include "program.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 256 };

/* Names and locations borrow the source buffer. Nodes live until the file is done. */
typedef union { Expr expr; Statement statement; Function function; Parameter parameter; Import import; } Node;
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
    Token qualifier = {0};
    if (accept(p, '.')) {
        qualifier = t;
        t = expect(p, TOK_NAME, "expected a function name after '.'");
        expect(p, '(', "expected '(' after qualified function name");
    } else if (!accept(p, '(')) {
        return node(p, NAME_REF, t);
    }

    Expr *call = node(p, CALL, t);
    call->call.qualifier = qualifier;
    Expr **tail = &call->call.arguments;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Lexer lookahead = p->lexer;
            if (p->token.kind == TOK_NAME && next_token(&lookahead).kind == '=')
                fail(p, p->token, "labeled arguments are not supported yet");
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
            if (left->kind != NAME_REF)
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
                integer_type(p);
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

static Function *function_definition(Parser *p, ptrdiff_t top_indent) {
    take(p);
    Token name = expect(p, TOK_NAME, "expected a function name");
    if (find_function(p->file, name))
        fail(p, name, "duplicate function name");
    if (find_import(p->file, name))
        fail(p, name, "function name conflicts with an import");
    Function *f = &allocate(p)->function;
    f->name = name;
    f->file_id = p->file->id;
    expect(p, '(', "expected '(' after function name");
    Parameter **tail = &f->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Token param = expect(p, TOK_NAME, "expected a parameter name");
            if (find_parameter(f, param))
                fail(p, param, "duplicate parameter name");
            expect(p, ':', "expected ':' after parameter name");
            *tail = &allocate(p)->parameter;
            (*tail)->name = param;
            (*tail)->writable = accept(p, '~');
            integer_type(p);
            tail = &(*tail)->next;
        } while (more_items(p));
    }
    expect(p, ':', "expected ':' after parameter list");
    Lexer lookahead = p->lexer;
    if (p->token.kind == TOK_NAME && next_token(&lookahead).kind == ':') {
        /* An unannotated inline body can start with 'name: I64 := ...'. */
        Token type = next_token(&lookahead);
        if (type.kind == '~')
            type = next_token(&lookahead);
        bool typed_local = !token_is(p->token, "I64") && type.kind == TOK_NAME &&
                           next_token(&lookahead).kind == TOK_BIND;
        if (!typed_local) {
            integer_type(p);
            take(p);
        }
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
        if (find_import(p->file, name) || find_function(p->file, name))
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
        } else {
            if (p->token.kind == TOK_IMPORT)
                import_files(p, top_indent);
            else if (p->file == p->unit->program.files)
                parse_statement(p, &p->unit->program.entry);
            else
                fail(p, p->token, "imported files currently support functions and imports only");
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

static bool resolve_storage(Parser *p, const Scope *scope, Token name) {
    Statement *local = find_local(scope, name);
    if (local) {
        local->used = true;
        return local->writable;
    }
    Parameter *param = scope->function ? find_parameter(scope->function, name) : NULL;
    if (param)
        return param->writable;
    unbound(p, scope, name, "unknown name");
}

/* Resolve against the visible locals and report whether this is pure literal arithmetic. */
static bool resolve(Parser *p, const Scope *scope, Expr *expr) {
    switch (expr->kind) {
    case LITERAL:
        return true;
    case ARITHMETIC: {
        bool left = !expr->operands.left || resolve(p, scope, expr->operands.left);
        bool right = resolve(p, scope, expr->operands.right);
        return left && right;
    }
    case NAME_REF:
        resolve_storage(p, scope, expr->token);
        return false;
    case ASSIGN: {
        Token target = expr->operands.left->token;
        if (!resolve_storage(p, scope, target))
            fail(p, target, "assignment requires writable storage");
        resolve(p, scope, expr->operands.right);
        return false;
    }
    case CALL: {
        Token qualifier = expr->call.qualifier;
        Token receiver = qualifier.text ? qualifier : expr->token;
        if (find_local(scope, receiver))
            fail(p, receiver, qualifier.text ? "I64 local has no members" : "I64 local cannot be called");
        if (scope->function && find_parameter(scope->function, receiver))
            fail(p, receiver, qualifier.text ? "I64 parameter has no members" : "I64 parameter cannot be called");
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
        expr->call.target = f;
        Parameter *param = f->parameters;
        for (Expr *arg = expr->call.arguments; arg; arg = arg->next_argument) {
            if (!param)
                fail(p, arg->token, "too many arguments");
            resolve(p, scope, arg);
            param = param->next;
        }
        if (param)
            fail(p, expr->token, "too few arguments");
        return false;
    }
    }
    abort();
}

static bool resolve_body(Parser *p, Body *body, Function *function) {
    Scope scope = {.function = function};
    Expr *result = body_result(body);
    bool runtime_result = false;
    for (Statement *s = body->first; s; s = s->next) {
        scope.current = s;
        if (s->name.text && (find_local(&scope, s->name) ||
                             (function && find_parameter(function, s->name))))
            fail(p, s->name, "duplicate local name");
        bool constant = resolve(p, &scope, s->expr);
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

static bool check_files(Parser *p) {
    if (setjmp(p->failed))
        return false;
    Program *program = &p->unit->program;
    /* Parsing an import appends a previously unseen file to this work list.
       Every signature is available before the second loop resolves any call. */
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        const char *text = file->text ? file->text : "";
        p->lexer = (Lexer){text, text, 1};
        parse_file(p);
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
