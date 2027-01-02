#define _XOPEN_SOURCE 700
#include "compile.h"
#include "program.h"
#include "timing.h"

#include <errno.h>
#include <inttypes.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 256, LOCAL_NAMESPACE_TOKEN = -1 };

static Type structure_parameter_type = {.name = {.text = "Structure", .length = 9}};
static Type meta_type = {.name = {.text = "Type", .length = 4}};
/* Resolution context only. A truth test accepts each scalar in its own type. */
static Type condition_context;
Type never_type; /* This path transfers control before it produces a value. */
Type i64_type = {.name = {.text = "I64", .length = 3}};
Type bool_type = {.name = {.text = "Bool", .length = 4}};
Type ordinal_type = {.name = {.text = "ordinal", .length = 7}};
Type range_type = {.name = {.text = "enum", .length = 4}};
Type u8_type = {.name = {.text = "U8", .length = 2}};
Type rune_type = {.name = {.text = "Rune", .length = 4}, .tag = TAG_RUNE};
Type void_type = {.name = {.text = "Void", .length = 4}};
Type text_type = {.pointee = &u8_type, .pointer_access = READ_POINTER, .depth = 1};

typedef struct Scope {
    Expr *condition; /* Entering this scope establishes the condition's truth value. */
    bool condition_true;
    const struct Scope *parent;
    Function *function;
    Statement *locals;
    Statement *current;
    Loop *loop;
    Function *inline_owner; /* Isolated match/handler arm emitted inside this function. */
} Scope;

/* Lexical destinations for failures. Deferred type checks keep these arena nodes. */
typedef struct FailureScope {
    Function *function;
    Expr *protected_call;
    bool handler_arm;
    struct FailureScope *outer;
} FailureScope;

typedef struct PendingInput {
    FailureScope *failures;
    Expr *operation;
    const Scope *scope;
    bool init;
    struct PendingInput *next;
} PendingInput;

/* Resolve nameof after parsing imports and declarations, including range values. */
typedef struct TypeNameLiteral {
    TypeRef operand;
    SourceFile *file;
    Expr *literal;
    struct TypeNameLiteral *next;
} TypeNameLiteral;

/* The body is parsed in its defining module with concrete Type arguments. */
typedef struct GenericBody {
    Token first;
    Lexer lexer;
    ptrdiff_t indent;
    Function *instances;
    const Scope *parent; /* Lexical scope of a local callback receiver. */
} GenericBody;

typedef struct UnusedLocal {
    Statement *binding;
    SourceFile *file;
    const char *message;
    struct UnusedLocal *next;
} UnusedLocal;

typedef struct {
    Expr *first, *second;
    MatchArm *arm;
    Expr *returns;
} TypeSources;

typedef struct Inference {
    Expr *expr;
    TypeSources sources;
    size_t index, low;
    struct Inference *parent, *next;
} Inference;

typedef struct ModuleVisit {
    SourceFile *file;
    Import *edge;
    struct ModuleVisit *parent;
} ModuleVisit;

typedef struct PackageRoot {
    const AtPackage *package;
    const char *directory;
    SourceFile *file; /* NULL for a package that only exposes submodules. */
    struct PackageRoot *next;
} PackageRoot;

typedef struct ModuleProbe {
    const AtPackage *package;
    const char *directory, *source_root;
    const char *spelling;
    size_t length;
    SourceFile *file; /* Also cache missing candidate paths within this compilation. */
    struct ModuleProbe *next;
} ModuleProbe;

typedef struct PointerOrigin {
    Expr *expr;
    size_t loads, check;
    struct PointerOrigin *next, *next_for_expr;
} PointerOrigin;

typedef struct InitState {
    Statement *binding;
    bool pending, scheduled;
    struct InitState *next;
} InitState;

/* Names borrow their source buffers. All nodes live until emission finishes. */
typedef union {
    char identifier[32];
    char spelling[128];
    Type type;
    TypeRef ref;
    NamePart name_part;
    PointerLayer pointer_layer;
    TypeAlias alias;
    Alternative alternative;
    VariantConversion conversion;
    Expr expr;
    Conditional branch;
    Match match;
    MatchArm arm;
    ReturnBlock return_block;
    FailureScope failure_scope;
    RangeTable table;
    RangeEntry entry;
    Loop loop;
    ForLoop iteration;
    FieldLoop field_loop;
    FieldBody field_body;
    Statement statement;
    Function function;
    Member member;
    FailureSpec failure_spec;
    ArrayDimension dimension;
    Structure structure;
    Import import;
    Scope scope;
    Inference inference;
    ModuleVisit module_visit;
    PackageRoot package_root;
    ModuleProbe module_probe;
    PendingInput input;
    TypeNameLiteral type_name_literal;
    GenericBody generic;
    Capture capture;
    NativeCallback native_callback;
    PointerOrigin origin;
    UnusedLocal unused;
    Placeholder placeholder;
    Initialization initialization;
    InitState init_state;
    Test test;
    char text[24]; /* Name of a generated parameter. */
} Node;
typedef struct Block {
    struct Block *next;
    size_t used;
    Node nodes[64];
} Block;

struct Compilation {
    Program program;
    Block *blocks;
    char *entry_dir;
};

typedef struct {
    Compilation *unit;
    const char *const *import_dirs;
    bool exclude_c_runtime;
    PackageRoot *package_roots;
    ModuleProbe *module_probes;
    SourceFile *file;
    Lexer lexer;
    Token token;
    ReturnBlock *return_block;
    Loop *loop; /* Target of break and continue while parsing. */
    Function *lambdas; /* Appended after the named functions of the current file. */
    size_t next_local_id, escape_check;
    Type *pointers;
    Type *range_values[RANGE_ALL + 1];
    unsigned next_tag;
    size_t max_type_depth;
    PendingInput *pending_inputs;
    TypeNameLiteral *type_names;
    Token static_site;
    unsigned static_steps;
    Member *parsing_types;
    const Scope *type_scope;
    size_t next_instance_id, next_shape_id, next_callback_id;
    Structure *shapes;
    unsigned instance_depth;
    bool init;
    UnusedLocal *unused_locals;
    FailureScope *failures;
    bool header_expression;
    Statement *initializer;
    bool entry_placeholders;
    bool unevaluated;
    jmp_buf failed;
} Parser;

static Function *instantiate(Parser *p, Expr *call, Function *definition, GenericBody *body,
                             Member *types, bool callbacks);
static Function *generic_function_reference(Parser *p, const Scope *scope, Expr *expr, Function *f);
static Member *collect_generic_type_arguments(Parser *p, const Scope *scope, Expr *call,
                                              Function *definition);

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
            perror(ATC "allocating syntax tree");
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
    if (p->token.kind == TOK_UNTERMINATED_BYTE)
        fail(p, p->token, "unterminated byte literal");
    if (p->token.kind == TOK_UNTERMINATED_RUNE)
        fail(p, p->token, "unterminated rune literal");
    return old;
}

static bool accept(Parser *p, int kind)
{
    if (p->token.kind != kind)
        return false;
    take(p);
    return true;
}

static bool accept_word(Parser *p, const char *word)
{
    if (p->token.kind != TOK_NAME || !token_is(p->token, word))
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

static bool signature_arrow_on_next_line(Parser *p, bool allow)
{
    if (!allow || p->token.kind != TOK_NEWLINE) return false;
    Lexer lookahead = p->lexer;
    Token next;
    do { next = next_token(&lookahead); } while (next.kind == TOK_NEWLINE);
    if (next.kind != TOK_ARROW) return false;
    newlines(p);
    return true;
}

static bool more_items(Parser *p, int close)
{
    bool comma = accept(p, ',');
    newlines(p);
    if (accept(p, close))
        return false;
    if (!comma) {
        char message[32];
        snprintf(message, sizeof message, "expected ',' or '%c'", close);
        fail(p, p->token, message);
    }
    return true;
}

static Expr *node(Parser *p, ExprKind kind, Token token)
{
    Expr *expr = &allocate(p)->expr;
    expr->kind = kind;
    expr->type = &i64_type;
    expr->token = token;
    expr->height = 1;
    expr->contains_assignment = kind == ASSIGN;
    expr->contains_call = kind == CALL || kind == RETURN || kind == RAISE || kind == REALLOCATE;
    return expr;
}

static void include_child(Parser *p, Expr *parent, const Expr *child)
{
    /* A lambda's body contributes nesting, but its effects occur only on a call. */
    if (parent->kind != FUNCTION_REF && parent->kind != SIZE_OF && parent->kind != ALIGN_OF) {
        parent->contains_assignment |= child->contains_assignment;
        parent->contains_call |= child->contains_call;
        if (parent->kind != RESULT_BLOCK) parent->contains_return |= child->contains_return;
        parent->contains_jump |= child->contains_jump;
    }
    if (child->height >= MAX_DEPTH)
        fail(p, parent->token, "expression is too deeply nested");
    if (parent->height <= child->height)
        parent->height = child->height + 1;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static Expr *number_literal(Parser *p, bool negative)
{
    Token t = take(p);
    if (t.kind == TOK_DECIMAL) {
        Expr *expr = node(p, REAL_LITERAL, t);
        expr->type = &native_types[N_F64].type;
        expr->value = negative ? -1 : 1;
        return expr;
    }
    unsigned base = integer_base(t.text);
    size_t first = base == 10 ? 0 : 2;
    if (first == t.length)
        fail(p, t, "expected digits after integer prefix");
    uint64_t magnitude = 0;
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : UINT64_MAX;
    uint64_t cutoff = limit / base;
    unsigned last_digit = (unsigned)(limit % base);
    size_t signed_digits = t.length;
    for (size_t i = first; i < t.length; ++i) {
        unsigned digit = (unsigned)hex_digit(t.text[i]);
        if (digit >= base) {
            char message[64];
            snprintf(message, sizeof message, "invalid digit '%c' in base-%u integer", t.text[i], base);
            t.text += i;
            fail(p, t, message);
        }
        if (magnitude > cutoff || (magnitude == cutoff && digit > last_digit)) {
            t.text += signed_digits < i ? signed_digits : i;
            fail(p, t, negative ? "integer literal exceeds I64 range" :
                                  "integer literal exceeds I64 range and U64 range");
        }
        magnitude = magnitude * base + digit;
        if (!negative && magnitude > INT64_MAX && i < signed_digits)
            signed_digits = i;
    }
    if (!negative && magnitude > INT64_MAX) {
        Expr *expr = node(p, WIDE_INTEGER, t);
        expr->magnitude = magnitude;
        return expr;
    }
    Expr *expr = node(p, LITERAL, t);
    if (magnitude > INT64_MAX)
        expr->value = INT64_MIN;
    else
        expr->value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
    return expr;
}

/* Decode one multibyte UTF-8 sequence. Check the minimum to reject overlong encodings. */
static uint32_t utf8_rune(Parser *p, Token t, const char **cursor, const char *end)
{
    const unsigned char *s = (const unsigned char *)*cursor;
    unsigned width;
    uint32_t value, minimum;
    if (*s >= 0xc2 && *s <= 0xdf) {
        width = 2; value = *s & 0x1f; minimum = 0x80;
    } else if (*s >= 0xe0 && *s <= 0xef) {
        width = 3; value = *s & 0x0f; minimum = 0x800;
    } else if (*s >= 0xf0 && *s <= 0xf4) {
        width = 4; value = *s & 0x07; minimum = 0x10000;
    } else {
        fail(p, t, "invalid UTF-8 in rune literal");
    }
    if ((size_t)(end - *cursor) < width) fail(p, t, "invalid UTF-8 in rune literal");
    for (unsigned i = 1; i < width; ++i) {
        if ((s[i] & 0xc0) != 0x80) fail(p, t, "invalid UTF-8 in rune literal");
        value = (value << 6) | (s[i] & 0x3f);
    }
    if (value < minimum) fail(p, t, "invalid UTF-8 in rune literal");
    *cursor += width;
    return value;
}

static uint32_t unicode_escape(Parser *p, Token t, const char **cursor, const char *end)
{
    const char *s = *cursor + 2; /* After \u. */
    if (s == end || *s++ != '{') fail(p, t, "expected '{' after '\\u'");
    const char *digits = s;
    uint32_t value = 0;
    while (s != end && *s != '}') {
        int digit = hex_digit(*s++);
        if (digit < 0 || s - digits > 6) fail(p, t, "expected one to six hex digits in rune escape");
        value = (value << 4) | (unsigned)digit;
    }
    if (s == digits) fail(p, t, "expected one to six hex digits in rune escape");
    if (s == end) fail(p, t, "expected '}' after rune escape");
    *cursor = s + 1;
    return value;
}

static Expr *character_literal(Parser *p)
{
    Token t = take(p);
    bool rune = t.kind == TOK_RUNE;
    const char *count_error = rune ? "rune literal must contain exactly one Unicode scalar" :
                                     "byte literal must contain exactly one byte";
    const char *s = t.text + 2;
    const char *end = t.text + t.length - 1; /* Closing quote. */
    uint32_t value;
    if (s == end) fail(p, t, count_error);
    if ((unsigned char)*s > 0x7f) {
        if (!rune) fail(p, t, count_error);
        value = utf8_rune(p, t, &s, end);
    } else if (*s != '\\') {
        value = (unsigned char)*s++;
    } else if (rune && s[1] == 'u') {
        value = unicode_escape(p, t, &s, end);
    } else if (!rune && s[1] == 'x') {
        if (end - s < 4)
            fail(p, t, "expected two hex digits after '\\x'");
        int high = hex_digit(s[2]), low = hex_digit(s[3]);
        if (high < 0 || low < 0)
            fail(p, t, "expected two hex digits after '\\x'");
        value = high * 16 + low;
        s += 4;
    } else {
        int escaped = simple_escape(s[1]);
        if (escaped < 0) fail(p, t, rune ? "unknown rune escape" : "unknown byte escape");
        value = (unsigned)escaped;
        s += 2;
    }
    if (s != end) fail(p, t, count_error);
    if (value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
        fail(p, t, "rune literal is outside the Unicode scalar range");
    Expr *expr = node(p, LITERAL, t);
    expr->type = rune ? &rune_type : &u8_type;
    expr->value = value;
    return expr;
}

static Expr *expression(Parser *p, int minimum, unsigned depth);
/* In a control header the colon following a propagated call opens its suite.
   Parentheses can enclose a handler expression with its own colon. */
static Expr *parse_context_expression(Parser *p, unsigned depth, bool header)
{
    bool outer = p->header_expression;
    p->header_expression = header;
    Expr *expr = expression(p, 1, depth);
    p->header_expression = outer;
    return expr;
}

static TypeRef parse_single_type(Parser *p, bool *binding_writable);
static TypeRef parse_storage_type(Parser *p, bool *binding_writable);
static Expr *block_if(Parser *p, Token header, unsigned depth);
static Expr *block_match(Parser *p, Token header, unsigned depth);
static void parse_arms(Parser *p, Expr *expr, Match *match, Token header, unsigned depth);

/* Angle brackets inside a type query belong to the expression, which
   may contain comparisons or a second generic call. */
static bool skip_generic_angles(Lexer *peek)
{
    unsigned parens = 0;
    bool query = false;
    for (size_t i = 0; i < MAX_DEPTH; ++i) {
        Token t = next_token(peek);
        if (t.kind == TOK_END || t.kind == TOK_NEWLINE) return false;
        if (parens) {
            if (t.kind == '(') ++parens;
            if (t.kind == ')') --parens;
            continue;
        }
        if (t.kind == '<') return false;
        if (t.kind == '>') return true;
        if (query && t.kind == '(') ++parens;
        query = type_query_name(t);
    }
    return false;
}

static bool generic_reference_follows(Token t)
{
    switch (t.kind) {
    case '(': case ')': case ']': case '}': case ',': case ';': case '=': case TOK_BIND:
    case '+': case '-': case '*': case '/': case '%': case '&': case '|': case '^':
    case '?': case '!': case TOK_EQ: case TOK_NE: case TOK_LE: case TOK_GE:
    case '<': case '>': case TOK_IF: case TOK_UNLESS: case TOK_ELSE:
    case TOK_NEWLINE: case TOK_END:
        return true;
    default:
        return false;
    }
}

static bool generic_suffix(Lexer peek)
{
    if (!skip_generic_angles(&peek)) return false;
    return generic_reference_follows(next_token(&peek));
}

static Expr *primary(Parser *p, unsigned depth);

static Member *parse_generic_arguments(Parser *p, unsigned depth)
{
    Member *arguments = NULL, **tail = &arguments;
    newlines(p);
    if (accept(p, '>')) fail(p, p->token, "generic specialization needs at least one type argument");
    do {
        Member *argument = *tail = &allocate(p)->member;
        Lexer peek = p->lexer;
        if (type_query_name(p->token) && next_token(&peek).kind == '(')
            argument->type_query = primary(p, depth);
        else argument->type = parse_storage_type(p, NULL);
        tail = &argument->next;
    } while (more_items(p, '>'));
    return arguments;
}

static Expr *conditional(Parser *p, Token header)
{
    Expr *expr = node(p, CONDITIONAL, header);
    expr->branch = &allocate(p)->branch;
    return expr;
}

/* Both 'not' and 'unless' negate their complete parsed operand. */
static Expr *logical_condition(Parser *p, Token keyword, Expr *operand)
{
    if (keyword.kind == TOK_IF)
        return operand;
    Expr *expr = node(p, LOGICAL_NOT, keyword);
    expr->operands.right = operand;
    include_child(p, expr, operand);
    return expr;
}

static void link_statement(Body *body, Statement *s)
{
    if (body->last)
        body->last->next = s;
    else
        body->first = s;
    body->last = s;
}

static Statement *append_statement(Parser *p, Body *body)
{
    Statement *s = &allocate(p)->statement;
    link_statement(body, s);
    return s;
}

static Expr *items(Parser *p, Expr *parent, int close, unsigned depth)
{
    Expr *first = NULL;
    Expr **tail = &first;
    newlines(p);
    if (!accept(p, close)) {
        do {
            if (parent->kind == CALL) {
                if (parent->call.spread.kind) fail(p, p->token, "a spread must be the last argument");
                if (p->token.kind == TOK_SPREAD)
                    parent->call.spread = take(p);
            }
            Token label = {0};
            Lexer lookahead = p->lexer;
            if (parent->kind != ARRAY_LITERAL && p->token.kind == TOK_NAME && next_token(&lookahead).kind == '=') {
                if (parent->kind == CALL)
                    fail(p, p->token, "function arguments are positional");
                label = take(p);
                take(p);
            }
            Expr *item = parse_context_expression(p, depth + 1, false);
            item->label = label;
            include_child(p, parent, item);
            if (parent->kind == ARRAY_LITERAL)
                ++parent->array.length;
            *tail = item;
            tail = &item->next_argument;
        } while (more_items(p, close));
    }
    return first;
}

static bool starts_lambda(Token first, Lexer peek);
static Expr *lambda_expression(Parser *p, unsigned depth);

static Member *find_member(Member *members, Token name);

static Member *type_parameter(Parser *p, Token name)
{
    Member *member = find_member(p->parsing_types, name);
    return member && member->compile_time ? member : NULL;
}

static Token configured_namespace(Parser *p, Token dollar);
static SourceFile *configured_source(SourceFile *owner, Token name);
static Token local_namespace(Parser *p, Token first);

static bool path_namespace(Token name)
{
    return name.kind == LOCAL_NAMESPACE_TOKEN || (name.length && name.text[0] == '$');
}

static TypeRef configured_name(Parser *p)
{
    Token dollar = expect(p, '$', "expected '$'");
    Token space = configured_namespace(p, dollar);
    expect(p, '.', "expected '.' after a configured module name");
    NamePart *qualifier = &allocate(p)->name_part;
    qualifier->name = space;
    return (TypeRef){.name = expect(p, TOK_NAME, "expected a module member"), .qualifiers = qualifier};
}

static TypeRef qualified_type_name(Parser *p, Token first)
{
    Token space = local_namespace(p, first);
    TypeRef type = {.name = space.text ? space : first};
    NamePart **tail = &type.qualifiers;
    while (accept(p, '.')) {
        *tail = &allocate(p)->name_part;
        (*tail)->name = type.name;
        tail = &(*tail)->next;
        type.name = expect(p, TOK_NAME, "expected a type name after '.'");
    }
    if (!type.qualifiers) type.type_argument = type_parameter(p, first);
    return type;
}

static TypeRef parse_named_type(Parser *p, const char *message)
{
    if (p->token.kind == '$') {
        TypeRef type = configured_name(p);
        NamePart **tail = &type.qualifiers->next;
        while (accept(p, '.')) {
            *tail = &allocate(p)->name_part;
            (*tail)->name = type.name;
            tail = &(*tail)->next;
            type.name = expect(p, TOK_NAME, "expected a type name after '.'");
        }
        return type;
    }
    return qualified_type_name(p, expect(p, TOK_NAME, message));
}

static Expr *name_of(Parser *p, Token keyword)
{
    expect(p, '(', "expected '(' after nameof");
    newlines(p);
    TypeNameLiteral *name = &allocate(p)->type_name_literal;
    name->operand = parse_named_type(p, "nameof requires a named type");
    newlines(p);
    expect(p, ')', "expected ')' after the named type in nameof");
    name->literal = node(p, TEXT_LITERAL, keyword);
    name->literal->type = &text_type;
    name->file = p->file;
    name->next = p->type_names;
    p->type_names = name;
    return name->literal;
}

static Expr *memory_expression(Parser *p, ExprKind kind, Token name, unsigned depth)
{
    Expr *expr = node(p, kind, name);
    take(p); /* '(' */
    newlines(p);
    expr->memory.operand = parse_context_expression(p, depth + 1, false);
    include_child(p, expr, expr->memory.operand);
    newlines(p);
    if (kind == REALLOCATE && accept(p, ',')) {
        newlines(p);
        expr->memory.count = parse_context_expression(p, depth + 1, false);
        include_child(p, expr, expr->memory.count);
        newlines(p);
    } else if (kind == REALLOCATE) {
        fail(p, p->token, "realloc requires a pointer and an element count");
    }
    expect(p, ')', "expected ')' after built-in operands");
    return expr;
}

/* The associated value is attached to a declared member, not to an ordinal
   variable. Dynamic lookup remains an index into the enum table. */
static Expr *associated_value(Parser *p)
{
    expect(p, '(', "expected '(' after valueof");
    newlines(p);
    TypeRef member = parse_named_type(p, "valueof requires a named enum member");
    newlines(p);
    expect(p, ')', "expected ')' after enum member in valueof");
    Expr *expr = node(p, ASSOCIATED, member.name);
    if (member.qualifiers) {
        if (member.qualifiers->next ||
            !(expr->associated_file = configured_source(p->file, member.qualifiers->name)))
            fail(p, member.name, "valueof requires a named enum member");
    }
    return expr;
}

static Expr *module_member_expression(Parser *p, Token first, TypeRef type, unsigned depth)
{
    if (accept(p, '{')) {
        Expr *expr = node(p, CONSTRUCT, first);
        expr->construct.type = type;
        expr->construct.items = items(p, expr, '}', depth);
        return expr;
    }
    Expr *base = node(p, NAME_REF, type.qualifiers->name);
    if (base->token.kind == LOCAL_NAMESPACE_TOKEN) base->local_path_head = first;
    Expr *member = node(p, FIELD, type.name);
    member->operands.left = base;
    include_child(p, member, base);
    return member;
}

static Expr *primary(Parser *p, unsigned depth)
{
    Token t = p->token;
    if (accept(p, '?')) {
        if (!p->initializer)
            fail(p, t, "a placeholder requires a local initializer");
        Token name = expect(p, TOK_NAME, "expected a placeholder name after '?'");
        Placeholder *input = &allocate(p)->placeholder;
        input->use = node(p, NAME_REF, name);
        input->next = p->initializer->inputs;
        p->initializer->inputs = input;
        return input->use;
    }
    if (t.kind == TOK_BYTE || t.kind == TOK_RUNE)
        return character_literal(p);
    if (accept(p, TOK_TEXT)) {
        Expr *expr = node(p, TEXT_LITERAL, t);
        expr->text.spelling = t;
        expr->text.length = 1; /* Include the trailing NUL in an inline copy. */
        for (size_t i = 1; i + 1 < t.length; ++i) {
            ++expr->text.length;
            if (t.text[i] == '\\' && simple_escape(t.text[++i]) < 0)
                fail(p, t, "unknown string escape");
        }
        expr->type = &text_type;
        return expr;
    }
    if (t.kind == '$') {
        TypeRef type = configured_name(p);
        return module_member_expression(p, t, type, depth);
    }
    if (t.kind == '~') {
        Lexer peek = p->lexer;
        if (next_token(&peek).kind == '$') {
            Expr *expr = node(p, TYPE_PATTERN, t);
            expr->pattern = parse_single_type(p, NULL);
            return expr;
        }
    }
    if (t.kind == TOK_INTEGER || t.kind == TOK_DECIMAL)
        return number_literal(p, false);
    if (accept(p, TOK_TRUE) || accept(p, TOK_FALSE)) {
        Expr *expr = node(p, LITERAL, t);
        expr->value = t.kind == TOK_TRUE;
        expr->type = &bool_type;
        return expr;
    }
    if (accept(p, TOK_IF) || accept(p, TOK_UNLESS))
        return block_if(p, t, depth);
    if (accept(p, TOK_MATCH))
        return block_match(p, t, depth);
    if (t.kind == TOK_ELSE)
        fail(p, t, "unexpected else");
    if (t.kind == TOK_ELIF)
        fail(p, t, "elif must align with an earlier if or unless block");
    if (accept(p, '[')) {
        Expr *array = node(p, ARRAY_LITERAL, t);
        array->array.items = items(p, array, ']', depth);
        return array;
    }
    if (t.kind == '(' && starts_lambda(p->token, p->lexer))
        return lambda_expression(p, depth);
    if (accept(p, '(')) {
        Expr *inner = parse_context_expression(p, depth + 1, false);
        expect(p, ')', "expected ')'");
        inner->grouped = true;
        return inner;
    }
    TypeRef type = {0};
    if (t.kind == TOK_NAME || t.kind == '~') {
        Lexer peek = p->lexer;
        Token next = t.kind == TOK_NAME ? next_token(&peek) : t;
        while (next.kind == '.' && next_token(&peek).kind == TOK_NAME)
            next = next_token(&peek);
        /* A tilde or empty brackets in any layer unambiguously denote a type. */
        Token layer = next;
        bool slice = false;
        while (layer.kind == '@' || (layer.kind == '[' && next_token(&peek).kind == ']')) {
            slice |= layer.kind == '[';
            layer = next_token(&peek);
        }
        if (layer.kind == '~' || slice) {
            Expr *target = node(p, TYPE_PATTERN, t);
            target->pattern = parse_single_type(p, NULL);
            return target;
        }
        take(p);
        if (p->token.kind == '.') {
            Token space = local_namespace(p, t);
            if (space.text) {
                expect(p, '.', "expected '.' before a module member");
                NamePart *qualifier = &allocate(p)->name_part;
                qualifier->name = space;
                TypeRef member = {.name = expect(p, TOK_NAME, "expected a module member"), .qualifiers = qualifier};
                return module_member_expression(p, t, member, depth);
            }
        }
        if (p->token.kind == '(') {
            if (token_is(t, "valueof")) return associated_value(p);
            if (token_is(t, "realloc")) return memory_expression(p, REALLOCATE, t, depth);
            if (token_is(t, "typeof")) return memory_expression(p, TYPE_OF, t, depth);
            if (token_is(t, "paramsof")) return memory_expression(p, PARAMS_OF, t, depth);
            if (token_is(t, "fieldsof")) return memory_expression(p, FIELDS_OF, t, depth);
            if (token_is(t, "nameof")) {
                Lexer peek = p->lexer;
                if (next_token(&peek).kind == ')') fail(p, t, "nameof requires a named type");
                return memory_expression(p, NAME_OF, t, depth);
            }
            if (token_is(t, "alignof")) return memory_expression(p, ALIGN_OF, t, depth);
            if (token_is(t, "sizeof")) return memory_expression(p, SIZE_OF, t, depth);
        }
        if (next.kind != '{') {
            Expr *ref = node(p, NAME_REF, t);
            ref->type_argument = type_parameter(p, t);
            return ref;
        }
        type = qualified_type_name(p, t);
    }
    if (accept(p, '{')) {
        Expr *value = node(p, CONSTRUCT, t);
        value->construct.type = type;
        value->construct.items = items(p, value, '}', depth);
        return value;
    }
    fail(p, t, "expected an expression");
}

enum { PREC_ASSIGN = 1, PREC_IF, PREC_OR, PREC_AND, PREC_NOT, PREC_BIT_OR, PREC_BIT_XOR, PREC_BIT_AND,
       PREC_EQUALITY, PREC_RELATION, PREC_SHIFT, PREC_SUM, PREC_PRODUCT,
       PREC_POSTFIX, PREC_PREFIX_DEREF };

static Expr *dereference(Parser *p, Token op, Expr *pointer)
{
    Expr *expr = node(p, DEREFERENCE, op);
    expr->operands.right = pointer;
    include_child(p, expr, pointer);
    return expr;
}

static Expr *operand(Parser *p, int minimum, unsigned depth)
{
    Token t = p->token;
    if (depth > MAX_DEPTH)
        fail(p, t, "expression is too deeply nested");
    if (minimum <= PREC_NOT && accept(p, TOK_NOT))
        return logical_condition(p, t, expression(p, PREC_NOT, depth + 1));
    if (accept(p, '+') || accept(p, '-') || accept(p, '&') || accept(p, '!')) {
        ExprKind kind = ARITHMETIC;
        if (t.kind == '&')
            kind = ADDRESS_OF;
        else if (t.kind == '!')
            kind = BITWISE;
        else if (p->token.kind == TOK_INTEGER || p->token.kind == TOK_DECIMAL)
            return number_literal(p, t.kind == '-');
        Expr *expr = node(p, kind, t);
        expr->operands.right = operand(p, PREC_POSTFIX, depth + 1);
        include_child(p, expr, expr->operands.right);
        return expr;
    }
    Expr *base;
    if (accept(p, '@'))
        base = dereference(p, t, operand(p, PREC_PREFIX_DEREF, depth + 1));
    else
        base = primary(p, depth);
    if (minimum > PREC_POSTFIX)
        return base;
    while (p->token.kind == '.' || p->token.kind == '@' ||
           p->token.kind == '[' || p->token.kind == '(' ||
           (p->token.kind == '<' && (base->kind == NAME_REF || base->kind == FIELD) &&
            generic_suffix(p->lexer))) {
        Token op = take(p);
        Expr *access;
        if (op.kind == '<') {
            if (base->generic_arguments)
                fail(p, op, "function specialization already has type arguments");
            base->generic_arguments = parse_generic_arguments(p, depth);
            continue;
        }
        if (op.kind == '@') {
            if (p->token.kind == '.')
                fail(p, op, "use prefix dereference before field access, as in '@p.field' or '@(expr).field'");
            base = dereference(p, op, base);
            continue;
        }
        if (op.kind == '(') {
            Expr *call = node(p, CALL, base->token);
            call->call.callee = base;
            include_child(p, call, base);
            call->call.arguments = items(p, call, ')', depth);
            if (p->token.kind == '?' || p->token.kind == '!') {
                Token suffix = take(p);
                call->call.failure_suffix = suffix.kind;
                if (!p->header_expression && (short_handler(suffix) || accept(p, ':'))) {
                    call->call.handlers = &allocate(p)->match;
                    parse_arms(p, call, call->call.handlers, call->token, depth + 1);
                }
            }
            base = call;
            continue;
        }
        if (op.kind == '[') {
            access = node(p, INDEX, op);
            newlines(p);
            access->operands.right = parse_context_expression(p, depth + 1, false);
            include_child(p, access, access->operands.right);
            newlines(p);
            if (accept_word(p, "to")) {
                access->kind = SLICE;
                newlines(p);
                if (p->token.kind != ']') {
                    access->operands.stop = parse_context_expression(p, depth + 1, false);
                    include_child(p, access, access->operands.stop);
                    newlines(p);
                }
                expect(p, ']', "expected ']' after slice end");
            } else expect(p, ']', "expected ']' after index");
        } else {
            Token field = expect(p, TOK_NAME, "expected a field name after '.'");
            access = node(p, FIELD, field);
        }
        access->operands.left = base;
        include_child(p, access, base);
        base = access;
    }
    return base;
}

static int precedence(int op)
{
    switch (op) {
    case '=': case TOK_COMPOUND_ASSIGN: return PREC_ASSIGN;
    case TOK_IF: case TOK_UNLESS: return PREC_IF;
    case TOK_OR: return PREC_OR;
    case TOK_AND: return PREC_AND;
    case '|': return PREC_BIT_OR;
    case '^': return PREC_BIT_XOR;
    case '&': return PREC_BIT_AND;
    case TOK_EQ: case TOK_NE: return PREC_EQUALITY;
    case '<': case '>': case TOK_LE: case TOK_GE: case TOK_IS: return PREC_RELATION;
    case TOK_SHL: case TOK_SHR: return PREC_SHIFT;
    case '+': case '-': return PREC_SUM;
    case '*': case '/': case '%': return PREC_PRODUCT;
    default: return 0;
    }
}

static bool ungrouped_comparison(const Expr *expr)
{
    return !expr->grouped && (expr->kind == COMPARE || expr->kind == TYPE_TEST);
}

static Expr *expression(Parser *p, int minimum, unsigned depth)
{
    Expr *left = operand(p, minimum, depth);
    for (;;) {
        if (p->token.kind == TOK_BIND)
            fail(p, p->token, "':=' starts a declaration and cannot be used in an expression");
        int level = precedence(p->token.kind);
        if (level < minimum)
            return left;
        Token op = take(p);
        if (level == PREC_IF) {
            Expr *expr = conditional(p, op);
            append_statement(p, &expr->branch->yes)->expr = left;
            include_child(p, expr, left);
            expr->branch->condition = logical_condition(p, op, expression(p, level + 1, depth + 1));
            include_child(p, expr, expr->branch->condition);
            if (accept(p, TOK_ELSE)) {
                Expr *no = expression(p, level, depth + 1);
                append_statement(p, &expr->branch->no)->expr = no;
                include_child(p, expr, no);
            }
            left = expr;
            continue;
        }
        if (op.kind == TOK_IS) {
            if (ungrouped_comparison(left))
                fail(p, op, "chained comparisons require parentheses in this compiler");
            Expr *test = node(p, TYPE_TEST, op);
            Expr *pattern = node(p, TYPE_PATTERN, p->token);
            pattern->pattern = parse_single_type(p, NULL);
            test->operands.left = left;
            test->operands.right = pattern;
            include_child(p, test, left);
            left = test;
            continue;
        }
        Expr *right = expression(p, level + 1, depth + 1);
        if (op.kind == TOK_AND || op.kind == TOK_OR) {
            Expr *expr = conditional(p, op);
            expr->branch->condition = left;
            append_statement(p, &expr->branch->yes)->expr = right;
            include_child(p, expr, left);
            include_child(p, expr, right);
            left = expr;
            continue;
        }
        ExprKind kind = ARITHMETIC;
        if ((level >= PREC_BIT_OR && level <= PREC_BIT_AND) || level == PREC_SHIFT)
            kind = BITWISE;
        if (level == PREC_EQUALITY || level == PREC_RELATION) {
            if (ungrouped_comparison(left) || ungrouped_comparison(right))
                fail(p, op, "chained comparisons require parentheses in this compiler");
            kind = COMPARE;
        }
        if (level == PREC_ASSIGN) {
            if (left->contains_assignment || right->contains_assignment)
                fail(p, op, "assignments cannot be nested");
            if (left->kind != NAME_REF && left->kind != FIELD && left->kind != INDEX && left->kind != DEREFERENCE)
                fail(p, op, "expected a writable name, field, array element, or dereference on the left of an assignment");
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

/* T[] alone is an array with an inferred length. A following '@' makes it a slice. */
static bool slice_layer(const Parser *p)
{
    if (p->token.kind != '[') return false;
    Lexer peek = p->lexer;
    if (next_token(&peek).kind != ']') return false;
    int next = next_token(&peek).kind;
    return next == '@' || (next == '~' && next_token(&peek).kind == '@');
}

/* A tilde qualifies the layer immediately after it: the named type or the pointer. */
static TypeRef parse_single_type(Parser *p, bool *binding_writable)
{
    Token qualifier = p->token;
    bool writable = accept(p, '~');
    if (p->token.kind == '@')
        fail(p, p->token, "pointer types use postfix '@' (write T@ or ~T@)");
    TypeRef type = parse_named_type(p, "expected a type name");
    PointerLayer **tail = &type.pointers;
    while (p->token.kind == '~' || p->token.kind == '@' || slice_layer(p)) {
        PointerLayer *layer = *tail = &allocate(p)->pointer_layer;
        layer->access = writable ? WRITE_POINTER : READ_POINTER;
        if (accept(p, '[')) {
            take(p);
            layer->slice = true;
        }
        tail = &layer->next;
        qualifier = p->token;
        writable = accept(p, '~');
        expect(p, '@', "expected '@' after pointer qualifier '~'");
    }
    if (binding_writable)
        *binding_writable = writable;
    else if (writable)
        fail(p, qualifier, "binding mutability is not allowed in this type");
    return type;
}

static TypeRef parse_storage_type(Parser *p, bool *binding_writable)
{
    TypeRef first = parse_single_type(p, binding_writable);
    TypeRef *part = &first;
    while (accept(p, '|')) {
        newlines(p);
        part = part->next = &allocate(p)->ref;
        *part = parse_single_type(p, NULL);
    }
    return first;
}

static TypeRef parse_result_type(Parser *p)
{
    TypeRef result = parse_storage_type(p, NULL);
    if (p->token.kind == '[')
        fail(p, p->token, "array return types are not supported yet");
    return result;
}

static Type *builtin_type(Token name)
{
    if (token_is(name, "Type")) return &meta_type;
    if (token_is(name, "Structure")) return &structure_parameter_type;
    if (token_is(name, "Void")) return &void_type;
    if (token_is(name, "CBool")) return &bool_type;
    for (size_t i = 0; i < N_COUNT; ++i) {
        NativeType *n = &native_types[i];
        if (same_name(name, n->type.name) || (n->at_name && token_is(name, n->at_name)))
            return &n->type;
    }
    if (token_is(name, "ordinal")) return &ordinal_type;
    if (token_is(name, "enum")) return &range_type;
    if (token_is(name, "U8")) return &u8_type;
    if (same_name(name, rune_type.name)) return &rune_type;
    if (same_name(name, i64_type.name))
        return &i64_type;
    if (same_name(name, bool_type.name))
        return &bool_type;
    return NULL;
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
        if (same_name(s->type.name, name))
            return s;
    return NULL;
}

static TypeAlias *find_alias(SourceFile *file, Token name)
{
    for (TypeAlias *a = file->aliases; a; a = a->next)
        if (same_name(a->name, name))
            return a;
    return NULL;
}

static Function *find_function(SourceFile *file, Token name)
{
    for (Function *f = file->functions; f && f->name.kind == TOK_NAME; f = f->next)
        if (same_name(f->name, name))
            return f;
    return NULL;
}

static RangeTable *file_table(Parser *p, SourceFile *file, Token name);
static RangeEntry *file_entry(Parser *p, SourceFile *file, Token name, RangeTable **owner);

static Import *find_import(SourceFile *file, Token name) {
    for (Import *i = file->imports; i; i = i->next)
        if (i->name.kind == name.kind && same_name(i->name, name))
            return i;
    return NULL;
}

static SourceFile *configured_source(SourceFile *owner, Token name)
{
    Import *edge = find_import(owner, name);
    if (!edge || (!path_namespace(name) && (!edge->path_import || edge->member.text || edge->selection.text)))
        return NULL;
    edge->used = true;
    return edge->source;
}

static Statement *find_global(SourceFile *file, Token name)
{
    for (Statement *s = file->bindings.first; s; s = s->next)
        if (same_name(s->name, name)) return s;
    for (Statement *s = file->header_values.first; s; s = s->next)
        if (same_name(s->name, name)) return s;
    return NULL;
}

static bool file_name_taken(SourceFile *file, Token name)
{
    return find_alias(file, name) || find_structure(file, name) ||
           find_function(file, name) || find_import(file, name) || find_global(file, name);
}

/* Only the legacy root.at syntax implicitly re-exports imports. */
static Import *visible_import(SourceFile *file, Token name, bool qualified)
{
    Import *import = !qualified || file->package_root ? find_import(file, name) : NULL;
    if (qualified && import && import->path_import) return NULL;
    if (import) import->used = true;
    return import;
}

/* Follow re-exports after every source file has been parsed. Declaration-only
   file cycles are fine. A cycle of aliases with no declaration is an error. */
static void resolve_import(Parser *p, Import *root)
{
    for (Import *i = root; i; ) {
        if (!i->pending && !i->selection.text) {
            Import *parent = i->parent;
            i->parent = NULL;
            i = parent;
            continue;
        }
        p->file = i->owner;
        NamePart *part = i->pending;
        Token name = part ? part->name : i->selection;
        Import *export = visible_import(i->file, name, true);
        if (export && (export->pending || export->selection.text)) {
            if (export == root || export->parent)
                fail(p, name, "cyclic import alias");
            export->parent = i;
            i = export;
            continue;
        }
        if (export) {
            i->file = export->file;
            i->member = export->member;
        } else {
            if (!find_function(i->file, name) && !find_alias(i->file, name) &&
                !find_structure(i->file, name) && !find_global(i->file, name) &&
                !(i->path_import && (file_table(p, i->file, name) || file_entry(p, i->file, name, NULL)))) {
                source_error(i->owner->path, name, "unknown name in import");
                fprintf(stderr, ATC "selected module is %s\n", i->file->path);
                if (i->sole_path.text)
                    fprintf(stderr, ATC "to import the whole module, use 'import * as %.*s from %.*s'\n",
                            (int)name.length, name.text, (int)i->sole_path.length, i->sole_path.text);
                longjmp(p->failed, 1);
            }
            i->member = name;
        }
        if (part) {
            if (i->member.text)
                fail(p, name, "expected a module in import path; use ':' to select a declaration");
            i->pending = part->next;
        } else {
            i->selection = (Token){0};
        }
        if (i->member.text && builtin_type(i->name) &&
            (find_structure(i->file, i->member) || find_alias(i->file, i->member)))
            fail(p, i->name, "imported type name conflicts with a built-in type");
    }
}

static void follow_import(SourceFile **file, Token *name, bool qualified)
{
    Import *import = visible_import(*file, *name, qualified);
    if (import) {
        *file = import->file;
        *name = import->member;
    }
}

/* Value aliases are normalized during declaration resolution. They keep the
   original function or storage identity, rather than introducing a binding. */
static void follow_value_alias(SourceFile **file, Token *name)
{
    if (!(*file)->has_value_aliases) return;
    TypeAlias *alias = find_alias(*file, *name);
    if (alias && alias->value_file) {
        *file = alias->value_file;
        *name = alias->value_name;
    }
}

static Loop *parse_loop(Parser *p, unsigned depth);

static ArrayDimension *parse_dimensions(Parser *p, unsigned depth, bool field)
{
    ArrayDimension *dimensions = NULL;
    while (accept(p, '[')) {
        ArrayDimension *d = &allocate(p)->dimension;
        d->outer = dimensions;
        newlines(p);
        if (p->token.kind == ']') {
            if (field) fail(p, p->token, "array fields require an explicit length for every dimension");
            if (dimensions) fail(p, p->token, "inner array dimensions require an explicit length");
        } else {
            d->length = expression(p, 1, depth + 1);
            newlines(p);
        }
        expect(p, ']', "expected ']' after array length");
        dimensions = d;
    }
    if (dimensions && p->token.kind == '@')
        fail(p, p->token, "pointers to whole arrays are not supported yet");
    return dimensions;
}

static bool starts_binding(Parser *p)
{
    if (p->token.kind != TOK_NAME) return false;
    Lexer lookahead = p->lexer;
    int next = next_token(&lookahead).kind;
    return next == TOK_BIND || next == ':';
}

static bool ends_declaration(Token t)
{
    return t.kind == TOK_NEWLINE || t.kind == TOK_END || t.kind == ';';
}

static void parse_binding(Parser *p, Body *body, unsigned depth)
{
    Statement *s = &allocate(p)->statement;
    s->name = take(p);
    if (accept(p, ':')) {
        s->type = parse_storage_type(p, &s->writable);
        s->dimensions = parse_dimensions(p, depth, false);
        if (body == &p->file->bindings && has_header(p->file) && ends_declaration(p->token)) {
            if (s->writable || s->dimensions)
                fail(p, s->name, "a C header value requires a read-only binding of non-array type");
            s->header_value = true;
            link_statement(&p->file->header_values, s);
            return;
        }
    }
    expect(p, TOK_BIND, "expected ':=' in binding");
    link_statement(body, s);
    Statement *outer = p->initializer;
    p->initializer = body == &p->file->bindings ? NULL : s;
    s->expr = parse_context_expression(p, depth, false);
    p->initializer = outer;
}

static void parse_statement(Parser *p, Body *body, unsigned depth) {
    if (starts_binding(p)) {
        parse_binding(p, body, depth);
        return;
    }
    Statement *s = append_statement(p, body);
    if (p->token.kind == TOK_WHILE || p->token.kind == TOK_DO || p->token.kind == TOK_FOR) {
        s->loop = parse_loop(p, depth + 1);
        return;
    }
    Token keyword = p->token;
    if (accept(p, TOK_RETURN)) {
        if (!p->return_block)
            fail(p, keyword, "return requires a function or lambda");
        Expr *exit = s->expr = node(p, RETURN, keyword);
        exit->contains_return = true;
        exit->returned.next = p->return_block->sites;
        p->return_block->sites = exit;
        int next = p->token.kind;
        if (next == TOK_NEWLINE || next == TOK_END || next == ';' ||
            next == ',' || next == ')' || next == ']' || next == '}') {
            exit->returned.value = node(p, LITERAL, keyword);
            exit->returned.value->type = &void_type;
        } else {
            exit->returned.value = parse_context_expression(p, depth + 1, false);
            include_child(p, exit, exit->returned.value);
        }
        return;
    }
    if (accept(p, TOK_BREAK) || accept(p, TOK_CONTINUE)) {
        bool leaves = keyword.kind == TOK_BREAK;
        if (!p->loop)
            fail(p, keyword, leaves ? "break requires a loop in the same function or lambda" :
                                      "continue requires a loop in the same function or lambda");
        s->expr = node(p, JUMP, keyword);
        s->expr->contains_jump = true;
        if (leaves) p->loop->breaks = true;
        else if (!p->loop->first_continue.text) p->loop->first_continue = keyword;
        return;
    }
    if (accept(p, TOK_ASSERT)) {
        s->expr = node(p, ASSERT, keyword);
        Token first = p->token, last = first;
        Lexer scan = p->lexer;
        Expr *condition = s->expr->operands.right = parse_context_expression(p, depth + 1, false);
        if (condition->contains_assignment)
            fail(p, condition->token, "an assertion cannot assign, because only test builds evaluate it");
        for (Token t = first; t.text < p->token.text; t = next_token(&scan))
            if (t.kind != TOK_NEWLINE) last = t;
        s->expr->label = (Token){.text = first.text, .length = (size_t)(last.text + last.length - first.text)};
        include_child(p, s->expr, condition);
        return;
    }
    if (accept(p, TOK_THROW) || accept(p, TOK_PANIC)) {
        s->expr = node(p, RAISE, keyword);
        s->expr->raised.payload = parse_context_expression(p, depth + 1, false);
        include_child(p, s->expr, s->expr->raised.payload);
        return;
    }
    s->expr = parse_context_expression(p, depth, false);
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

static RangeTable *find_table(Parser *p, Token name)
{
    if (p->file->path_imports) return file_table(p, p->file, name);
    for (RangeTable *t = p->unit->program.tables; t; t = t->next)
        if (t->file->package == p->file->package && same_name(t->key_type.name, name))
            return t;
    return NULL;
}

static RangeEntry *find_entry(Parser *p, Token name, RangeTable **owner)
{
    if (p->file->path_imports) return file_entry(p, p->file, name, owner);
    for (RangeTable *t = p->unit->program.tables; t; t = t->next) {
        if (t->file->package != p->file->package) continue;
        for (RangeEntry *e = t->entries; e; e = e->next)
            if (same_name(e->name, name)) {
                if (owner) *owner = t;
                return e;
            }
    }
    return NULL;
}

static RangeTable *file_table(Parser *p, SourceFile *file, Token name)
{
    for (RangeTable *t = p->unit->program.tables; t; t = t->next)
        if (t->file == file && same_name(t->key_type.name, name))
            return t;
    return NULL;
}

static RangeEntry *file_entry(Parser *p, SourceFile *file, Token name, RangeTable **owner)
{
    for (RangeTable *t = p->unit->program.tables; t; t = t->next)
        if (t->file == file)
            for (RangeEntry *e = t->entries; e; e = e->next)
                if (same_name(e->name, name)) {
                    if (owner) *owner = t;
                    return e;
                }
    return NULL;
}

static bool has_alternative(const Alternative *list, Type *type)
{
    for (; list; list = list->next)
        if (list->type == type)
            return true;
    return false;
}

static void add_alternative(Parser *p, Alternative **list, Type *type)
{
    Alternative *item = &allocate(p)->alternative;
    item->type = type;
    item->next = *list;
    *list = item;
}

static void include_type_depth(Parser *p, Type *container, const Type *member)
{
    if (container->depth <= member->depth)
        container->depth = member->depth + 1;
    if (p->max_type_depth < container->depth)
        p->max_type_depth = container->depth;
}

/* Intern sets across files and enum declarations, independent of spelling order. */
static Type *variant_type(Parser *p, Alternative *list)
{
    Program *program = &p->unit->program;
    for (Type *v = program->variants; v; v = v->next) {
        Alternative *a = list, *b = v->alternatives;
        while (a && b && has_alternative(v->alternatives, a->type)) {
            a = a->next;
            b = b->next;
        }
        if (!a && !b)
            return v;
    }
    Type *v = &allocate(p)->type;
    v->name = (Token){.text = "variant", .length = 7};
    v->alternatives = list;
    v->next = program->variants;
    v->variant_id = v->next ? v->next->variant_id + 1 : 1;
    program->variants = v;
    for (Alternative *a = list; a; a = a->next) {
        include_type_depth(p, v, a->type);
        if (!value_tag(a->type))
            a->type->tag = TAG_FIRST_USER + p->next_tag++;
        if (value_tag(a->type) >= TAG_NATIVE)
            v->custom_layout = true;
    }
    return v;
}

static Type *table_value_type(Parser *p, unsigned tags)
{
    if (tags == RANGE_INTEGER) return &i64_type;
    if (tags == RANGE_BOOL) return &bool_type;
    if (tags == RANGE_TEXT) return &text_type;
    if (!p->range_values[tags]) {
        Alternative *list = NULL;
        if (tags & RANGE_INTEGER) add_alternative(p, &list, &i64_type);
        if (tags & RANGE_BOOL) add_alternative(p, &list, &bool_type);
        if (tags & RANGE_TEXT) add_alternative(p, &list, &text_type);
        p->range_values[tags] = variant_type(p, list);
    }
    return p->range_values[tags];
}

static void check_package_name(Parser *p, Token name)
{
    if (find_table(p, name) || find_entry(p, name, NULL))
        fail(p, name, "enum name already in use in this package");
}

static void check_table_name(Parser *p, Token name)
{
    if (builtin_type(name))
        fail(p, name, "enum name already in use in this package");
    check_package_name(p, name);
}

static int64_t table_integer(Parser *p)
{
    bool negative = accept(p, '-');
    if (!negative) accept(p, '+');
    if (p->token.kind != TOK_INTEGER)
        fail(p, p->token, "expected an integer literal in enum declaration");
    Expr *value = number_literal(p, negative);
    if (value->kind == WIDE_INTEGER) fail(p, value->token, "integer literal exceeds I64 range");
    return value->value;
}

static void range_definition(Parser *p, ptrdiff_t top_indent)
{
    take(p);
    Token name = expect(p, TOK_NAME, "expected an enum name");
    check_table_name(p, name);
    RangeTable *t = &allocate(p)->table;
    t->file = p->file;
    t->key_type.name = name;
    t->key_type.keys = t;
    t->table_type.name = range_type.name;
    t->table_type.table = t;
    t->next = p->unit->program.tables;
    t->id = t->next ? t->next->id + 1 : 1;
    p->unit->program.tables = t;
    bool bounded = accept_word(p, "from");
    int64_t stop = 0;
    t->step = 1;
    if (bounded) {
        t->start = table_integer(p);
        if (!accept_word(p, "to")) fail(p, p->token, "expected 'to' after range start");
        stop = table_integer(p);
        if (accept_word(p, "by")) t->step = table_integer(p);
        if (!t->step) fail(p, name, "enum step must be nonzero");
    }
    expect(p, ':', "expected ':' after enum header");
    bool indented = accept(p, TOK_NEWLINE);
    newlines(p);
    ptrdiff_t indent = column(p->token);
    if (indented && indent <= top_indent)
        fail(p, p->token, "expected an indented enum member");
    int64_t key = t->start;
    unsigned tags = 0;
    RangeEntry **tail = &t->entries;
    for (;;) {
        Token member = expect(p, TOK_NAME, "expected an enum member name");
        check_table_name(p, member);
        if (t->count) {
            if ((t->step > 0 && key > INT64_MAX - t->step) ||
                (t->step < 0 && key < INT64_MIN - t->step))
                fail(p, member, "enum key overflows I64");
            key += t->step;
        }
        if (bounded && (t->step > 0 ? key >= stop : key <= stop))
            fail(p, member, "enum member exceeds the declared bounds");
        RangeEntry *e = *tail = &allocate(p)->entry;
        tail = &e->next;
        e->name = member;
        e->key = key;
        e->slot = t->count++;
        if (accept(p, '=')) {
            if (token_is(p->token, "nameof"))
                e->value = name_of(p, take(p));
            else if (p->token.kind == TOK_TEXT || p->token.kind == TOK_TRUE || p->token.kind == TOK_FALSE)
                e->value = primary(p, 1);
            else {
                e->value = node(p, LITERAL, p->token);
                e->value->value = table_integer(p);
            }
        } else {
            e->value = node(p, LITERAL, member);
            e->value->value = key;
        }
        tags |= value_tag(e->value->type);
        if (end_statement(p)) {
            if (!indented || p->token.kind == TOK_END || column(p->token) < indent)
                break;
            if (column(p->token) > indent)
                fail(p, p->token, "unexpected indentation in enum");
        }
    }
    t->value_type = table_value_type(p, tags);
}

static Structure *structure_definition(Parser *p, ptrdiff_t top_indent, bool native)
{
    take(p);
    Token name = expect(p, TOK_NAME, "expected a structure name");
    if (builtin_type(name) || file_name_taken(p->file, name))
        fail(p, name, "structure name already in use");
    Structure *s = &allocate(p)->structure;
    s->type.name = name;
    s->type.record = s;
    s->native = native;
    if (native && !has_header(p->file)) fail(p, name, "a native record requires a C header binding module");
    s->file = p->file;
    expect(p, ':', "expected ':' after structure name");
    bool indented = accept(p, TOK_NEWLINE);
    newlines(p);
    if (p->token.kind == TOK_END || (indented && column(p->token) <= top_indent))
        fail(p, p->token, "expected a structure field");
    ptrdiff_t indent = column(p->token);
    Member **tail = &s->fields;
    for (;;) {
        Token field = expect(p, TOK_NAME, "expected a field name");
        if (find_member(s->fields, field))
            fail(p, field, "duplicate field name");
        expect(p, ':', "expected ':' after field name");
        Member *m = &allocate(p)->member;
        m->name = field;
        m->type = parse_storage_type(p, &m->writable);
        m->dimensions = parse_dimensions(p, 0, true);
        if (native && m->dimensions) fail(p, field, "native array fields cannot be bound by value");
        if (p->token.kind == '=') {
            if (native) fail(p, p->token, "a native record cannot declare field defaults");
            take(p);
            m->initial = &allocate(p)->statement;
            m->initial->name = field;
            m->initial->module_storage = true;
            m->initial->expr = parse_context_expression(p, 1, false);
        }
        *tail = m;
        tail = &m->next;
        if (!end_statement(p))
            continue;
        if (!indented || p->token.kind == TOK_END || column(p->token) < indent)
            break;
        if (column(p->token) > indent)
            fail(p, p->token, "unexpected indentation in structure");
    }
    return s;
}

/* Leave the last newline for the surrounding statement or its else clause. */
static Token after_newlines(const Parser *p)
{
    Lexer peek = p->lexer;
    Token next = p->token;
    while (next.kind == TOK_NEWLINE)
        next = next_token(&peek);
    return next;
}

static void parse_suite(Parser *p, Body *body, ptrdiff_t header_indent,
                        unsigned depth, const char *missing_body)
{
    bool indented = p->token.kind == TOK_NEWLINE;
    newlines(p);
    ptrdiff_t indent = column(p->token);
    if (p->token.kind == TOK_END || (indented && indent <= header_indent))
        fail(p, p->token, missing_body);
    for (;;) {
        parse_statement(p, body, depth);
        if (p->token.kind == ';') {
            end_statement(p);
            continue;
        }
        if (!indented || p->token.kind != TOK_NEWLINE)
            break;
        Token next = after_newlines(p);
        if (next.kind == TOK_END || column(next) < indent)
            break;
        if (column(next) > indent)
            fail(p, next, "unexpected indentation in block");
        newlines(p);
    }
    if (p->return_block && (body->first != body->last || !body_result(body)))
        p->return_block->needs_result_annotation = true;
}

/* The trailing condition can read the body's bindings, so no path may skip
   the ones it names. */
static void check_skipped_bindings(Parser *p, const Loop *loop, Token first, Lexer after)
{
    if (!loop->first_continue.text) return;
    bool member = false;
    for (Token t = first; t.text < p->token.text; t = next_token(&after)) {
        if (t.kind == TOK_NAME && !member)
            for (const Statement *s = loop->body.first; s; s = s->next)
                if (s->name.text > loop->first_continue.text && same_name(s->name, t))
                    fail(p, t, "continue can skip this binding before the trailing condition reads it");
        member = t.kind == '.';
    }
}

static void parse_loop_body(Parser *p, Loop *loop, ptrdiff_t indent, unsigned depth, const char *missing)
{
    p->loop = loop;
    parse_suite(p, &loop->body, indent, depth, missing);
    p->loop = NULL;
}

static Loop *parse_loop(Parser *p, unsigned depth)
{
    Loop *loop = &allocate(p)->loop;
    /* A header belongs to neither its own loop nor the one around it. */
    Loop *outer = p->loop;
    p->loop = NULL;
    loop->keyword = take(p);
    if (depth > MAX_DEPTH)
        fail(p, loop->keyword, "loop is too deeply nested");
    ptrdiff_t indent = (ptrdiff_t)strspn(loop->keyword.line_start, " \t");
    if (loop->keyword.kind == TOK_FOR) {
        ForLoop *iteration = loop->iteration = &allocate(p)->iteration;
        iteration->variable.name = expect(p, TOK_NAME, "expected a loop variable after 'for'");
        if (accept(p, ',')) {
            iteration->value_variable = &allocate(p)->statement;
            Token value = expect(p, TOK_NAME, "expected a value binding after ','");
            iteration->value_variable->name = value;
            if (!token_is(value, "_") && same_name(value, iteration->variable.name))
                fail(p, value, "duplicate loop binding");
        }
        if (accept(p, ':')) {
            if (iteration->value_variable)
                fail(p, p->token, "key/value iteration uses inferred bindings");
            iteration->variable.type = parse_single_type(p, NULL);
        }
        if (accept_word(p, "from")) {
            if (iteration->value_variable)
                fail(p, loop->keyword, "key/value iteration requires 'in' and an enum table");
            if (iteration->variable.type.name.text)
                fail(p, iteration->variable.name, "reference iteration requires an array");
            iteration->variable.expr = expression(p, 1, depth);
            if (!accept_word(p, "to"))
                fail(p, p->token, "expected 'to' after range start");
            iteration->stop = parse_context_expression(p, depth, true);
            if (accept_word(p, "by"))
                iteration->step = parse_context_expression(p, depth, true);
            else {
                iteration->step = node(p, LITERAL, loop->keyword);
                iteration->step->value = 1;
            }
        } else if (accept_word(p, "in")) {
            Expr *source = parse_context_expression(p, depth, true);
            if (p->token.kind == TOK_NAME && token_is(p->token, "to"))
                fail(p, p->token, "integer ranges use 'from' before the start");
            Expr *element = node(p, ITER_ELEMENT, source->token);
            element->operands.left = source;
            include_child(p, element, source);
            iteration->variable.expr = element;
            if (iteration->value_variable) {
                Expr *value = node(p, ITER_VALUE, source->token);
                value->operands.left = source;
                iteration->value_variable->expr = value;
            }
        } else {
            fail(p, p->token, "expected 'from' or 'in' after loop variable");
        }
        expect(p, ':', "expected ':' after for header");
        Expr *element = iteration->variable.expr;
        if (element->kind == ITER_ELEMENT && element->operands.left->kind == FIELDS_OF) {
            if (iteration->variable.type.name.text)
                fail(p, iteration->variable.name, "fieldsof loop variables have inferred types");
            loop->fields = &allocate(p)->field_loop;
            *loop->fields = (FieldLoop){.first = p->token, .lexer = p->lexer, .indent = indent,
                                        .type_arguments = p->parsing_types};
        }
        /* A field loop over a zero-argument signature has no body to emit. */
        Function *outer_lambdas = p->lambdas;
        if (loop->fields) p->lambdas = NULL;
        parse_loop_body(p, loop, indent, depth, "expected an indented for body");
        if (loop->fields) {
            loop->fields->lambdas = p->lambdas;
            p->lambdas = outer_lambdas;
        }
    } else if (loop->keyword.kind == TOK_WHILE) {
        loop->precondition = parse_context_expression(p, depth, true);
        expect(p, ':', "expected ':' after while condition");
        parse_loop_body(p, loop, indent, depth, "expected an indented while body");
    } else {
        expect(p, ':', "expected ':' after do");
        parse_loop_body(p, loop, indent, depth, "expected an indented do body");
        newlines(p);
        if (p->token.kind != TOK_WHILE || column(p->token) != indent)
            fail(p, p->token, "expected trailing 'while' aligned with 'do'");
        take(p);
        Token first = p->token;
        Lexer after = p->lexer;
        Expr *test = expression(p, 1, depth);
        check_skipped_bindings(p, loop, first, after);
        append_statement(p, &loop->body)->expr = test;
        if (p->token.kind == ':')
            fail(p, p->token, "unexpected ':' after trailing while condition");
    }
    p->loop = outer;
    return loop;
}

static void include_body(Parser *p, Expr *parent, const Body *body)
{
    for (Statement *s = body->first; s; s = s->next) {
        if (s->loop) {
            ForLoop *iteration = s->loop->iteration;
            if (iteration) {
                include_child(p, parent, iteration->variable.expr);
                if (iteration->stop) {
                    include_child(p, parent, iteration->stop);
                    include_child(p, parent, iteration->step);
                }
            }
            if (s->loop->precondition)
                include_child(p, parent, s->loop->precondition);
            /* Jumps in the body stay within that loop. */
            bool jumps = parent->contains_jump;
            include_body(p, parent, &s->loop->body);
            parent->contains_jump = jumps;
        } else {
            include_child(p, parent, s->expr);
        }
    }
}

static Expr *block_if(Parser *p, Token header, unsigned depth)
{
    Expr *expr = conditional(p, header);
    Conditional *branch = expr->branch;
    Lexer peek = p->lexer;
    Expr *test;
    if (p->token.kind == TOK_NAME && next_token(&peek).kind == TOK_BIND) {
        Statement *binding = append_statement(p, &branch->binding);
        binding->name = take(p);
        binding->used = true; /* The condition reads the new local. */
        take(p); /* := */
        binding->expr = parse_context_expression(p, depth + 1, true);
        include_child(p, expr, binding->expr);
        test = node(p, NAME_REF, binding->name);
    } else {
        test = parse_context_expression(p, depth + 1, true);
    }
    branch->condition = logical_condition(p, header, test);
    include_child(p, expr, branch->condition);
    bool unless = header.kind == TOK_UNLESS;
    expect(p, ':', unless ? "expected ':' after unless condition" : "expected ':' after if condition");
    ptrdiff_t indent = (ptrdiff_t)strspn(header.line_start, " \t");
    parse_suite(p, &branch->yes, indent, depth + 1,
                unless ? "expected an indented unless body" : "expected an indented if body");
    Token next = after_newlines(p);
    if (next.kind == TOK_ELIF && column(next) == indent) {
        newlines(p);
        Token nested = take(p);
        if (depth >= MAX_DEPTH) fail(p, nested, "too many elif branches");
        nested.kind = TOK_IF; /* An elif is an if in the else branch. */
        append_statement(p, &branch->no)->expr = block_if(p, nested, depth + 1);
    } else if (next.kind == TOK_ELSE && column(next) == indent) {
        newlines(p);
        take(p);
        expect(p, ':', "expected ':' after else");
        parse_suite(p, &branch->no, indent, depth + 1, "expected an indented else body");
    }
    include_body(p, expr, &branch->yes);
    include_body(p, expr, &branch->no);
    return expr;
}

static Expr *match_label(Parser *p, bool handler)
{
    Token label = p->token;
    if (label.kind == TOK_BYTE || label.kind == TOK_RUNE)
        return character_literal(p);
    Lexer peek = p->lexer;
    if (token_is(label, "valueof") && next_token(&peek).kind == '(') {
        take(p);
        return associated_value(p);
    }
    if (label.kind == TOK_NAME || label.kind == '~' || label.kind == '@' || label.kind == '$') {
        Expr *pattern = node(p, TYPE_PATTERN, label);
        pattern->pattern = handler ? parse_storage_type(p, NULL) : parse_single_type(p, NULL);
        return pattern;
    }
    if (accept(p, TOK_TRUE) || accept(p, TOK_FALSE)) {
        Expr *value = node(p, LITERAL, label);
        value->type = &bool_type;
        value->value = label.kind == TOK_TRUE;
        return value;
    }
    bool negative = accept(p, '-');
    if (!negative)
        accept(p, '+');
    if (p->token.kind != TOK_INTEGER && p->token.kind != TOK_DECIMAL)
        fail(p, p->token, "expected a value, type, or '_' match pattern");
    return number_literal(p, negative);
}

/* A typed, empty, or comma-separated parameter list cannot be a grouped
   expression. With a lone name, (x): can also end a control-flow header. */
static bool starts_lambda(Token first, Lexer peek)
{
    while (first.kind == TOK_NEWLINE)
        first = next_token(&peek);
    if (first.kind != '(')
        return false;
    Token t = next_token(&peek);
    while (t.kind == TOK_NEWLINE)
        t = next_token(&peek);
    if (t.kind == ')' || t.kind == TOK_SPREAD) return true;
    if (t.kind != TOK_NAME) return false;
    t = next_token(&peek);
    if (t.kind == ':' || t.kind == ',') return true;
    while (t.kind == TOK_NEWLINE)
        t = next_token(&peek);
    if (t.kind != ')') return false;
    t = next_token(&peek);
    if (t.kind == ':') {
        t = next_token(&peek);
        while (t.kind == TOK_NAME || t.kind == '.' || t.kind == '@' || t.kind == '~' || t.kind == '|' ||
               t.kind == '[' || t.kind == ']')
            t = next_token(&peek);
    }
    return t.kind == TOK_ARROW || t.kind == TOK_THROWS;
}

static TypeRef optional_result(Parser *p)
{
    TypeRef result = {0};
    if (accept(p, ':'))
        result = parse_result_type(p);
    return result;
}

static Match *result_arms(const Expr *expr)
{
    if (expr->kind == MATCH) return expr->match;
    if (expr->kind == CALL) return expr->call.handlers;
    return NULL;
}

/* A plain arm can exit its enclosing callable. An arm lambda returns to
   the match instead. A handled call also has a normal success path. */
static bool exits_callable(const Expr *expr)
{
    if (!expr) return false;
    if (transfers_control(expr)) return true;
    if (expr->kind == CONDITIONAL)
        return exits_callable(body_result(&expr->branch->yes)) &&
               exits_callable(body_result(&expr->branch->no));
    Match *arms = result_arms(expr);
    if (!arms) return false;
    if (exits_callable(body_result(&arms->cleanup))) return true;
    if (expr->kind == CALL) return false;
    for (MatchArm *arm = arms->arms; arm; arm = arm->next)
        if (arm->lambda || !exits_callable(body_result(&arm->body))) return false;
    return true;
}

static const char missing_return[] = "use an explicit return on every successful path";

static void parse_callable_body(Parser *p, Body *body, Token name, ptrdiff_t indent,
                                unsigned depth, const char *missing, const TypeRef *result, bool arm)
{
    ReturnBlock *outer = p->return_block;
    ReturnBlock block = {0};
    p->return_block = &block;
    Loop *loop = p->loop;
    p->loop = NULL;
    Statement *initializer = p->initializer;
    if (!arm) p->initializer = NULL;
    parse_suite(p, body, indent, depth, missing);
    p->initializer = initializer;
    p->loop = loop;
    p->return_block = outer;
    bool needs_result = block.sites || block.needs_result_annotation;
    if (arm && outer && needs_result) outer->needs_result_annotation = true;
    if (!result->name.text && needs_result)
        fail(p, name, "declare a result type for this callable; inference requires one expression without return");
    /* Check the result type after resolution, since an alias can name Void. */
    Expr *tail = body_result(body);
    if (tail && needs_result && !exits_callable(tail))
        tail->missing_return = true;
    if (!block.sites && !(arm && result->name.text)) return;
    if (arm) block.declared = *result;
    Expr *wrapper = node(p, RESULT_BLOCK, name);
    block.body = *body;
    wrapper->result_block = &allocate(p)->return_block;
    *wrapper->result_block = block;
    for (Expr *site = block.sites; site; site = site->returned.next)
        site->returned.target = wrapper->result_block;
    include_body(p, wrapper, body);
    *body = (Body){0};
    append_statement(p, body)->expr = wrapper;
}

static Expr *block_match(Parser *p, Token header, unsigned depth)
{
    Expr *expr = node(p, MATCH, header);
    Match *match = expr->match = &allocate(p)->match;
    match->subject = parse_context_expression(p, depth + 1, true);
    include_child(p, expr, match->subject);
    expect(p, ':', "expected ':' after match subject");
    parse_arms(p, expr, match, header, depth);
    return expr;
}

static void parse_arms(Parser *p, Expr *expr, Match *match, Token header, unsigned depth)
{
    if (depth > MAX_DEPTH) fail(p, header, "expression is too deeply nested");
    ptrdiff_t header_indent = (ptrdiff_t)strspn(header.line_start, " \t");
    bool indented = p->token.kind == TOK_NEWLINE;
    newlines(p);
    /* A handler beside its call opens a body one indentation level below the call. */
    ptrdiff_t indent = !indented && expr->kind == CALL ? header_indent : column(p->token);
    if (p->token.kind == TOK_END || (indented && indent <= header_indent))
        fail(p, p->token, "expected a match arm");
    MatchArm **tail = &match->arms;
    bool fallback = false;
    for (;;) {
        Token label = p->token;
        if (match->cleanup.first)
            fail(p, label, "match cleanup must be the final arm");
        if (accept(p, '*')) {
            expect(p, ':', "expected ':' after '*'");
            parse_suite(p, &match->cleanup, indent, depth + 1, "expected a cleanup body");
            include_body(p, expr, &match->cleanup);
        } else {
            if (fallback)
                fail(p, label, "match arm follows an unconditional wildcard");
            MatchArm *arm = *tail = &allocate(p)->arm;
            tail = &arm->next;
            arm->token = label;
            if (!accept_word(p, "_")) {
                Expr **pattern = &arm->labels;
                for (;;) {
                    *pattern = match_label(p, expr->kind == CALL);
                    pattern = &(*pattern)->next_argument;
                    if (!accept(p, ','))
                        break;
                    newlines(p);
                }
            }
            Token guard = p->token;
            if (accept(p, TOK_IF) || accept(p, TOK_UNLESS)) {
                arm->guard = logical_condition(p, guard, parse_context_expression(p, depth + 1, true));
                include_child(p, expr, arm->guard);
            }
            fallback = !arm->labels && !arm->guard;
            expect(p, ':', "expected ':' after match pattern");
            ptrdiff_t body_header = indent;
            Token opening = label;
            TypeRef result = {0};
            if (starts_lambda(p->token, p->lexer)) {
                arm->lambda = true;
                if (p->token.kind == TOK_NEWLINE) {
                    newlines(p);
                    body_header = column(p->token);
                    if (body_header <= indent)
                        fail(p, p->token, "expected an indented match arm body");
                }
                opening = take(p);
                newlines(p);
                if (p->token.kind == TOK_NAME) {
                    arm->parameter = &allocate(p)->statement;
                    arm->parameter->name = take(p);
                    if (accept(p, ':'))
                        arm->parameter->type = parse_storage_type(p, NULL);
                    accept(p, ',');
                }
                newlines(p);
                expect(p, ')', "match arm lambda accepts zero or one parameter");
                result = optional_result(p);
                expect(p, TOK_ARROW, "expected '=>' before lambda body");
            }
            if (arm->lambda) {
                parse_callable_body(p, &arm->body, opening, body_header, depth + 1,
                                    "expected a match arm body", &result, true);
                arm->lambda_result = body_result(&arm->body);
            } else {
                parse_suite(p, &arm->body, body_header, depth + 1, "expected a match arm body");
            }
            include_body(p, expr, &arm->body);
        }
        Token next = after_newlines(p);
        if (!indented || p->token.kind != TOK_NEWLINE || next.kind == TOK_END || column(next) < indent)
            break;
        if (column(next) > indent)
            fail(p, next, "unexpected indentation in match");
        newlines(p);
    }
    if (expr->kind == MATCH && !match->arms)
        fail(p, header, "match requires an ordinary arm before cleanup");
}

static FailureSpec *parse_throws(Parser *p, bool callback)
{
    FailureSpec *errors = NULL, **tail = &errors;
    if (accept(p, TOK_THROWS)) {
        do {
            newlines(p);
            FailureSpec *error = *tail = &allocate(p)->failure_spec;
            error->type = parse_storage_type(p, NULL);
            error->panic = accept(p, '!');
            tail = &error->next;
            if (callback && p->token.kind == ',' && ends_callback_throws(p->lexer)) break;
        } while (accept(p, ','));
    }
    return errors;
}

/* The opening parenthesis has already been consumed. */
static void parse_callable_type(Parser *p, TypeAlias *alias, bool parameter)
{
    alias->callable = true;
    Member **tail = &alias->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Member *param = *tail = &allocate(p)->member;
            param->type = parse_storage_type(p, NULL);
            tail = &param->next;
        } while (more_items(p, ')'));
    }
    expect(p, ':', "expected ':' before callable result type");
    alias->target = parse_storage_type(p, NULL);
    alias->errors = parse_throws(p, parameter);
}

static void parse_parameters(Parser *p, Function *f)
{
    Member **tail = &f->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            if (p->token.kind == TOK_SPREAD) {
                Token dots = take(p);
                expect(p, '.', "expected '...'");
                if (f->name.kind != TOK_NAME || !f->parameters)
                    fail(p, dots, "'...' follows the named parameters of an external C function");
                f->c_variadic = true;
                accept(p, ',');
                newlines(p);
                expect(p, ')', "'...' must end the parameter list");
                return;
            }
            if (f->variadic) fail(p, p->token, "a variadic parameter must be the last one");
            Token param = expect(p, TOK_NAME, "expected a parameter name");
            if (find_member(f->parameters, param))
                fail(p, param, "duplicate parameter name");
            *tail = &allocate(p)->member;
            (*tail)->name = param;
            if (accept(p, ':')) {
                if (p->token.kind == '(') {
                    (*tail)->type.name = take(p);
                    (*tail)->callback = &allocate(p)->alias;
                    parse_callable_type(p, (*tail)->callback, true);
                } else (*tail)->type = parse_storage_type(p, &(*tail)->writable);
            } else if (f->name.kind != '(')
                fail(p, param, "expected ':' after parameter name");
            TypeRef *type = &(*tail)->type;
            if (p->token.kind == TOK_SPREAD) {
                Token dots = take(p);
                expect(p, '.', "expected '...'");
                if (f->name.kind != TOK_NAME) fail(p, dots, "a variadic parameter requires a named function");
                if ((*tail)->callback) fail(p, dots, "a variadic parameter needs a type alias for its function type");
                if (type->next) fail(p, dots, "a variadic parameter needs a type alias for its variant type");
                if ((*tail)->writable) fail(p, dots, "a variadic parameter is read-only");
                PointerLayer **layers = &type->pointers;
                while (*layers) layers = &(*layers)->next;
                *layers = &allocate(p)->pointer_layer;
                (*layers)->access = READ_POINTER;
                (*layers)->slice = true;
                f->variadic = (*tail)->variadic = true;
            }
            if (!type->qualifiers && (token_is(type->name, "Type") || token_is(type->name, "Structure")) && !type->pointers && !type->next) {
                if (f->name.kind != TOK_NAME)
                    fail(p, param, "Type and Structure parameters require a named function");
                if (f->generic_parameters)
                    fail(p, param, "generic type parameters cannot be mixed with Type or Structure parameters");
                if (token_is(type->name, "Type") && (*tail)->writable)
                    fail(p, param, "Type requires a read-only parameter of a named function");
                if (!f->generic) f->generic = &allocate(p)->generic;
                (*tail)->compile_time = token_is(type->name, "Type");
                (*tail)->structure_parameter = !(*tail)->compile_time;
            }
            if (p->token.kind == '[')
                fail(p, p->token, "array parameters are not supported yet");
            tail = &(*tail)->next;
        } while (more_items(p, ')'));
    }
}

static Member *parse_generic_parameters(Parser *p)
{
    expect(p, '<', "expected '<' before generic parameters");
    Member *parameters = NULL, **tail = &parameters;
    newlines(p);
    if (accept(p, '>')) fail(p, p->token, "generic function needs at least one type parameter");
    do {
        Token name = expect(p, TOK_NAME, "expected a generic type parameter name");
        if (builtin_type(name)) fail(p, name, "generic type parameter cannot shadow a built-in type");
        if (find_member(parameters, name)) fail(p, name, "duplicate generic type parameter");
        Member *parameter = *tail = &allocate(p)->member;
        parameter->name = name;
        parameter->compile_time = true;
        tail = &parameter->next;
    } while (more_items(p, '>'));
    return parameters;
}

static void callable_signature(Parser *p, Function *f)
{
    parse_parameters(p, f);
    f->result_site = p->token.text;
    f->result = optional_result(p);
    f->errors = parse_throws(p, false);
}

static void save_callable_source(Parser *p, Function *f, ptrdiff_t indent)
{
    if (!f->generic && f->parameters)
        f->callable_body = &allocate(p)->generic;
    GenericBody *source = f->generic ? f->generic : f->callable_body;
    if (source) {
        source->first = p->token;
        source->lexer = p->lexer;
        source->indent = indent;
    }
}

static Expr *lambda_expression(Parser *p, unsigned depth)
{
    Token opening = take(p);
    Function *f = &allocate(p)->function;
    f->name = opening;
    f->file = p->file;
    f->next = p->lambdas;
    p->lambdas = f;
    callable_signature(p, f);
    signature_arrow_on_next_line(p, f->errors != NULL);
    expect(p, TOK_ARROW, "expected '=>' before lambda body");
    bool indented = p->token.kind == TOK_NEWLINE;
    ptrdiff_t indent = (ptrdiff_t)strspn(opening.line_start, " \t");
    save_callable_source(p, f, indent);
    parse_callable_body(p, &f->body, opening, indent, depth + 1,
                        "expected an indented lambda body", &f->result, false);
    if (indented) {
        int next = after_newlines(p).kind;
        if (next == ',' || next == ')' || next == ']' || next == '}')
            newlines(p);
    }
    Expr *value = node(p, FUNCTION_REF, opening);
    value->function = f;
    include_body(p, value, &f->body);
    return value;
}

static Function *function_definition(Parser *p, ptrdiff_t top_indent) {
    Token name = take(p);
    take(p); /* := */
    if (find_function(p->file, name))
        fail(p, name, "duplicate function name");
    if (find_import(p->file, name))
        fail(p, name, "function name conflicts with an import");
    if (find_structure(p->file, name))
        fail(p, name, "function name conflicts with a structure");
    if (find_alias(p->file, name))
        fail(p, name, "function name conflicts with a type alias");
    if (find_global(p->file, name))
        fail(p, name, "function name conflicts with a file-scope binding");
    Function *f = &allocate(p)->function;
    f->name = name;
    f->file = p->file;
    Member *outer_types = p->parsing_types;
    if (p->token.kind == '<') {
        f->generic_parameters = parse_generic_parameters(p);
        f->generic = &allocate(p)->generic;
        p->parsing_types = f->generic_parameters;
    }
    take(p); /* ( */
    callable_signature(p, f);
    bool split_arrow = signature_arrow_on_next_line(p, f->errors != NULL);
    if (f->result.name.text && ends_declaration(p->token) && !split_arrow) {
        if (f->generic) fail(p, name, "a generic function requires an At body");
        if (f->errors && !has_header(p->file))
            fail(p, name, "a native function declaring throws requires a checked C header");
        if (f->variadic)
            fail(p, name, "an external C function ends its parameters with '...', without a name or type");
        if (token_is(name, "main"))
            fail(p, name, "external symbol 'main' is the executable entry point");
        p->parsing_types = outer_types;
        return f;
    }
    if (f->c_variadic)
        fail(p, name, "only an external C function can end with '...'; write a last parameter such as 'args: I64...'");
    f->arrow = expect(p, TOK_ARROW, "expected '=>' before function body").text;
    if (p->file->interface_file && accept(p, TOK_SPREAD)) {
        expect(p, '.', "expected '...' in interface declaration");
        if (!f->result.name.text || f->generic)
            fail(p, name, "interface declaration requires a concrete result type");
        f->interface_decl = true;
        p->parsing_types = outer_types;
        return f;
    }
    Function *outer_lambdas = p->lambdas;
    TypeNameLiteral *outer_names = p->type_names;
    save_callable_source(p, f, top_indent);
    parse_callable_body(p, &f->body, f->name, top_indent, 1, "expected an indented function body", &f->result, false);
    f->body_end = p->token.text;
    p->parsing_types = outer_types;
    if (f->generic) {
        p->lambdas = outer_lambdas;
        p->type_names = outer_names;
    }
    return f;
}

static char *import_path(Parser *p, const char *root, size_t dir, Token first, Token last, const char *suffix) {
    const char *end = last.text + last.length;
    size_t span = (size_t)(end - first.text);
    char *path = malloc(dir + span + strlen(suffix) + 2);
    if (!path) {
        perror(ATC "allocating import path");
        longjmp(p->failed, 1);
    }
    memcpy(path, root, dir);
    char *dest = path + dir;
    if (dir && root[dir - 1] != '/') *dest++ = '/';
    for (const char *s = first.text; s < end; ++s) {
        if (*s != ' ' && *s != '\t')
            *dest++ = *s == '.' ? '/' : *s;
    }
    strcpy(dest, suffix);
    return path;
}

static void select_module(Import *import, SourceFile *file, NamePart *path, NamePart *prefix)
{
    import->file = import->source = file;
    while (path != prefix) {
        NamePart *next = path->next;
        path->next = import->pending;
        import->pending = path;
        path = next;
    }
}

/* Within one root the longest matching module owns the remaining names. */
static bool load_from_root(Parser *p, Import *import, Token first, NamePart *path,
                           const char *root, size_t dir, const AtPackage *package, const char *source_root)
{
    Program *program = &p->unit->program;
    for (NamePart *part = path; part; part = part->next) {
        Token last = part->name;
        bool missing;
        SourceFile *file = load_source(program, import_path(p, root, dir, first, last, ".at"), &missing, package, source_root);
        if (file && token_is(last, "main"))
            fail(p, last, "cannot import the entry file main.at");
        if (missing)
            file = load_source(program, import_path(p, root, dir, first, last, "/root.at"), &missing, package, source_root);
        if (missing) continue;
        if (!file) fail(p, first, "could not load imported file or directory module");
        if (file == program->files) fail(p, first, "cannot import the entry file main.at");
        select_module(import, file, path, part);
        return true;
    }
    return false;
}

static void require_module_inside(Parser *p, Token where, const char *root, char *path, const char *message)
{
    char *resolved = realpath(path, NULL);
    size_t n = strlen(root);
    bool inside = resolved && !strncmp(root, resolved, n) && (n == 1 || resolved[n] == '/');
    free(resolved);
    if (!inside) {
        free(path);
        fail(p, where, message);
    }
}

static bool module_source_exists(Parser *p, Token where, const char *path);

static SourceFile *package_root(Parser *p, const AtPackage *package, const char *directory, Token where)
{
    for (PackageRoot *i = p->package_roots; i; i = i->next)
        if (i->package == package && i->directory == directory) return i->file;
    Token root = {.text = "root", .length = 4};
    const char *base = directory ? directory : package->source_dir;
    char *path = import_path(p, base, strlen(base), root, root, ".at");
    SourceFile *file = NULL;
    if (directory && !module_source_exists(p, where, path)) {
        free(path);
    } else {
        if (directory)
            require_module_inside(p, where, directory, path, "module alias cannot escape its configured directory");
        bool missing;
        file = load_source(&p->unit->program, path, &missing, package, package->source_dir);
        if (!file && !missing) fail(p, where, "could not load dependency root");
    }
    if (file == p->unit->program.files) fail(p, where, "cannot import the entry file main.at");
    PackageRoot *i = &allocate(p)->package_root;
    *i = (PackageRoot){package, directory, file, p->package_roots};
    p->package_roots = i;
    return file;
}

static void load_package_import(Parser *p, Import *import, Token first, NamePart *path, const AtPackage *target)
{
    if (path->next) {
        /* Strip the namespace before searching the package's source root. */
        NamePart *head = path;
        while (head->next->next) head = head->next;
        head->next = NULL;
        if (load_from_root(p, import, head->name, path, target->source_dir,
                           strlen(target->source_dir), target, target->source_dir)) return;
    } else {
        path = NULL;
    }
    SourceFile *root_file = package_root(p, target, NULL, first);
    if (!root_file) fail(p, first, "package has no matching module or root.at");
    select_module(import, root_file, path, NULL);
}

static size_t directory_length(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? (size_t)(slash + 1 - path) : 0;
}

/* One dot uses the spelling of the importing directory. For parent imports,
   compare canonical directories so ".", symlinks and absolute entry paths
   all observe the same source-root boundary. */
static size_t relative_directory(Parser *p, Token where, size_t dots, const char **base)
{
    SourceFile *file = p->file;
    *base = file->path;
    size_t length = directory_length(*base);
    if (dots == 1) return length;
    if (!file->absolute_directory) {
        char *dir = length ? strndup(file->path, length) : strdup(".");
        if (dir) file->absolute_directory = realpath(dir, NULL);
        free(dir);
        if (!file->absolute_directory) fail(p, where, "could not resolve importing directory");
    }
    *base = file->absolute_directory;
    char *root = realpath(file->source_root, NULL);
    if (!root) fail(p, where, "could not resolve import root");
    size_t limit = strlen(root);
    bool inside = strncmp(*base, root, limit) == 0 &&
                  (limit == 1 || (*base)[limit] == '/' || (*base)[limit] == '\0');
    free(root);
    length = strlen(*base);
    while (--dots) {
        if (!inside || length <= limit) fail(p, where, "relative import goes above the source root");
        while (length > limit && (*base)[length - 1] != '/') --length;
        if (length > limit) --length;
    }
    return length;
}

static void load_import(Parser *p, Import *import, Token first, NamePart *path, bool alias, size_t dots)
{
    const AtPackage *package = p->file->package;
    const char *root = p->file->source_root;
    if (alias) {
        if (package && package->alias && token_is(first, package->alias)) {
            load_package_import(p, import, first, path, package);
            return;
        }
        for (size_t i = 0; package && i < package->dependency_count; ++i) {
            const AtDependency *dep = &package->dependencies[i];
            if (!dep->directory && !dep->file && token_is(first, dep->name)) {
                load_package_import(p, import, first, path, dep->target);
                return;
            }
        }
        if (!p->exclude_c_runtime && load_from_root(p, import, first, path, AT_LIBRARY_DIR,
                                                    strlen(AT_LIBRARY_DIR), NULL, AT_LIBRARY_DIR)) return;
        fail(p, first, "unknown import alias");
    }
    if (dots) {
        const char *base;
        size_t dir = relative_directory(p, first, dots, &base);
        if (load_from_root(p, import, first, path, base, dir, package, root)) return;
    } else {
        if (load_from_root(p, import, first, path, root, strlen(root), package, root)) return;
        if (!package) {
            for (const char *const *extra = p->import_dirs; *extra; ++extra)
                if (load_from_root(p, import, first, path, *extra, strlen(*extra), NULL, *extra)) return;
        }
    }
    fail(p, first, "could not load imported file or directory module");
}

static void append_import(SourceFile *file, Import *import)
{
    import->owner = file;
    if (file->last_import) file->last_import->next = import;
    else file->imports = import;
    file->last_import = import;
}

static bool module_source_exists(Parser *p, Token where, const char *path)
{
    struct stat info;
    if (stat(path, &info) == 0) return S_ISREG(info.st_mode);
    if (errno == ENOENT || errno == ENOTDIR) return false;
    fail(p, where, "could not inspect configured module path");
}

/* Repeated references in one compilation should not repeat filesystem probes.
   Source spellings remain available until emission finishes. */
static SourceFile *probe_module(Parser *p, const AtPackage *target, const char *root,
                                const char *source_root, Token first, Token last, const char *boundary_error)
{
    size_t span = (size_t)(last.text + last.length - first.text);
    for (ModuleProbe *i = p->module_probes; i; i = i->next)
        if (i->package == target && i->directory == root && i->source_root == source_root &&
            i->length == span && !memcmp(i->spelling, first.text, span))
            return i->file;

    size_t len = strlen(root);
    char *leaf = import_path(p, root, len, first, last, ".at");
    char *facade = (target || boundary_error) ? import_path(p, root, len, first, last, "/root.at") : NULL;
    bool has_leaf = module_source_exists(p, last, leaf);
    bool has_facade = facade && module_source_exists(p, last, facade);
    bool addressable = !token_is(last, "root") && !token_is(last, "main");
    if ((has_leaf && !addressable) || (has_leaf && has_facade)) {
        free(leaf);
        free(facade);
        fail(p, last, addressable ? "ambiguous configured module path: both a file and a directory root match"
                                 : "root.at and main.at are not directly addressable");
    }
    SourceFile *file = NULL;
    if (has_leaf || has_facade) {
        char *path = has_leaf ? leaf : facade;
        free(has_leaf ? facade : leaf);
        if (boundary_error) require_module_inside(p, last, root, path, boundary_error);
        file = load_source(&p->unit->program, path, NULL, target, source_root);
        if (!file) fail(p, last, "could not load configured module");
    } else {
        free(leaf);
        free(facade);
    }
    ModuleProbe *probe = &allocate(p)->module_probe;
    *probe = (ModuleProbe){target, root, source_root, first.text, span, file, p->module_probes};
    p->module_probes = probe;
    return file;
}

static const char *configured_directory(Parser *p, SourceFile *file, Token where)
{
    if (!file->absolute_directory) {
        size_t length = directory_length(file->path);
        char *dir = length ? strndup(file->path, length) : strdup(".");
        if (dir) file->absolute_directory = realpath(dir, NULL);
        free(dir);
        if (!file->absolute_directory) fail(p, where, "could not resolve configured module directory");
    }
    return file->absolute_directory;
}

/* Keep the selected source as a dependency edge so module initialization and
   generic reparsing follow the same rules as other cross-file references. */
static Token configured_namespace(Parser *p, Token dollar)
{
    if (p->file->separate)
        fail(p, dollar, "use an explicit import from a quoted package path with -c");
    Token alias = expect(p, TOK_NAME, "expected a module alias after '$'");
    if (p->token.kind != '.')
        fail(p, alias, "expected '$alias.member'; use valueof(Member) for enum values");
    Token parts[MAX_DEPTH];
    size_t count = 0;
    Lexer look = p->lexer;
    Token next = p->token;
    while (next.kind == '.') {
        Token part = next_token(&look);
        if (part.kind != TOK_NAME)
            fail(p, part, "expected a name after '.' in configured reference");
        if (count == MAX_DEPTH)
            fail(p, part, "configured reference is too deeply nested");
        parts[count++] = part;
        next = next_token(&look);
    }

    const AtPackage *owner = p->file->package, *target = NULL;
    if (owner && owner->alias && token_is(alias, owner->alias)) target = owner;
    const char *directory = NULL, *module_file = NULL;
    for (size_t i = 0; owner && !target && i < owner->dependency_count; ++i) {
        const AtDependency *dep = &owner->dependencies[i];
        if (token_is(alias, dep->name)) {
            target = dep->target;
            directory = dep->directory;
            module_file = dep->file;
        }
    }

    SourceFile *file = NULL;
    size_t used = 0;
    if (module_file) {
        char *path = strdup(module_file);
        if (!path) fail(p, alias, "out of memory");
        file = load_source(&p->unit->program, path, NULL, target, target->source_dir);
        if (!file) fail(p, alias, "could not load configured module file");
    } else if (target) {
        const char *base = directory ? directory : target->source_dir;
        for (size_t n = count - 1; n > 0; --n) {
            file = probe_module(p, target, base, target->source_dir, parts[0], parts[n - 1],
                                directory ? "module alias cannot escape its configured directory" : NULL);
            if (file) {
                used = n;
                break;
            }
        }
        if (!file) file = package_root(p, target, directory, alias);
        if (!file) fail(p, parts[0], "configured module has no matching file or root.at");
    } else if (!p->exclude_c_runtime) {
        file = probe_module(p, NULL, AT_LIBRARY_DIR, AT_LIBRARY_DIR, alias, alias, NULL);
    }
    if (!file) fail(p, alias, "unknown configured module alias");
    if (file == p->unit->program.files) fail(p, alias, "main.at is not directly addressable");
    if (target && target == owner && !directory && !module_file) {
        const char *from = configured_directory(p, p->file, alias);
        const char *to = configured_directory(p, file, alias);
        size_t len = strlen(from);
        if (strncmp(from, to, len) != 0 || (len != 1 && to[len] != '\0' && to[len] != '/'))
            fail(p, alias, "configured self-reference cannot reach above the current directory");
    }

    Token end = used ? parts[used - 1] : alias;
    for (size_t i = 0; i < used; ++i) {
        take(p); /* '.' */
        take(p); /* Path component; validated by the lookahead. */
    }
    /* The synthetic namespace has a source spelling beginning with '$', which
       cannot collide with an ordinary name or be imported by an old barrel. */
    for (Import *i = p->file->imports; i; i = i->next)
        if (i->source == file && i->name.text[0] == '$') return i->name;
    dollar.kind = TOK_NAME;
    dollar.length = (size_t)(end.text + end.length - dollar.text);
    Import *edge = &allocate(p)->import;
    edge->name = dollar;
    edge->file = edge->source = file;
    edge->used = true;
    append_import(p->file, edge);
    return dollar;
}

/* Explicit-import files keep legacy lookup during the migration. */
static Token local_namespace(Parser *p, Token first)
{
    if (first.kind != TOK_NAME || p->token.kind != '.' || p->file->has_explicit_imports ||
        p->file->separate)
        return (Token){0};
    Token parts[MAX_DEPTH];
    parts[0] = first;
    size_t count = 1;
    Lexer look = p->lexer;
    for (Token dot = p->token; dot.kind == '.'; dot = next_token(&look)) {
        Token part = next_token(&look);
        if (part.kind != TOK_NAME) return (Token){0};
        if (count == MAX_DEPTH) fail(p, part, "module reference is too deeply nested");
        parts[count++] = part;
    }
    SourceFile *owner = p->file;
    const char *directory = configured_directory(p, owner, first);
    for (size_t n = count - 1; n > 0; --n) {
        Token last = parts[n - 1];
        SourceFile *source = probe_module(p, owner->package, directory, owner->source_root, first, last, "local module path cannot escape the current directory");
        if (!source) continue;
        if (source == p->unit->program.files) fail(p, first, "main.at is not directly addressable");
        if (source == owner) continue; /* This file's own names are already local. */
        for (size_t i = 1; i < n; ++i) {
            take(p);
            take(p);
        }
        for (Import *edge = owner->imports; edge; edge = edge->next)
            if (edge->source == source && edge->name.kind == LOCAL_NAMESPACE_TOKEN)
                return edge->name;
        first.kind = LOCAL_NAMESPACE_TOKEN;
        first.length = (size_t)(last.text + last.length - first.text);
        Import *edge = &allocate(p)->import;
        edge->name = first;
        edge->file = edge->source = source;
        edge->used = true;
        append_import(owner, edge);
        return first;
    }
    return (Token){0};
}

static void bind_import(Parser *p, const Import *module, Token name, Token selection)
{
    if (file_name_taken(p->file, name))
        fail(p, name, "import name already in use");
    Import *import = &allocate(p)->import;
    import->name = name;
    import->file = import->source = module->source;
    import->pending = module->pending;
    import->selection = selection;
    append_import(p->file, import);
}

/* Compile-only prefers the generated interface. A first build (including
   a declaration cycle) can still obtain the signature from the source. */
static bool unit_exists(Parser *p, Token where, char **path)
{
    if (p->unit->program.separate) {
        /* A cycle back to the file being compiled must see its new
           declarations even when a previous build left an interface. */
        struct stat info;
        if (stat(*path, &info) == 0 && find_input(&p->unit->program, &info)) return true;
        size_t n = strlen(*path);
        char *sidecar = malloc(n + 2);
        if (!sidecar) fail(p, where, "out of memory");
        memcpy(sidecar, *path, n);
        strcpy(sidecar + n, "i");
        if (module_source_exists(p, where, sidecar)) {
            free(*path);
            *path = sidecar;
            return true;
        }
        free(sidecar);
    }
    return module_source_exists(p, where, *path);
}

/* A relative spelling starts at the importer. A bare first component
   always denotes a configured alias, bundled module, or -I dependency. */
static SourceFile *load_path_import(Parser *p, Token literal)
{
    Token path = literal;
    ++path.text;
    path.length -= 2;
    if (!path.length || path.length > INT32_MAX || path.text[0] == '/' || path.text[path.length - 1] == '/' ||
        memchr(path.text, '\\', path.length))
        fail(p, literal, "expected a relative path or package name using '/'");
    bool relative = !strncmp(path.text, "./", 2) || !strncmp(path.text, "../", 3);
    const AtPackage *target = p->file->package;
    const char *root = p->file->source_root, *base = NULL, *exact = NULL;
    if (relative) {
        base = configured_directory(p, p->file, literal);
    } else {
        const char *slash = memchr(path.text, '/', path.length);
        Token alias = path;
        if (slash) alias.length = (size_t)(slash - path.text);
        const AtPackage *owner = target;
        target = NULL;
        if (owner && owner->alias && token_is(alias, owner->alias)) target = owner;
        for (size_t i = 0; owner && i < owner->dependency_count; ++i) {
            const AtDependency *dep = &owner->dependencies[i];
            if (!token_is(alias, dep->name)) continue;
            target = dep->target;
            base = dep->directory;
            exact = dep->file;
            break;
        }
        if (target) {
            if (exact && slash) fail(p, literal, "a file alias has no submodules");
            root = target->source_dir;
            if (!base) base = root;
            path.length -= alias.length;
            path.text += alias.length;
            if (slash) { ++path.text; --path.length; }
        } else {
            if (alias.text[0] == '.') fail(p, literal, "use './' or '../' for relative imports");
            if (!slash && !p->exclude_c_runtime) {
                SourceFile *file = probe_module(p, NULL, AT_LIBRARY_DIR, AT_LIBRARY_DIR, alias, alias, NULL);
                if (file) return file;
            }
            if (!p->import_dirs || !*p->import_dirs) fail(p, literal, "unknown import alias");
        }
    }

    /* Keep packaged sources inside the declared root even through symlinks. */
    bool explicit_at = path.length >= 3 && !memcmp(path.text + path.length - 3, ".at", 3);
    const char *const *extra = base ? NULL : p->import_dirs;
    do {
        if (extra) root = base = *extra++;
        const char *suffix = !path.length ? "root.at" : explicit_at ? "" : ".at";
        size_t size = strlen(base) + path.length + sizeof "//root.at";
        char *leaf = exact ? strdup(exact) : malloc(size);
        if (!leaf) fail(p, literal, "out of memory");
        if (!exact) snprintf(leaf, size, "%s/%.*s%s", base, (int)path.length, path.text, suffix);
        bool found = unit_exists(p, literal, &leaf);
        if (!exact && path.length && !explicit_at) {
            char *dir = malloc(size);
            if (!dir) { free(leaf); fail(p, literal, "out of memory"); }
            snprintf(dir, size, "%s/%.*s/root.at", base, (int)path.length, path.text);
            if (unit_exists(p, literal, &dir)) {
                if (found) {
                    free(dir); free(leaf);
                    fail(p, literal, "ambiguous import: both a file and a directory root match");
                }
                free(leaf);
                leaf = dir;
                found = true;
            } else free(dir);
        }
        if (!found) { free(leaf); continue; }
        if (target || extra) {
            char *boundary = realpath(relative || exact ? root : base, NULL);
            char *resolved = realpath(leaf, NULL);
            size_t n = boundary ? strlen(boundary) : 0;
            bool inside = boundary && resolved && !strncmp(resolved, boundary, n) &&
                          (n == 1 || resolved[n] == '/');
            free(boundary);
            free(resolved);
            if (!inside) { free(leaf); fail(p, literal, "import escapes its package directory"); }
        }
        SourceFile *file = load_source(&p->unit->program, leaf, NULL, target, root);
        if (!file) fail(p, literal, "could not read imported file");
        if (file->interface_file && file->raises && !p->unit->program.exception_slots)
            fail(p, literal, "import requires exception storage (--exception-slots is zero)");
        const char *name = strrchr(file->path, '/');
        name = name ? name + 1 : file->path;
        if ((file == p->unit->program.files && !p->unit->program.library && !p->unit->program.entry_module) || file == p->file ||
            !strcmp(name, "main.at") || !strcmp(name, "main.ati"))
            fail(p, literal, "cannot import the entry file or the importing file itself");
        return file;
    } while (extra && *extra);
    fail(p, literal, "could not load imported file or directory module");
}

/* JavaScript puts selected names in braces. */
static void reject_import_braces(Parser *p)
{
    if (p->token.kind == '{')
        fail(p, p->token, "list imported names without braces, as in 'import a, b from \"./module\"'");
}

static void path_import(Parser *p, ptrdiff_t indent)
{
    SourceFile *owner = p->file;
    owner->path_imports = true;
    newlines(p);
    Import *first = NULL;
    for (;;) {
        reject_import_braces(p);
        Token item = p->token;
        if (item.kind == '*') {
            if (first) fail(p, item, "a wildcard must come first");
            take(p);
        } else expect(p, TOK_NAME, "expected a name or '*' in import");
        Token name = accept(p, TOK_AS) ? expect(p, TOK_NAME, "expected an import alias") : item;
        if (name.kind != '*' && (file_name_taken(owner, name) || builtin_type(name)))
            fail(p, name, "import name already in use");
        Import *edge = &allocate(p)->import;
        edge->path_import = true;
        edge->name = name;
        if (item.kind != '*') edge->selection = item;
        append_import(owner, edge);
        if (!first) first = edge;
        if (!accept(p, ',')) break;
        if (name.kind == '*') fail(p, item, "an unaliased wildcard must stand alone");
        if (p->token.kind == TOK_NEWLINE) {
            newlines(p);
            if (column(p->token) <= indent && token_is(p->token, "from")) break;
        }
    }
    newlines(p);
    if (!accept_word(p, "from")) fail(p, p->token, "expected 'from' after import list");
    Token literal = expect(p, TOK_TEXT, "expected a quoted import path");
    SourceFile *file = load_path_import(p, literal);
    file->path_imports = true;
    for (Import *edge = first; edge; edge = edge->next)
        edge->file = edge->source = file;
    /* JavaScript spells a whole-module import this way, so the error suggests ours. */
    if (!first->next && first->selection.text == first->name.text) first->sole_path = literal;
}

/* Expand only declarations owned by the target, after parsing the graph.
   Each wildcard keeps its original dependency edge, even for an empty file. */
static void wildcard_name(Parser *p, Import *star, Token name)
{
    if (file_name_taken(p->file, name) || builtin_type(name) ||
        file_table(p, p->file, name) || file_entry(p, p->file, name, NULL))
        fail(p, star->name, "wildcard import name already in use");
    Import *i = &allocate(p)->import;
    i->name = i->member = name;
    i->source = i->file = star->source;
    i->path_import = i->used = true;
    append_import(p->file, i);
}

static void expand_wildcards(Parser *p)
{
    for (Import *i = p->file->imports; i; i = i->next) {
        if (i->name.kind != '*') continue;
        i->used = true;
        SourceFile *f = i->source;
        for (Function *fn = f->functions; fn && fn->name.kind == TOK_NAME; fn = fn->next)
            wildcard_name(p, i, fn->name);
        for (Structure *s = f->structures; s; s = s->next) wildcard_name(p, i, s->type.name);
        for (TypeAlias *a = f->aliases; a; a = a->next) wildcard_name(p, i, a->name);
        for (Statement *s = f->bindings.first; s; s = s->next) wildcard_name(p, i, s->name);
        for (Statement *s = f->header_values.first; s; s = s->next) wildcard_name(p, i, s->name);
        for (RangeTable *t = p->unit->program.tables; t; t = t->next) {
            if (t->file != f) continue;
            wildcard_name(p, i, t->key_type.name);
            for (RangeEntry *e = t->entries; e; e = e->next) wildcard_name(p, i, e->name);
        }
    }
}

static void import_files(Parser *p, ptrdiff_t top_indent)
{
    bool modern = starts_path_import(p->lexer);
    take(p);
    if (modern) { path_import(p, top_indent); return; }
    reject_import_braces(p);
    if (p->file->separate)
        fail(p, p->token, "use an explicit import from a quoted path with -c");
    bool from_alias = accept(p, '@');
    size_t dots = 0;
    while (!from_alias && (p->token.kind == '.' || p->token.kind == TOK_SPREAD))
        dots += take(p).length;
    Token first = p->token;
    NamePart *path = NULL;
    do {
        NamePart *part = &allocate(p)->name_part;
        part->name = expect(p, TOK_NAME, path ? "expected a path component after '.'" : "expected a module name after import");
        part->next = path;
        path = part;
    } while (accept(p, '.'));

    Token alias = {0};
    if (accept(p, TOK_AS))
        alias = expect(p, TOK_NAME, "expected an import alias");
    bool selective = accept(p, ':');
    if (selective && alias.text)
        fail(p, alias, "a module alias cannot be combined with a name list");
    if (!selective && p->token.kind == ',')
        fail(p, p->token, "use one import per module");

    Token module_name = path->name;
    Import module = {0};
    load_import(p, &module, first, path, from_alias, dots);
    if (!selective) {
        bind_import(p, &module, alias.text ? alias : module_name, (Token){0});
        return;
    }

    ptrdiff_t indent = top_indent;
    if (p->token.kind == TOK_NEWLINE) {
        newlines(p);
        indent = column(p->token);
        if (p->token.kind == TOK_END || indent <= top_indent)
            fail(p, p->token, "expected an indented list of import names");
    }
    for (;;) {
        Token member = expect(p, TOK_NAME, "expected a name to import");
        Token name = accept(p, TOK_AS) ? expect(p, TOK_NAME, "expected an import alias") : member;
        bind_import(p, &module, name, member);
        bool comma = accept(p, ',');
        if (p->token.kind == TOK_NEWLINE) {
            Token next = after_newlines(p);
            if (next.kind == TOK_END || column(next) <= top_indent) return;
            if (!comma) fail(p, next, "expected ',' between import names");
            if (indent == top_indent) indent = column(next);
            if (column(next) != indent) fail(p, next, "inconsistent indentation in import list");
            newlines(p);
        } else if (!comma || ends_declaration(p->token)) {
            return;
        }
    }
}

static void alias_definition(Parser *p, bool native)
{
    take(p);
    Token name = expect(p, TOK_NAME, "expected a type alias name");
    if (builtin_type(name) || file_name_taken(p->file, name))
        fail(p, name, "type alias name already in use");
    TypeAlias *alias = &allocate(p)->alias;
    alias->name = name;
    alias->file = p->file;
    alias->next = p->file->aliases;
    p->file->aliases = alias;
    if (native) {
        if (p->token.kind == '=')
            fail(p, p->token, "use 'alias Name = Type' to declare a type alias");
        if (!ends_declaration(p->token))
            fail(p, p->token, "expected ':' or the end of a native type declaration");
        if (!has_header(p->file))
            fail(p, name, "an opaque native type requires a C header binding module");
        alias->resolved = &allocate(p)->type;
        alias->resolved->name = name;
        alias->resolved->native_decl = alias;
        return;
    }
    expect(p, '=', "expected '=' after type alias name");
    if (accept(p, '(')) parse_callable_type(p, alias, false);
    else alias->target = parse_storage_type(p, NULL);
    alias->pending_error = alias->errors;
    alias->pending_parameter = alias->parameters;
    alias->pending = alias->parameters ? &alias->parameters->type : &alias->target;
}

/* Only a direct lambda on an unannotated file-scope binding declares a function.
   Parenthesized values, calls and explicitly typed callback storage stay bindings. */
static bool starts_named_function(Token name, Lexer peek)
{
    if (name.kind != TOK_NAME || next_token(&peek).kind != TOK_BIND) return false;
    Token opening = next_token(&peek);
    if (opening.kind == '<') {
        if (!skip_generic_angles(&peek)) return false;
        opening = next_token(&peek);
    }
    return opening.kind == '(' && starts_lambda(opening, peek);
}

/* Every build parses each test. Only a test build of the entry file keeps it. */
static void test_definition(Parser *p, ptrdiff_t indent)
{
    Program *program = &p->unit->program;
    take(p);
    Test *test = &allocate(p)->test;
    test->name = take(p);
    if (test->name.length == 2) fail(p, test->name, "a test needs a name");
    if (memchr(test->name.text, '\\', test->name.length))
        fail(p, test->name, "a test name cannot contain escapes");
    Test **tail = &p->file->tests;
    for (; *tail; tail = &(*tail)->next)
        if (same_name((*tail)->name, test->name)) fail(p, test->name, "duplicate test name");
    *tail = test;
    expect(p, ':', "expected ':' after the test name");
    test->first = p->token;
    test->lexer = p->lexer;
    bool keep = program->testing && p->file == program->files;
    Function *lambdas = p->lambdas;
    if (!keep) p->lambdas = NULL;
    parse_suite(p, &test->body, indent, 1, "expected an indented test body");
    if (!keep) p->lambdas = lambdas;
    test->end = p->token.text;
}

/* An import that only a skipped test reads is still in use. */
static void mark_test_imports(SourceFile *file)
{
    for (const Test *test = file->tests; test; test = test->next) {
        Lexer lexer = test->lexer;
        for (Token t = test->first; t.text < test->end; t = next_token(&lexer))
            for (Import *i = t.kind == TOK_NAME ? file->imports : NULL; i; i = i->next)
                if (same_name(i->name, t)) i->used = true;
    }
}

static void parse_file(Parser *p)
{
    if (p->file->text && strstr(p->file->text, "import")) {
        Lexer scan = p->lexer;
        for (Token t = next_token(&scan); t.kind != TOK_END; t = next_token(&scan))
            if (t.kind == TOK_IMPORT) {
                p->file->has_explicit_imports = true;
                if (starts_path_import(scan)) p->file->path_imports = true;
                break;
            }
    }
    take(p);
    newlines(p);
    ptrdiff_t top_indent = column(p->token);
    bool line_start = true;
    Lexer first = p->lexer;
    if (token_is(p->token, "header") && next_token(&first).kind == TOK_TEXT) {
        take(p);
        Token header = take(p);
        /* Restrict the spelling to a literal include name in the generated C. */
        const char *allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./+-";
        if (p->file->c_header || header.length <= 2 ||
            strspn(header.text + 1, allowed) != header.length - 2)
            fail(p, header, "expected a native header name such as 'SDL3/SDL.h'");
        p->file->native_header = header;
        line_start = end_statement(p);
    }
    Function **tail = &p->file->functions;
    while (p->token.kind != TOK_END) {
        if (line_start && column(p->token) != top_indent)
            fail(p, p->token, "unexpected indentation at file scope");
        Lexer peek = p->lexer;
        Lexer after = p->lexer;
        if (token_is(p->token, "test") && next_token(&after).kind == TOK_TEXT) {
            test_definition(p, top_indent);
            line_start = end_statement(p);
        } else if (token_is(p->token, "type") && next_token(&peek).kind == TOK_NAME) {
            if (next_token(&peek).kind == ':') {
                Structure *s = structure_definition(p, top_indent, true);
                s->next = p->file->structures;
                p->file->structures = s;
                line_start = true;
            } else {
                alias_definition(p, true);
                line_start = end_statement(p);
            }
        } else if (token_is(p->token, "alias") && next_token(&peek).kind == TOK_NAME) {
            alias_definition(p, false);
            line_start = end_statement(p);
        } else if (token_is(p->token, "enum") && next_token(&peek).kind == TOK_NAME) {
            range_definition(p, top_indent);
            line_start = true;
        } else if (starts_named_function(p->token, p->lexer)) {
            *tail = function_definition(p, top_indent);
            tail = &(*tail)->next;
            line_start = end_statement(p);
        } else if (p->token.kind == TOK_STRUCT) {
            Structure *s = structure_definition(p, top_indent, false);
            s->next = p->file->structures;
            p->file->structures = s;
            line_start = true;
        } else {
            if (p->token.kind == TOK_IMPORT)
                import_files(p, top_indent);
            else if (p->file == p->unit->program.files && !p->unit->program.library && !p->unit->program.entry_module)
                parse_statement(p, &p->unit->program.entry, 1);
            else if (starts_binding(p)) {
                if (file_name_taken(p->file, p->token) || builtin_type(p->token))
                    fail(p, p->token, "file-scope binding name already in use");
                parse_statement(p, &p->file->bindings, 1);
            } else {
                fail(p, p->token, "expected a declaration or import in an imported file");
            }
            line_start = end_statement(p);
        }
    }
    *tail = p->lambdas;
    while (*tail) tail = &(*tail)->next;
    p->file->function_tail = tail;
    p->lambdas = NULL;
}

static Statement *find_own_local(const Scope *scope, Token name) {
    for (Statement *s = scope->locals; s; s = s->previous_binding)
        if (same_name(s->name, name))
            return s;
    return NULL;
}

typedef struct {
    Statement *local;
    Member *parameter;
    const Scope *owner;
} Binding;

static bool is_function_scope(const Scope *scope)
{
    return scope->function && (!scope->parent || scope->function != scope->parent->function);
}

static Binding find_binding(const Scope *scope, Token name)
{
    for (const Scope *s = scope; s; s = s->parent) {
        Binding binding = {.local = find_own_local(s, name)};
        if (!binding.local && is_function_scope(s))
            binding.parameter = find_member(s->function->parameters, name);
        if (binding.local || binding.parameter) {
            binding.owner = s;
            return binding;
        }
    }
    return (Binding){0};
}

static _Noreturn void unbound(Parser *p, const Scope *scope, Token name, const char *message) {
    for (const Scope *here = scope; here && here->function == scope->function; here = here->parent)
        for (Statement *s = here->current; s; s = s->next)
            if (s->name.text && same_name(s->name, name))
                fail(p, name, "local used before its declaration");
    fail(p, name, message);
}

static void use_table(Parser *p, RangeTable *table)
{
    for (Import *i = p->file->imports; i; i = i->next)
        if (!i->member.text && i->file == table->file)
            i->used = true;
}

static void use_type_layout(Parser *p, Type *type)
{
    if (type == &native_types[N_F32].type) p->unit->program.uses_f32 = true;
    if (type == &native_types[N_F64].type) p->unit->program.uses_f64 = true;
    if (type == &range_type) p->unit->program.uses_range_type = true;
}

static SourceFile *type_name_file(Parser *p, const TypeRef *type, Token *name)
{
    SourceFile *file = p->file;
    for (NamePart *part = type->qualifiers; part; part = part->next) {
        Import *import = visible_import(file, part->name, part != type->qualifiers);
        if (!import || import->member.text)
            fail(p, part->name, "unknown import namespace");
        file = import->file;
    }
    follow_import(&file, name, type->qualifiers != NULL);
    return file;
}

/* Return an unfinished dependency only during the alias declaration pass. */
static TypeAlias *resolve_type(Parser *p, TypeRef *type, Token *declared_name)
{
    if (!type->name.text)
        return NULL;
    if (p->type_scope && !type->qualifiers && !type->type_argument) {
        Binding binding = find_binding(p->type_scope, type->name);
        if (binding.local && binding.local->type_value) {
            binding.local->used = true;
            type->type_argument = binding.local->type_value;
        }
    }
    if (type->type_argument) {
        type->resolved = type->type_argument->type.resolved;
        if (declared_name) {
            *declared_name = type->type_argument->type.name;
            if (!declared_name->length) fail(p, type->name, "nameof requires a named type argument");
        } else {
            if (type->resolved == &meta_type) fail(p, type->name, "Type has no runtime layout");
            use_type_layout(p, type->resolved);
        }
        return NULL;
    }
    if (declared_name) *declared_name = type->name;
    if (!type->qualifiers) {
        type->resolved = builtin_type(type->name);
        if (type->resolved) {
            if (type->resolved == &structure_parameter_type)
                fail(p, type->name, "Structure requires a direct function parameter");
            if (!declared_name) {
                if (type->resolved == &meta_type) fail(p, type->name, "Type is only valid as a compile-time parameter or local");
                use_type_layout(p, type->resolved);
            }
            return NULL;
        }
        RangeTable *table = find_table(p, type->name);
        if (table) {
            use_table(p, table);
            type->resolved = &table->key_type;
            return NULL;
        }
    }
    Token name = type->name;
    SourceFile *file = type_name_file(p, type, &name);
    if (declared_name) *declared_name = name;
    if (file != p->file || type->qualifiers) {
        RangeTable *table = file_table(p, file, name);
        if (table) {
            use_table(p, table);
            type->resolved = &table->key_type;
            return NULL;
        }
    }
    TypeAlias *alias = find_alias(file, name);
    if (alias) {
        if (alias->value_file) fail(p, type->name, "value alias cannot be used as a type");
        type->resolved = alias->resolved;
        return alias->resolved ? NULL : alias;
    }
    Structure *record = find_structure(file, name);
    if (!record)
        fail(p, type->name, "unknown type");
    type->resolved = &record->type;
    return NULL;
}

static Type *field_type(Parser *p, Structure *record, Member *field);

static bool needs_initializer(const Type *type)
{
    while (type->element)
        type = type->element;
    return (type->keys && !range_slot(type->keys, 0, NULL)) ||
           type->table || type->alternatives || (type->record && type->record->needs_initializer);
}

static void check_writable_type(Parser *p, const TypeRef *type, bool writable)
{
    if (writable && type->resolved && is_ordinal(type->resolved))
        fail(p, type->name, "ordinals are read-only");
}

static Type **resolve_layout(Parser *p, Type *type, Token where, Type **tail)
{
    if ((!type->record && !type->custom_layout && !type->element && !type->closure) || type->complete)
        return tail;
    if (type->slice && type->slice_layout != type) {
        type->complete = true;
        return resolve_layout(p, type->slice_layout, where, tail);
    }
    if (type->visiting)
        fail(p, where, "recursive structure has no finite by-value layout");
    type->visiting = true;
    if (type->closure) {
        for (Capture *c = type->closure->captures; c; c = c->next)
            tail = resolve_layout(p, c->source->type, c->source->token, tail);
    } else if (type->element) {
        tail = resolve_layout(p, type->element, where, tail);
    } else if (type->record) {
        Structure *s = type->record;
        for (Member *m = s->fields; m; m = m->next) {
            p->file = s->file;
            Type *member_type = field_type(p, s, m);
            tail = resolve_layout(p, member_type, m->type.name, tail);
            if (!m->initial && needs_initializer(member_type))
                s->needs_initializer = true;
        }
    } else {
        SourceFile *file = p->file;
        for (Alternative *a = type->alternatives; a; a = a->next) {
            p->file = file;
            tail = resolve_layout(p, a->type, where, tail);
        }
    }
    type->visiting = false;
    type->complete = true;
    *tail = type;
    return &type->next_layout;
}

static bool resolve_table_constant_from(Parser *p, Expr *expr, SourceFile *file)
{
    RangeTable *owner;
    RangeEntry *entry = file ? file_entry(p, file, expr->token, &owner) :
        find_entry(p, expr->token, &owner);
    if (!entry)
        return false;
    use_table(p, owner);
    if (expr->kind == ASSOCIATED && entry->value->type == &text_type) {
        expr->entry = entry;
        expr->type = &text_type;
    } else {
        bool associated = expr->kind == ASSOCIATED;
        expr->kind = LITERAL;
        expr->value = associated ? entry->value->value : entry->key;
        expr->type = associated ? entry->value->type : &owner->key_type;
    }
    return true;
}

static bool resolve_table_constant(Parser *p, Expr *expr)
{
    if (p->file->path_imports && (expr->kind != ASSOCIATED || !expr->associated_file)) {
        SourceFile *file = p->file;
        Token member = expr->token;
        follow_import(&file, &member, false);
        if (file != p->file && member.text && file_entry(p, file, member, NULL)) {
            Token use = expr->token;
            expr->token = member;
            bool ok = resolve_table_constant_from(p, expr, file);
            expr->token = use;
            return ok;
        }
    }
    return resolve_table_constant_from(p, expr, expr->kind == ASSOCIATED ? expr->associated_file : NULL);
}

static Type *callable_type(Parser *p, Member *parameters, Type *result, FailureSpec *errors);

static Type *function_type(Parser *p, Function *f, Type *result)
{
    Type *signature = callable_type(p, f->parameters, result, f->errors);
    if (!f->captures) return signature;
    if (!f->closure_type) {
        Type *type = f->closure_type = &allocate(p)->type;
        type->name = signature->name;
        type->call_result = result;
        type->parameters = f->parameters;
        type->errors = f->errors;
        type->closure = f;
        type->callable_id = ++p->next_shape_id;
    }
    return f->closure_type;
}

static void bind_function_body(Parser *p, Function *f);

static void bind_callable_result(Parser *p, Function *f)
{
    if (f->name.kind == TOK_NAME && !is_external(f) && !f->generic && !f->instance_id &&
        f->result.resolved && f->result.resolved->call_result && !f->body_bound) {
        if (++p->instance_depth > MAX_DEPTH) fail(p, f->name, "callable result is too deeply nested");
        bind_function_body(p, f);
        --p->instance_depth;
    }
}

static void function_reference(Parser *p, Expr *expr, Function *f)
{
    if (f->generic) fail(p, expr->token, "a function with Type parameters requires a direct call");
    if (f->c_variadic) fail(p, expr->token, "a variadic C function requires a direct call");
    bind_callable_result(p, f);
    if (!p->unevaluated && !f->captures) f->unbounded_entry = expr;
    expr->kind = FUNCTION_REF;
    expr->function = f;
    expr->capture_values = NULL;
    if (f->result.resolved)
        expr->type = function_type(p, f, f->result.resolved);
    else
        expr->type_source = body_result(&f->body);
}

static void bind_storage(Expr *expr, Statement *s)
{
    if (s->field_alias) {
        expr->kind = FIELD;
        expr->operands.field = s->expr->operands.field;
        expr->operands.left = s->expr->operands.left;
        expr->writable = s->writable;
        expr->type = s->type.resolved;
        s->used = true;
        return;
    }
    /* A qualified reference was parsed as FIELD and still holds its base. */
    expr->kind = s->header_value ? HEADER_VALUE : NAME_REF;
    expr->binding = s;
    expr->capture = NULL;
    expr->type_argument = NULL;
    expr->unrefined = NULL;
    expr->tested = NULL;
    expr->writable = s->writable;
    s->used = true;
    if (s->type.resolved)
        expr->type = s->type.resolved;
    if (!s->type.name.text || (s->dimensions && !s->local_id) || unsized_array(s->type.resolved))
        expr->type_source = s->expr;
}

static void finish_inputs(Parser *p, PendingInput *stop);
static void fit_callable(Parser *p, const Scope *scope, Expr *expr, Type *wanted);
static TypeAlias *specialized_callback(Parser *p, TypeAlias *signature, Member *types);
static bool resolve(Parser *p, const Scope *scope, Expr *expr, Type *expected);
static Type *reflection_type(Parser *p, Expr *expr);

/* Walk out by one function at a time. A grandparent local must travel through
   the intermediate closure even when only the innermost literal reads it. */
static void capture_name(Parser *p, const Scope *scope, Expr *expr)
{
    Function *f = scope->function;
    Capture **slot = &f->captures;
    size_t index = 0;
    while (*slot && !same_name((*slot)->source->token, expr->token)) {
        slot = &(*slot)->next;
        ++index;
    }
    if (!*slot) {
        while (scope && scope->function == f) scope = scope->parent;
        Expr *source = node(p, NAME_REF, expr->token);
        resolve(p, scope, source, NULL);
        reflection_type(p, source);
        *slot = &allocate(p)->capture;
        (*slot)->source = source;
        (*slot)->index = index;
    }
    expr->capture = *slot;
    expr->type = (*slot)->source->type;
}

static void resolve_name(Parser *p, const Scope *scope, Expr *expr)
{
    Binding binding = find_binding(scope, expr->token);
    if (expr->generic_arguments && expr->type_argument)
        fail(p, expr->token, "type arguments require a named generic function");
    if (expr->generic_arguments && (binding.local || binding.parameter))
        fail(p, expr->token, "type arguments require a named generic function");
    if (binding.owner && binding.owner->function != scope->function &&
        !(binding.local && (binding.local->module_storage || binding.local->type_value))) {
        capture_name(p, scope, expr);
        return;
    }
    if (binding.local) {
        if (binding.local->type_value) fail(p, expr->token, "Type cannot be used as a runtime value");
        bind_storage(expr, binding.local);
        return;
    }
    Member *param = binding.parameter;
    if (!param) {
        if (expr->type_argument) fail(p, expr->token, "a Type parameter cannot be used as a runtime value");
        SourceFile *file = p->file;
        Token name = expr->token;
        follow_import(&file, &name, false);
        follow_value_alias(&file, &name);
        Statement *global = find_global(file, name);
        if (global) {
            if (expr->generic_arguments)
                fail(p, expr->token, "type arguments require a named generic function");
            bind_storage(expr, global);
            return;
        }
        Function *f = find_function(file, name);
        if (f) {
            f = generic_function_reference(p, scope, expr, f);
            function_reference(p, expr, f);
            return;
        }
        if (expr->generic_arguments)
            fail(p, expr->token, "type arguments require a named generic function");
        if (resolve_table_constant(p, expr))
            return;
        RangeTable *table = file != p->file ? file_table(p, file, name) : find_table(p, expr->token);
        if (table) {
            use_table(p, table);
            expr->kind = TABLE_REF;
            expr->range = table;
            expr->type = &table->table_type;
            return;
        }
        unbound(p, scope, expr->token, "unknown name");
    }
    expr->writable = param->writable;
    expr->type = param->type.resolved;
}

/* A global may be referenced by several aliases. Parameters have no binding
   node and are identified by name within their function. */
static bool refine_name(Expr *name, Expr *condition, bool truth)
{
    if (condition->kind == LOGICAL_NOT)
        return refine_name(name, condition->operands.right, !truth);
    if (condition->kind == CONDITIONAL && condition->token.kind == (truth ? TOK_AND : TOK_OR))
        return refine_name(name, body_result(&condition->branch->yes), truth) ||
               refine_name(name, condition->branch->condition, truth);
    if (condition->kind != TYPE_TEST) return false;

    Expr *subject = condition->operands.left;
    if (subject->kind != NAME_REF || subject->binding != name->binding ||
        (!name->binding && !same_name(subject->token, name->token)))
        return false;
    name->unrefined = subject->unrefined ? subject->unrefined : subject;
    Type *tested = condition->operands.right->type;
    if (truth && !tested->alternatives && tested != &ordinal_type && tested != &range_type) {
        name->type = tested;
        name->type_source = NULL;
    } else {
        name->type_source = subject;
        name->tested = tested;
        name->matched = truth;
    }
    return true;
}

static bool integer_type(const Type *type)
{
    return type == &i64_type || type == &u8_type || (native_info(type) && !is_float(type));
}

static void check_condition(Parser *p, const Expr *value)
{
    Type *type = value->type;
    if (type != &never_type && type != &bool_type && type != &rune_type &&
        !integer_type(type) && !is_float(type) && !is_ordinal(type) && !type->pointee && !type->call_result)
        fail(p, value->token, "condition requires a boolean, number, or pointer");
}

static bool bitwise_assignment(Token op)
{
    return op.kind == TOK_COMPOUND_ASSIGN && strchr("&|^", *op.text);
}

static void require_bitwise_integer(Parser *p, const Expr *operand)
{
    if (!integer_type(operand->type) && !is_ordinal(operand->type))
        fail(p, operand->token, "bitwise operator requires integer operands");
}

static void check_shift_count(Parser *p, const Expr *left, const Expr *right)
{
    int64_t count;
    uint64_t wide;
    unsigned width = fixed_integer_width(is_ordinal(left->type) ? &i64_type : left->type);
    if (known_integer(right, &count)) {
        if (count < 0) fail(p, right->token, "shift count must be nonnegative");
        if (!width || count < width) return;
    } else if (!width || !known_wide_integer(right, &wide)) {
        return;
    }
    fail(p, right->token, "shift count must be less than the left operand's width");
}

static Type *assignment_context(Parser *p, const Expr *assignment)
{
    const Expr *target = assignment->operands.left;
    if (shift_operator(assignment->token)) {
        require_bitwise_integer(p, target);
        return NULL; /* The count has its own integer type. */
    }
    if (bitwise_assignment(assignment->token)) {
        require_bitwise_integer(p, target);
        return target->type;
    }
    return assignment->token.kind == TOK_COMPOUND_ASSIGN && !native_info(target->type) ? &i64_type : target->type;
}

/* A value binding at the root makes this a field expression instead. */
static SourceFile *expression_namespace(Parser *p, const Scope *scope, Expr *expr, bool diagnose)
{
    SourceFile *file = p->file;
    if (expr->kind == NAME_REF) {
        if (expr->token.kind == LOCAL_NAMESPACE_TOKEN) {
            Token head = expr->local_path_head;
            Binding binding = find_binding(scope, head);
            if (binding.local || binding.parameter || find_global(file, head) ||
                find_function(file, head) || find_entry(p, head, NULL) || find_table(p, head))
                fail(p, head, "ambiguous local path: it names both a value and a module");
            return configured_source(file, expr->token);
        }
        Binding binding = find_binding(scope, expr->token);
        if (binding.local || binding.parameter || expr->type_argument) return NULL;
    } else if (expr->kind == FIELD) {
        file = expression_namespace(p, scope, expr->operands.left, diagnose);
        if (!file) return NULL;
    } else {
        return NULL;
    }
    Import *import = visible_import(file, expr->token, expr->kind == FIELD);
    if (!import && diagnose && !find_global(file, expr->token))
        unbound(p, scope, expr->token, "unknown import namespace");
    return import && !import->member.text ? import->file : NULL;
}

static Function *named_function(Parser *p, const Scope *scope, Expr *expr, Type **cast_type, Statement **storage)
{
    SourceFile *file = p->file;
    if (expr->kind == FIELD) {
        file = expression_namespace(p, scope, expr->operands.left, cast_type != NULL);
        if (!file) return NULL;
    } else if (expr->kind == NAME_REF) {
        Binding binding = find_binding(scope, expr->token);
        if (binding.local && binding.local->type_value && cast_type) {
            binding.local->used = true;
            *cast_type = binding.local->type_value->type.resolved;
            return NULL;
        }
        if (binding.local || binding.parameter) return NULL;
        if (expr->type_argument) {
            if (cast_type) *cast_type = expr->type_argument->type.resolved;
            return NULL;
        }
    } else {
        return NULL;
    }
    Token name = expr->token;
    follow_import(&file, &name, expr->kind == FIELD);
    follow_value_alias(&file, &name);
    Function *f = find_function(file, name);
    if (f) return f;
    Statement *global = find_global(file, name);
    if (global) {
        if (storage) *storage = global;
        return NULL;
    }
    if (cast_type) {
        TypeAlias *alias = find_alias(file, name);
        if (alias) *cast_type = alias->resolved;
        else if (expr->kind == NAME_REF) *cast_type = builtin_type(expr->token);
        if (*cast_type) return NULL;
    }
    if (expr->kind == FIELD) fail(p, expr->token, "unknown function in imported file");
    if (cast_type) unbound(p, scope, expr->token, "unknown function");
    return NULL;
}

static bool resolve_body(Parser *p, Body *body, Scope scope, Type *expected, bool use_result);

static Type *pointer_type(Parser *p, Type *pointee, PointerAccess access, Token where)
{
    if (pointee == &meta_type) fail(p, where, "Type has no runtime layout");
    if (pointee->pointee && pointee->depth >= MAX_DEPTH)
        fail(p, where, "pointer type is too deeply nested");
    if (pointee == &u8_type && access == READ_POINTER)
        return &text_type;
    for (Type *t = p->pointers; t; t = t->next)
        if (t->pointee == pointee && t->pointer_access == access)
            return t;
    Type *t = &allocate(p)->type;
    include_type_depth(p, t, pointee);
    t->pointee = pointee;
    t->pointer_access = access;
    t->next = p->pointers;
    p->pointers = t;
    return t;
}

static Structure *new_shape(Parser *p, Token where, bool positional);
static void describe_type(char *buf, size_t size, const Type *type, bool writable);

static Type *new_slice(Parser *p, Type *element, PointerAccess access, Token where)
{
    static const char *const names[] = {"items", "count"};
    Structure *s = new_shape(p, where, false);
    Type *t = &s->type;
    include_type_depth(p, t, element);
    t->slice = pointer_type(p, element, access, where);
    Member **tail = &s->fields;
    for (size_t i = 0; i < 2; ++i) {
        Member *m = *tail = &allocate(p)->member;
        m->name = (Token){.kind = TOK_NAME, .text = names[i], .length = 5, .line = where.line};
        m->type = (TypeRef){.name = where, .resolved = i ? &i64_type : t->slice};
        tail = &m->next;
    }
    char *name = allocate(p)->spelling;
    describe_type(name, sizeof ((Node *)0)->spelling, t, false);
    t->name = (Token){.kind = TOK_NAME, .text = name, .length = strlen(name), .line = where.line};
    return t;
}

/* A pointer and count with the ordinary layout of a two-field structure.
   Dropping write access keeps the bytes, so both permissions use one C type. */
static Type *slice_type(Parser *p, Type *element, PointerAccess access, Token where)
{
    if (element == &meta_type) fail(p, where, "Type has no runtime layout");
    if (opaque_type(element)) fail(p, where, "a slice requires a known element size");
    if (element->depth >= MAX_DEPTH)
        fail(p, where, "slice type is too deeply nested");
    for (Structure *s = p->shapes; s; s = s->next)
        if (s->type.slice && s->type.slice->pointee == element && s->type.slice->pointer_access == access)
            return &s->type;
    Type *writable = new_slice(p, element, WRITE_POINTER, where);
    Type *read_only = new_slice(p, element, READ_POINTER, where);
    writable->slice_layout = read_only->slice_layout = writable;
    return access == WRITE_POINTER ? writable : read_only;
}

static void add_declared_alternative(Parser *p, Alternative **list, Type *type, Token where)
{
    if (has_alternative(*list, type))
        fail(p, where, "duplicate variant alternative");
    add_alternative(p, list, type);
}

typedef enum { STORAGE_TYPE, PLAIN_ALIAS, FUNCTION_RESULT } TypeUse;

static void finish_storage_type(Parser *p, TypeRef *type, TypeUse use)
{
    Alternative *list = NULL;
    for (TypeRef *part = type; part; part = part->next) {
        for (PointerLayer *layer = part->pointers; layer; layer = layer->next) {
            check_writable_type(p, part, layer->access == WRITE_POINTER);
            part->resolved = (layer->slice ? slice_type : pointer_type)(p, part->resolved, layer->access, part->name);
        }
        if (opaque_type(part->resolved) && (use != PLAIN_ALIAS || type->next)) {
            if (part->resolved != &void_type)
                fail(p, part->name, "opaque types can only be used through pointers");
            if (use != FUNCTION_RESULT || type->next)
                fail(p, part->name, "Void requires a pointer or a function result");
        }
        if (!type->next) continue;
        if (part->resolved->alternatives) {
            for (Alternative *a = part->resolved->alternatives; a; a = a->next)
                add_declared_alternative(p, &list, a->type, part->name);
        } else {
            add_declared_alternative(p, &list, part->resolved, part->name);
        }
    }
    if (list)
        type->resolved = variant_type(p, list);
}

static void resolve_declared_type(Parser *p, TypeRef *type, TypeUse use)
{
    for (TypeRef *part = type; part; part = part->next)
        resolve_type(p, part, NULL);
    finish_storage_type(p, type, use);
}

static void resolve_storage_type(Parser *p, TypeRef *type)
{
    resolve_declared_type(p, type, STORAGE_TYPE);
}

static bool has_failure(FailureSpec *errors, Type *type, bool panic)
{
    for (; errors; errors = errors->next)
        if (errors->type.resolved == type && errors->panic == panic) return true;
    return false;
}

static bool same_failures(FailureSpec *a, FailureSpec *b)
{
    if (a == b) return true;
    FailureSpec *other = b;
    while (a && other && has_failure(b, a->type.resolved, a->panic)) {
        a = a->next;
        other = other->next;
    }
    return !a && !other;
}

/* A caller that handles every failure in wanted also handles those in found. */
static bool failures_fit(FailureSpec *found, FailureSpec *wanted)
{
    for (; found; found = found->next)
        if (!has_failure(wanted, found->type.resolved, found->panic)) return false;
    return true;
}

static bool same_parameters(Member *a, Member *b)
{
    while (a && b && a->type.resolved == b->type.resolved) {
        a = a->next;
        b = b->next;
    }
    return !a && !b;
}

static void register_exception(Parser *p, Type *error)
{
    Alternative **types = &p->unit->program.exception_types;
    if (has_alternative(*types, error)) return;
    if (!error->tag) error->tag = TAG_FIRST_USER + p->next_tag++;
    add_alternative(p, types, error);
}

/* The callable ABI and effect checks use concrete entries, including for a union spelling. */
static void expand_failure_union(Parser *p, FailureSpec *entry)
{
    Alternative *a = entry->type.resolved->alternatives;
    if (!a) return;
    entry->type = (TypeRef){.name = entry->type.name, .resolved = a->type};
    for (a = a->next; a; a = a->next) {
        FailureSpec *member = &allocate(p)->failure_spec;
        *member = *entry;
        member->type.resolved = a->type;
        entry->next = member;
        entry = member;
    }
}

static void check_declared_failures(Parser *p, FailureSpec *errors)
{
    for (FailureSpec *m = errors; m; m = m->next) {
        finish_storage_type(p, &m->type, STORAGE_TYPE);
        expand_failure_union(p, m);
        Type *type = m->type.resolved;
        if (!structure_type(type)) fail(p, m->type.name, "throws requires a structure type");
        for (FailureSpec *prev = errors; prev != m; prev = prev->next)
            if (prev->type.resolved == type)
                fail(p, m->type.name, prev->panic == m->panic ? "duplicate exception type" :
                     "one contract cannot declare an exception as both checked and panic");
        register_exception(p, type);
    }
}

/* Parameter names and the mutability of a by-value parameter's local copy
   do not affect a positional call. Pointee permissions are part of its type. */
static Type *callable_type(Parser *p, Member *parameters, Type *result, FailureSpec *errors)
{
    Type **tail = &p->unit->program.callables;
    size_t id = 1;
    for (; *tail; tail = &(*tail)->next, ++id) {
        Type *t = *tail;
        if (t->call_result == result &&
            same_failures(t->errors, errors) && same_parameters(t->parameters, parameters))
            return t;
    }
    Type *t = *tail = &allocate(p)->type;
    t->name = (Token){.text = "function", .length = 8};
    t->call_result = result;
    t->errors = errors;
    t->parameters = parameters;
    t->callable_id = id;
    include_type_depth(p, t, result);
    for (Member *m = parameters; m; m = m->next)
        include_type_depth(p, t, m->type.resolved);
    return t;
}

/* A bare name can denote a type or a value. Pointer, union and callable
   syntax always denote types. Leave unresolved alias chains to the same
   dependency walk as type aliases; on return the target's kind is known. */
static bool resolve_value_alias(Parser *p, TypeAlias *alias, TypeRef *part)
{
    if (part != &alias->target || alias->callable || part->next || part->pointers ||
        (!part->qualifiers && builtin_type(part->name)))
        return false;
    Token name = part->name;
    SourceFile *file = type_name_file(p, part, &name);
    follow_value_alias(&file, &name);
    if (!find_function(file, name) && !find_global(file, name))
        return false;
    alias->file->has_value_aliases = true;
    alias->value_file = file;
    alias->value_name = name;
    alias->pending = NULL;
    return true;
}

/* Walk forward and cross-file dependencies once, without using the C stack.
   Each right-hand side looks up names in its own declaring file. */
static void resolve_alias(Parser *p, TypeAlias *root)
{
    if (root->resolved || root->value_file) return;
    for (TypeAlias *a = root; a; ) {
        p->file = a->file;
        TypeRef *part = a->pending;
        if (part) {
            if (resolve_value_alias(p, a, part)) {
                a = a->parent;
                continue;
            }
            TypeAlias *dependency = resolve_type(p, part, NULL);
            if (dependency) {
                if (dependency == root || dependency->parent)
                    fail(p, part->name, "cyclic type alias");
                dependency->parent = a;
                a = dependency;
            } else {
                a->pending = part->next;
                if (!a->pending && a->pending_parameter) {
                    a->pending_parameter = a->pending_parameter->next;
                    a->pending = a->pending_parameter ? &a->pending_parameter->type : &a->target;
                } else if (!a->pending && a->pending_error) {
                    a->pending = &a->pending_error->type;
                    a->pending_error = a->pending_error->next;
                }
            }
        } else {
            TypeUse use = a->callable ? FUNCTION_RESULT : PLAIN_ALIAS;
            finish_storage_type(p, &a->target, use);
            a->resolved = a->target.resolved;
            if (a->callable) {
                for (Member *m = a->parameters; m; m = m->next)
                    finish_storage_type(p, &m->type, STORAGE_TYPE);
                check_declared_failures(p, a->errors);
                a->resolved = callable_type(p, a->parameters, a->resolved, a->errors);
            }
            a = a->parent;
        }
    }
}

static Type *array_type(Parser *p, Type *element, int64_t length, Token where)
{
    if (element == &meta_type) fail(p, where, "Type has no runtime layout");
    if (opaque_type(element))
        fail(p, where, "opaque types can only be used through pointers");
    if (element->element && element->depth >= MAX_DEPTH)
        fail(p, where, "array type is too deeply nested");
    Type **arrays = &p->unit->program.arrays;
    for (Type *t = *arrays; t; t = t->next)
        if (t->element == element && t->length == length)
            return t;
    Type *t = &allocate(p)->type;
    include_type_depth(p, t, element);
    t->element = element;
    t->length = length;
    t->array_id = *arrays ? (*arrays)->array_id + 1 : 1;
    t->next = *arrays;
    *arrays = t;
    return t;
}

static int64_t resolve_array_length(Parser *p, const Scope *scope, Expr *expr)
{
    int64_t length;
    resolve(p, scope, expr, &i64_type);
    if (!constant_integer(expr, &length))
        fail(p, expr->token, "array length must be a compile-time integer");
    if (length <= 0)
        fail(p, expr->token, "array length must be positive in this compiler");
    return length;
}

static Type *resolve_dimensions(Parser *p, const Scope *scope, Type *element,
                                const ArrayDimension *dimensions, Token where)
{
    for (const ArrayDimension *d = dimensions; d; d = d->outer) {
        int64_t length = d->length ? resolve_array_length(p, scope, d->length) : 0;
        element = array_type(p, element, length, where);
    }
    return element;
}

static void infer_type(Parser *p, Expr *expr);

/* Reflection needs a settled type during body checking. Preserve the caller's
   source file across inference, which follows edges into other modules. */
static Type *reflection_type(Parser *p, Expr *expr)
{
    SourceFile *file = p->file;
    if (!expr->type_known) {
        if (expr->inference) fail(p, expr->token, "recursive reflection requires an explicit result type");
        infer_type(p, expr);
    }
    p->file = file;
    if (!expr->type)
        fail(p, expr->token, "reflection needs a known type; annotate the function result");
    return expr->type;
}

static Type *type_value(Parser *p, const Scope *scope, Expr *expr, Token *name, bool explicit_type);

static Structure *new_shape(Parser *p, Token where, bool positional)
{
    Structure *s = &allocate(p)->structure;
    s->file = p->file;
    s->shape_id = ++p->next_shape_id;
    s->positional = positional;
    s->type.record = s;
    s->type.name = where; /* Source location. The generated C tag uses shape_id. */
    s->next = p->shapes;
    p->shapes = s;
    return s;
}

static Token positional_field(Parser *p, size_t index, size_t line)
{
    Node *slot = allocate(p);
    int length = snprintf(slot->identifier, sizeof slot->identifier, "_%zu", index);
    return (Token){.text = slot->identifier, .length = (size_t)length, .line = line};
}

/* Only the ordered input types matter. Local parameter names, captures,
   result and failures belong to the callable, not the argument storage. */
static Type *parameter_structure(Parser *p, Type *callable, Token where)
{
    if (!callable->call_result) fail(p, where, "paramsof requires a callable");
    for (Structure *s = p->shapes; s; s = s->next)
        if (s->parameter_list && same_parameters(s->fields, callable->parameters)) return &s->type;
    Structure *s = new_shape(p, where, true);
    s->parameter_list = true;
    size_t index = 0;
    Member **tail = &s->fields;
    for (Member *param = callable->parameters; param; param = param->next) {
        Type *type = param->type.resolved;
        Member *field = *tail = &allocate(p)->member;
        field->name = positional_field(p, index++, where.line);
        field->type = (TypeRef){.name = where, .resolved = type};
        field->writable = !is_ordinal(type);
        s->needs_initializer |= needs_initializer(type);
        tail = &field->next;
    }
    return &s->type;
}

static Type *named_type_operand(Parser *p, const Scope *scope, Expr *expr, Token *spelling)
{
    if (spelling) *spelling = expr->token;
    if (expr->kind == TYPE_OF || expr->kind == PARAMS_OF) {
        bool outer = p->unevaluated;
        p->unevaluated = true;
        Expr *operand = expr->memory.operand;
        if (!expr->memory.object) {
            Token unused;
            Type *type = type_value(p, scope, operand, &unused, false);
            if (!type) {
                resolve(p, scope, operand, NULL);
                type = reflection_type(p, operand);
            } else if (expr->kind == TYPE_OF) type = &meta_type;
            if (expr->kind == PARAMS_OF) type = parameter_structure(p, type, expr->token);
            expr->memory.object = type;
        }
        p->unevaluated = outer;
        Type *type = expr->memory.object;
        if (spelling) *spelling = type->record && type->record->shape_id ? (Token){.text = ""} : type->name;
        return type;
    }
    SourceFile *file = p->file;
    if (expr->kind == NAME_REF) {
        Binding value = find_binding(scope, expr->token);
        if (value.local && value.local->type_value) {
            value.local->used = true;
            if (spelling) *spelling = value.local->type_value->type.name;
            return value.local->type_value->type.resolved;
        }
        if (value.local || value.parameter) return NULL;
        Type *type = expr->type_argument ? expr->type_argument->type.resolved : builtin_type(expr->token);
        if (type == &structure_parameter_type)
            fail(p, expr->token, "Structure requires a direct function parameter");
        if (type) {
            if (!spelling) use_type_layout(p, type);
            else if (expr->type_argument) *spelling = expr->type_argument->type.name;
            return type;
        }
        RangeTable *table = find_table(p, expr->token);
        if (table) return &table->key_type;
    } else if (expr->kind == FIELD) {
        file = expression_namespace(p, scope, expr->operands.left, false);
        if (!file) return NULL;
    } else return NULL;
    Token name = expr->token;
    follow_import(&file, &name, expr->kind == FIELD);
    if (spelling) *spelling = name;
    if (file != p->file) {
        RangeTable *table = file_table(p, file, name);
        if (table) return &table->key_type;
    }
    TypeAlias *alias = find_alias(file, name);
    if (alias) return alias->resolved;
    Structure *s = find_structure(file, name);
    return s ? &s->type : NULL;
}

static bool postfix_dereference(const Expr *expr)
{
    return expr->kind == DEREFERENCE && expr->token.text > expr->operands.right->token.text;
}

/* Names, postfix @, | and brackets can spell either a type or a value.
   Decide after declarations are indexed, using the operand's lexical scope. */
static Type *memory_operand_type(Parser *p, const Scope *scope, Expr *expr)
{
    if (expr->kind == TYPE_PATTERN) {
        resolve_storage_type(p, &expr->pattern);
        return expr->pattern.resolved;
    }
    if (expr->kind == INDEX) {
        Expr *base = expr;
        while (base->kind == INDEX) base = base->operands.left;
        Type *element = memory_operand_type(p, scope, base);
        if (!element) return NULL;
        ArrayDimension *dims = NULL, **tail = &dims;
        for (Expr *part = expr; part != base; part = part->operands.left) {
            *tail = &allocate(p)->dimension;
            (*tail)->length = part->operands.right;
            tail = &(*tail)->outer;
        }
        return resolve_dimensions(p, scope, element, dims, base->token);
    }
    if (postfix_dereference(expr)) {
        Type *base = memory_operand_type(p, scope, expr->operands.right);
        return base ? pointer_type(p, base, READ_POINTER, expr->token) : NULL;
    }
    if (expr->kind == BITWISE && expr->token.kind == '|') {
        Type *left = memory_operand_type(p, scope, expr->operands.left);
        if (!left) return NULL;
        Type *right = memory_operand_type(p, scope, expr->operands.right);
        if (!right) fail(p, expr->token, "expected a type in variant operand");
        Alternative *list = NULL;
        Type *parts[] = {left, right};
        for (size_t i = 0; i < 2; ++i) {
            if (parts[i] == &meta_type) fail(p, expr->token, "Type has no runtime layout");
            if (opaque_type(parts[i])) fail(p, expr->token, "opaque types can only be used through pointers");
            if (parts[i]->alternatives)
                for (Alternative *a = parts[i]->alternatives; a; a = a->next)
                    add_declared_alternative(p, &list, a->type, expr->token);
            else add_declared_alternative(p, &list, parts[i], expr->token);
        }
        return variant_type(p, list);
    }
    return named_type_operand(p, scope, expr, NULL);
}

/* A bare range name in a value context still denotes the iterable table. */
static Type *type_value(Parser *p, const Scope *scope, Expr *expr, Token *name, bool explicit_type)
{
    if (expr->kind == NAME_REF || expr->kind == FIELD || expr->kind == TYPE_OF || expr->kind == PARAMS_OF) {
        Type *type = named_type_operand(p, scope, expr, name);
        if (type && type->keys && !explicit_type) {
            if (expr->kind == NAME_REF && !expr->type_argument && !find_binding(scope, expr->token).local)
                return NULL;
            if (expr->kind == FIELD && expr->operands.left->kind == NAME_REF) {
                SourceFile *module = configured_source(p->file, expr->operands.left->token);
                if (module && file_table(p, module, expr->token)) return NULL;
            }
        }
        return type;
    }
    if (!explicit_type) {
        Expr *base = expr;
        while (base->kind == INDEX || postfix_dereference(base) ||
               (base->kind == BITWISE && base->token.kind == '|'))
            base = base->kind == DEREFERENCE ? base->operands.right : base->operands.left;
        if (base != expr && !type_value(p, scope, base, name, false)) return NULL;
    }
    *name = (Token){.text = ""};
    return memory_operand_type(p, scope, expr);
}

/* T@(arg) casts when T names a type. A value such as callback@(arg)
   still dereferences and calls the stored function. */
static Type *pointer_cast_target(Parser *p, const Scope *scope, Expr *callee)
{
    if (callee->kind != TYPE_PATTERN) {
        Expr *base = callee;
        while (postfix_dereference(base)) base = base->operands.right;
        if (base == callee || (base->kind != NAME_REF && base->kind != FIELD)) return NULL;
    }
    return memory_operand_type(p, scope, callee);
}

/* A bound can mention another record before its layout is visited. */
static Type *field_type(Parser *p, Structure *record, Member *field)
{
    Type *element = field->type.resolved;
    if (!element) {
        p->file = record->file;
        fail(p, field->name, "recursive array field length");
    }
    if (field->dimensions && !element->element) {
        SourceFile *file = p->file;
        p->file = record->file;
        field->type.resolved = NULL;
        field->type.resolved = resolve_dimensions(p, &(Scope){0}, element, field->dimensions, field->name);
        p->file = file;
    }
    return field->type.resolved;
}

static Expr *alternative_value(const Expr *expr)
{
    return retains_condition(expr) ? expr->branch->condition : body_result(&expr->branch->no);
}

static bool is_equality(int op)
{
    return op == TOK_EQ || op == TOK_NE;
}

static void mark_scalar_operand(Expr *expr)
{
    if (!expr || expr->kind != CONDITIONAL)
        return;
    expr->branch->scalar_operand = true;
    mark_scalar_operand(body_result(&expr->branch->yes));
    mark_scalar_operand(alternative_value(expr));
}

static bool is_zero_literal(const Expr *expr)
{
    return expr->kind == LITERAL && expr->type == &i64_type && expr->value == 0;
}

static bool accepts_byte_literal(Parser *p, const Expr *expr)
{
    /* Range members can also resolve to LITERAL, but retain their declared type. */
    if (expr->kind != LITERAL || expr->token.kind != TOK_INTEGER || expr->type != &i64_type)
        return false;
    if (expr->value < 0 || expr->value > UINT8_MAX)
        fail(p, expr->token, "integer literal outside U8 range (0 to 255)");
    return true;
}

static bool is_integer_literal(const Expr *expr)
{
    return expr->kind == WIDE_INTEGER || (expr->kind == LITERAL && expr->token.kind == TOK_INTEGER);
}

static bool accepts_numeric_context(const Expr *operand)
{
    return operand->kind == REAL_LITERAL || is_integer_literal(operand) ||
           (operand->kind == NAME_REF && operand->binding && operand->binding->placeholder);
}

static bool literal_fits(const Expr *expr, const IntegerRange *range)
{
    if (expr->kind == WIDE_INTEGER) return expr->magnitude <= range->max;
    return expr->value >= range->min && (expr->value < 0 || (uint64_t)expr->value <= range->max);
}

static bool infers_branch_type(const Expr *expr)
{
    return !expr->expected && !expr->discarded &&
           (expr->kind == MATCH || (expr->kind == CONDITIONAL && !expr->branch->scalar_operand));
}

static TypeSources type_sources(Expr *expr)
{
    if (expr->kind == RESULT_BLOCK) {
        ReturnBlock *block = expr->result_block;
        /* Explicit returns already contribute their operands, including
           a final return. Only an expression body contributes a tail. */
        if (block->sites) return (TypeSources){.returns = block->sites};
        return (TypeSources){.first = body_result(&block->body)};
    }
    if (expr->kind == MATCH && infers_branch_type(expr))
        return (TypeSources){.arm = expr->match->arms};
    return (TypeSources){.first = expr->type_source, .second = expr->second_type_source};
}

static Expr *next_source(TypeSources *sources)
{
    while (sources->returns) {
        Expr *site = sources->returns;
        sources->returns = site->returned.next;
        if (!site->unevaluated) return site->returned.value;
    }
    if (sources->arm) {
        MatchArm *arm = sources->arm;
        sources->arm = arm->next;
        return body_result(&arm->body);
    }
    Expr *value = sources->first;
    sources->first = sources->second;
    sources->second = NULL;
    return value;
}

static Type *evaluate_type(Parser *p, Expr *expr);

/* Retain lexical bindings until an inferred callee or store target supplies its input types. */
static const Scope *save_scope(Parser *p, const Scope *scope)
{
    Scope *saved = &allocate(p)->scope;
    *saved = *scope;
    if (scope->parent)
        saved->parent = save_scope(p, scope->parent);
    return saved;
}

static Type *anonymous_structure(Parser *p, const Scope *scope, Expr *value)
{
    Expr *first = value->construct.items;
    bool positional = !first->label.text;
    for (Expr *item = first; item; item = item->next_argument) {
        if ((!item->label.text) != positional)
            fail(p, item->token, "cannot mix positional and labeled structure fields");
        if (!positional)
            for (Expr *prev = first; prev != item; prev = prev->next_argument)
                if (same_name(prev->label, item->label)) fail(p, item->label, "duplicate field initializer");
        resolve(p, scope, item, NULL);
        reflection_type(p, item);
    }
    for (Structure *s = p->shapes; s; s = s->next) {
        if (s->parameter_list || s->type.slice || s->positional != positional) continue;
        Member *m = s->fields;
        Expr *item = first;
        while (item && m && item->type == m->type.resolved && (positional || same_name(item->label, m->name))) {
            item = item->next_argument;
            m = m->next;
        }
        if (!item && !m) return &s->type;
    }
    Structure *s = new_shape(p, value->token, positional);
    size_t index = 0;
    Member **tail = &s->fields;
    for (Expr *item = first; item; item = item->next_argument) {
        Member *m = *tail = &allocate(p)->member;
        m->name = positional ? positional_field(p, index++, item->token.line) : item->label;
        m->type.resolved = item->type;
        m->type.name = item->token;
        s->needs_initializer |= needs_initializer(item->type);
        tail = &m->next;
    }
    return &s->type;
}

static void resolve_constructor(Parser *p, const Scope *scope, Expr *expr)
{
    TypeRef *type = &expr->construct.type;
    resolve_type(p, type, NULL);
    expr->type = type->name.text ? type->resolved : expr->expected;
    if (!type->name.text && expr->expected && expr->expected->alternatives) {
        expr->type = NULL;
        for (Alternative *a = expr->expected->alternatives; a; a = a->next) {
            if (!structure_type(a->type)) continue;
            if (expr->type)
                fail(p, expr->token, "name the structure when several variant alternatives are structures");
            expr->type = a->type;
        }
    }
    if (!type->name.text && !expr->expected && expr->construct.items) {
        expr->type = anonymous_structure(p, scope, expr);
        return;
    }
    if (expr->type && expr->type->slice)
        fail(p, expr->token, "make a slice from an array, or from a pointer and a count, as in 'items[0 to count]'");
    if (!expr->type || !expr->type->record)
        fail(p, expr->token, "initializer needs a structure type");
    Expr *first = expr->construct.items;
    if (first && expr->type->record->parameter_list && first->label.text)
        fail(p, first->label, "parameter lists require positional initializers");
    if (first && expr->type->record->native && !first->label.text)
        fail(p, first->token, "use field labels to initialize a native record");
    Member *field = expr->type->record->fields;
    for (Expr *item = first; item; item = item->next_argument) {
        if ((item->label.text != NULL) != (first->label.text != NULL))
            fail(p, item->token, "cannot mix positional and labeled structure fields");
        if (item->label.text) {
            for (Expr *prev = first; prev != item; prev = prev->next_argument)
                if (same_name(prev->label, item->label))
                    fail(p, item->label, "duplicate field initializer");
            field = find_member(expr->type->record->fields, item->label);
            if (!field)
                fail(p, item->label, "unknown structure field");
        }
        if (!field)
            fail(p, item->token, "too many structure initializers");
        resolve(p, scope, item, field_type(p, expr->type->record, field));
        field = field->next;
    }
    if (first && !first->label.text && field)
        fail(p, expr->token, "too few structure initializers");
}

/* Required fields are known once all by-value layouts have been checked. */
static void check_omitted_fields(Parser *p, const Expr *expr)
{
    Expr *first = expr->construct.items;
    if (!expr->type->record->needs_initializer || (first && !first->label.text)) return;
    for (Member *m = expr->type->record->fields; m; m = m->next) {
        if (m->initial || !needs_initializer(m->type.resolved)) continue;
        Expr *item = first;
        while (item && !same_name(m->name, item->label))
            item = item->next_argument;
        if (!item) {
            char message[192];
            snprintf(message, sizeof message, "field '%.*s' requires an explicit initializer",
                     (int)(m->name.length < 140 ? m->name.length : 140), m->name.text);
            fail(p, expr->token, message);
        }
    }
}

static void defer_inputs(Parser *p, Expr *operation, const Scope *scope)
{
    PendingInput *input = &allocate(p)->input;
    *input = (PendingInput){.failures = p->failures, .operation = operation, .scope = save_scope(p, scope),
                            .init = p->init, .next = p->pending_inputs};
    p->pending_inputs = input;
}

static Type *checked_callable(Parser *p, const Expr *callee)
{
    Type *type = callee->type;
    if (type->call_result) return type;
    if (callee->kind == NAME_REF && callee->binding && callee->binding->module_storage)
        fail(p, callee->token, "module binding cannot be called");
    if (callee->kind == NAME_REF)
        fail(p, callee->token, callee->binding ? "local cannot be called" : "parameter cannot be called");
    fail(p, callee->token, "call requires a function value");
}

/* Replace the arguments of a variadic parameter with one array literal, before
   inference and conversions see the call. '..items' passes an existing slice. */
static void pack_arguments(Parser *p, Expr *call, Function *f)
{
    if (f->c_variadic && call->call.spread.kind)
        fail(p, call->call.spread, "a variadic C function does not accept a spread");
    if (!f->variadic) return;
    Expr **tail = &call->call.arguments;
    for (Member *m = f->parameters; m->next; m = m->next) {
        if (!*tail) fail(p, call->token, "too few arguments");
        tail = &(*tail)->next_argument;
    }
    if (call->call.spread.kind) {
        if (!*tail || (*tail)->next_argument)
            fail(p, call->call.spread, "a spread must supply every variadic argument");
        call->call.spread = (Token){0};
        return;
    }
    Expr *first = *tail;
    Expr *pack = node(p, ARRAY_LITERAL, first ? first->token : call->token);
    pack->array.items = first;
    for (Expr *arg = first; arg; arg = arg->next_argument) {
        include_child(p, pack, arg);
        ++pack->array.length;
    }
    include_child(p, call, pack);
    *tail = pack;
}

/* C receives these after its default promotions, without a declared type. */
static void check_c_variadic(Parser *p, Expr *call)
{
    Function *f = call->call.target;
    if (!f || !f->c_variadic) return;
    Expr *arg = call->call.arguments;
    for (Member *m = f->parameters; m; m = m->next) arg = arg->next_argument;
    for (; arg; arg = arg->next_argument) {
        Type *t = arg->type;
        if (t->element) {
            arg->expected = pointer_type(p, t->element, arg->writable ? WRITE_POINTER : READ_POINTER, arg->token);
            continue;
        }
        bool number = integer_type(t) || is_float(t) || is_ordinal(t) || t == &bool_type || t == &rune_type;
        if (arg->kind == WIDE_INTEGER) fail(p, arg->token, "integer literal exceeds I64 range");
        if (!number && (!t->pointee || t->slice))
            fail(p, arg->token, "a variadic C argument must be a number, Bool, Rune, pointer or array");
    }
}

static void resolve_arguments(Parser *p, const Scope *scope, Expr *call, Member *param)
{
    if (call->call.spread.kind) {
        resolve(p, scope, call->call.arguments, NULL);
        return;
    }
    for (Expr *arg = call->call.arguments; arg; arg = arg->next_argument) {
        if (!param) {
            if (!call->call.target || !call->call.target->c_variadic) fail(p, arg->token, "too many arguments");
            resolve(p, scope, arg, NULL);
            continue;
        }
        if (!param->structure_parameter) {
            if (!arg->file) resolve(p, scope, arg, param->type.resolved);
            /* Inference already resolved this argument. Check the entire
               specialized signature, including permissions and throws. */
            else if (!arg->expected && arg->type != param->type.resolved) {
                arg->expected = param->type.resolved;
                fit_callable(p, scope, arg, arg->expected);
            }
        }
        param = param->next;
    }
    if (param) fail(p, call->token, "too few arguments");
}

static FailureScope *failure_scope(Parser *p, Function *function, Expr *protected_call)
{
    FailureScope *scope = &allocate(p)->failure_scope;
    scope->function = function;
    scope->protected_call = protected_call;
    if (protected_call) scope->outer = p->failures;
    return scope;
}

static void record_failure(Parser *p, FailureScope *scope, Type *type, bool panic, Token where)
{
    for (; scope; scope = scope->outer) {
        if (scope->handler_arm)
            fail(p, where, "failure escapes an exception handler arm; select a wrapper or handle the failure here");
        Expr *call = scope->protected_call;
        if (call) {
            if (panic && call->call.failure_suffix == '?') {
                call->call.argument_panic_bypasses_handlers = true;
                continue;
            }
            for (MatchArm *arm = call->call.handlers->arms; arm; arm = arm->next) {
                if (!arm->labels) return;
                for (Expr *label = arm->labels; label; label = label->next_argument) {
                    Type *pattern = label->pattern.resolved;
                    if (pattern == type || has_alternative(pattern->alternatives, type)) {
                        label->handles_failure = true;
                        if (!has_alternative(arm->caught_types, type))
                            add_alternative(p, &arm->caught_types, type);
                        return;
                    }
                }
            }
        } else {
            Function *f = scope->function;
            if (has_failure(body_failures(f), type, panic)) return;
            char message[192];
            snprintf(message, sizeof message, "%s '%.*s' must be handled or declared in throws%s",
                     panic ? "panic" : "checked exception",
                     (int)(type->name.length < 100 ? type->name.length : 100), type->name.text,
                     panic ? " with a trailing '!'" : "");
            fail(p, where, message);
        }
    }
    /* An explicitly propagated failure at the program boundary is reported by main. */
}

static void propagate_call_failure(Parser *p, Expr *call, FailureSpec *error)
{
    if (error->panic && call->call.failure_suffix == '?')
        fail(p, call->token, "call that can panic requires '!' or '!:'");
    record_failure(p, call->call.failure_scope, error->type.resolved, error->panic, call->token);
}

static void check_call_contract(Parser *p, Expr *call)
{
    FailureSpec *errors = call->call.target ? call->call.target->errors : call->call.callee->type->errors;
    int suffix = call->call.failure_suffix;
    if (suffix && !errors)
        fail(p, call->token, "exception suffix requires a fallible function");
    if (suffix != '!' && (suffix || !call->unevaluated))
        for (FailureSpec *m = errors; m; m = m->next)
            if (m->panic) fail(p, call->token, "call that can panic requires '!' or '!:'");
    if (errors && !suffix && !call->unevaluated)
        fail(p, call->token, "checked call requires '?' or '?:', or use '!' to allow panics");
}

static void resolve_type_names(Parser *p)
{
    for (TypeNameLiteral *name = p->type_names; name; name = name->next) {
        p->file = name->file;
        resolve_type(p, &name->operand, &name->literal->text.spelling);
        name->literal->text.length = (int64_t)name->literal->text.spelling.length + 1;
    }
    p->type_names = NULL;
}

static void check_fixed_signature(Parser *p, Function *f, TypeRef *type)
{
    if (!f->generic) return;
    for (; type && type->name.text; type = type->next) {
        Member *m = type->qualifiers ? NULL : find_member(f->parameters, type->name);
        if (m && m->compile_time)
            fail(p, type->name, "a Type parameter cannot determine this function's runtime signature");
    }
}

static bool matches_capture_contract(Type *actual, Type *wanted)
{
    return wanted && wanted->call_result && !wanted->closure && actual && actual->closure &&
           actual->call_result == wanted->call_result && same_parameters(actual->parameters, wanted->parameters) &&
           same_failures(actual->errors, wanted->errors);
}

/* A signature annotation on a local or result constrains invocation. When
   the initializer has a concrete environment it also supplies its layout. */
static Type *concrete_result(Parser *p, Expr *value, Type *contract)
{
    if (transfers_control(value)) return &never_type;
    TypeSources paths = {0};
    if (value->kind == RESULT_BLOCK) paths = type_sources(value);
    else if (value->kind == CONDITIONAL)
        paths = (TypeSources){.first = body_result(&value->branch->yes), .second = alternative_value(value)};
    else if (value->kind == MATCH) paths.arm = value->match->arms;
    else {
        if (value->kind == FUNCTION_REF && !value->function->captures) return contract;
        Type *actual = reflection_type(p, value);
        if (!matches_capture_contract(actual, contract)) return contract;
        value->expected = actual;
        return actual;
    }
    Type *common = NULL;
    for (Expr *path; (path = next_source(&paths)); ) {
        Type *t = concrete_result(p, path, contract);
        if (t == &never_type) continue;
        if (common && common != t) fail(p, path->token, "callable result needs a single capture layout");
        common = t;
    }
    if (common && common->closure) {
        value->expected = value->type = common;
        value->type_known = true;
        if (value->kind == RESULT_BLOCK) value->result_block->expected = common;
        return common;
    }
    return contract;
}

static void concrete_storage(Parser *p, TypeRef *storage, Expr *value)
{
    Type *contract = storage->resolved;
    if (value && contract && contract->call_result && !contract->closure) {
        Type *actual = concrete_result(p, value, contract);
        if (actual->closure) storage->resolved = actual;
    }
}

static void resolve_failures(Parser *p, Function *f, FailureSpec *errors)
{
    for (FailureSpec *m = errors; m; m = m->next) {
        check_fixed_signature(p, f, &m->type);
        for (TypeRef *part = &m->type; part; part = part->next)
            resolve_type(p, part, NULL);
    }
    check_declared_failures(p, errors);
}

static Type *resolve_callback(Parser *p, Function *f, TypeAlias *signature)
{
    for (Member *m = signature->parameters; m; m = m->next) {
        check_fixed_signature(p, f, &m->type);
        resolve_storage_type(p, &m->type);
    }
    check_fixed_signature(p, f, &signature->target);
    resolve_declared_type(p, &signature->target, FUNCTION_RESULT);
    resolve_failures(p, f, signature->errors);
    return callable_type(p, signature->parameters, signature->target.resolved, signature->errors);
}

static void resolve_signature(Parser *p, Function *f)
{
    if (f->generic_parameters) return;
    for (Member *m = f->parameters; m; m = m->next) {
        if (m->compile_time || m->structure_parameter) continue;
        if (!m->type.name.text && !m->type.resolved)
            fail(p, m->name, "expected ':' after parameter name");
        if (m->callback) {
            m->type.resolved = resolve_callback(p, f, m->callback);
            continue;
        }
        check_fixed_signature(p, f, &m->type);
        resolve_storage_type(p, &m->type);
        check_writable_type(p, &m->type, m->writable);
        if (m->writable && borrows_items(m->type.resolved))
            fail(p, m->name, m->type.resolved->slice ? "rebinding slice parameters is not supported yet" :
                                                       "rebinding pointer parameters is not supported yet");
    }
    check_fixed_signature(p, f, &f->result);
    resolve_declared_type(p, &f->result, FUNCTION_RESULT);
    resolve_failures(p, f, f->errors);
}

/* Keep type operands out of the runtime argument list, preserving value argument order. */
static Member *collect_type_arguments(Parser *p, const Scope *scope, Expr *call, Function *definition)
{
    if (call->call.spread.kind)
        fail(p, call->call.spread, "a structure cannot supply compile-time Type arguments");
    Member *types = NULL, **tail = &types;
    Expr **at = &call->call.arguments;
    for (Member *m = definition->parameters; m; m = m->next) {
        Expr *arg = *at;
        if (!arg) fail(p, call->token, "too few arguments");
        if (m->compile_time || m->structure_parameter) {
            Token spelling = {.text = ""};
            Type *type;
            if (m->structure_parameter) {
                resolve(p, scope, arg, NULL);
                type = reflection_type(p, arg);
                if (!structure_type(type)) fail(p, arg->token, "Structure parameter requires a structure value");
                at = &arg->next_argument;
            } else {
                type = type_value(p, scope, arg, &spelling, true);
                if (!type) fail(p, arg->token, "expected a type for this Type argument");
                if (!spelling.text) spelling.text = "";
                *at = arg->next_argument;
            }
            Member *bound = *tail = &allocate(p)->member;
            bound->name = m->name;
            bound->compile_time = m->compile_time;
            bound->structure_parameter = m->structure_parameter;
            bound->type = (TypeRef){.name = spelling, .resolved = type};
            tail = &bound->next;
        } else {
            if (m->type.resolved->call_result) {
                resolve(p, scope, arg, m->type.resolved);
                TypeRef storage = m->type;
                concrete_storage(p, &storage, arg);
                if (storage.resolved->closure) {
                    Member *bound = *tail = &allocate(p)->member;
                    bound->name = m->name;
                    bound->type = storage;
                    tail = &bound->next;
                }
            }
            at = &arg->next_argument;
        }
    }
    if (*at) fail(p, (*at)->token, "too many arguments");
    return types;
}

/* The last layer written is the outermost one in the argument's type. */
static Type *peel_layers(Parser *p, const PointerLayer *layer, Type *actual, Token where)
{
    if (!layer) return actual;
    actual = peel_layers(p, layer->next, actual, where);
    Type *pointer = layer->slice ? actual->slice : actual;
    if (!pointer || !pointer->pointee)
        fail(p, where, layer->slice ? "expected a slice while inferring a generic type" :
                                      "expected a pointer while inferring a generic type");
    return pointer->pointee;
}

/* Infer the named base of a pointer pattern. The normal argument check
   still checks every pointer layer on the specialized parameter. A union
   does not identify a unique binding, so it supplies no evidence. */
static void infer_argument(Parser *p, Member *slots, TypeRef *formal, Type *actual, Token where)
{
    if (!formal->type_argument || formal->next) return;
    Member *slot = find_member(slots, formal->type_argument->name);
    if (!slot) return; /* Already supplied explicitly. */
    actual = peel_layers(p, formal->pointers, actual, where);
    if (slot->type.resolved && slot->type.resolved != actual)
        fail(p, where, "conflicting inferred types for a generic parameter");
    slot->type.resolved = actual;
    slot->type.name = actual->name.text ? actual->name : (Token){.text = ""};
}

static void infer_callback(Parser *p, Member *slots, TypeAlias *signature, Type *actual, Token where)
{
    if (!actual->call_result)
        fail(p, where, "expected a callback");
    Member *input = actual->parameters;
    for (Member *m = signature->parameters; m; m = m->next) {
        if (!input) fail(p, where, "too few callback parameters");
        infer_argument(p, slots, &m->type, input->type.resolved, where);
        input = input->next;
    }
    if (input) fail(p, where, "too many callback parameters");
    infer_argument(p, slots, &signature->target, actual->call_result, where);
}

static Member *collect_generic_type_arguments(Parser *p, const Scope *scope, Expr *call,
                                              Function *definition)
{
    Expr *callee = call->kind == CALL ? call->call.callee : call;
    Member *written = callee->generic_arguments;
    Member *types = NULL, **tail = &types, *slots = NULL;
    for (Member *m = definition->generic_parameters; m; m = m->next) {
        Member *slot = *tail = &allocate(p)->member;
        slot->name = m->name;
        slot->compile_time = true;
        tail = &slot->next;
        if (written) {
            if (written->type_query) {
                slot->type.resolved = named_type_operand(p, scope, written->type_query, &slot->type.name);
                if (slot->type.resolved == &meta_type)
                    fail(p, written->type_query->token, "Type has no runtime layout");
                if (!slot->type.name.text) slot->type.name.text = "";
            } else {
                slot->type = written->type;
                resolve_declared_type(p, &slot->type, PLAIN_ALIAS);
                if (slot->type.pointers || slot->type.next) slot->type.name = (Token){.text = ""};
            }
            written = written->next;
        } else if (!slots) slots = slot;
    }
    if (written) fail(p, written->type_query ? written->type_query->token : written->type.name,
                      "too many generic type arguments");
    if (call->kind != CALL || call->call.spread.kind) {
        if (slots) fail(p, call->token, "too few generic type arguments");
        return types;
    }

    Member *captures = NULL, **capture_tail = &captures;
    Expr *arg = call->call.arguments;
    for (Member *m = definition->parameters; m; m = m->next, arg = arg->next_argument) {
        if (!arg) fail(p, call->token, "too few arguments");
        TypeRef *formal = &m->type;
        if (!m->callback && (!formal->type_argument || formal->next ||
            !find_member(slots, formal->type_argument->name))) continue;
        /* A literal null or empty array needs the type provided by another argument. */
        if ((m->callback || formal->pointers) && is_zero_literal(arg)) continue;
        if (formal->pointers && arg->kind == ARRAY_LITERAL && !arg->array.items) continue;
        resolve(p, scope, arg, NULL);
        Type *actual = reflection_type(p, arg);
        if (m->callback) {
            infer_callback(p, slots, m->callback, actual, arg->token);
        } else {
            if (formal->pointers && actual->element) {
                const PointerLayer *outer = formal->pointers;
                while (outer->next) outer = outer->next;
                actual = (outer->slice ? slice_type : pointer_type)(p, actual->element,
                    arg->writable ? WRITE_POINTER : READ_POINTER, arg->token);
            }
            infer_argument(p, slots, formal, actual, arg->token);
        }
    }
    if (arg) fail(p, arg->token, "too many arguments");
    for (Member *slot = slots; slot; slot = slot->next) {
        if (!slot->type.resolved) {
            char message[160];
            snprintf(message, sizeof message, "cannot infer generic type parameter '%.*s'; specialize the call explicitly",
                     (int)(slot->name.length < 100 ? slot->name.length : 100), slot->name.text);
            fail(p, call->token, message);
        }
    }
    arg = call->call.arguments;
    for (Member *m = definition->parameters; m; m = m->next, arg = arg->next_argument) {
        if (!m->callback || is_zero_literal(arg)) continue;
        if (m->callback->errors) {
            /* The type arguments are known now, so a fallible signature can be completed. */
            SourceFile *caller = p->file;
            const Scope *caller_types = p->type_scope;
            Member *parsing_types = p->parsing_types;
            p->file = definition->file;
            p->type_scope = NULL;
            p->parsing_types = NULL;
            Type *wanted = resolve_callback(p, definition, specialized_callback(p, m->callback, types));
            p->file = caller;
            p->type_scope = caller_types;
            p->parsing_types = parsing_types;
            fit_callable(p, scope, arg, wanted);
        }
        if (!arg->type->closure) continue;
        Member *capture = *capture_tail = &allocate(p)->member;
        capture->name = m->name;
        capture->type = (TypeRef){.name = arg->type->name, .resolved = arg->type};
        capture_tail = &capture->next;
    }
    /* Capture layouts participate in the instance key, never the list of
       explicit type arguments. Distinct literals can share a signature. */
    *tail = captures;
    return types;
}

static void append_instance(SourceFile *file, Function *f)
{
    *file->function_tail = f;
    file->function_tail = &f->next;
}

static void finish_lambdas(Parser *p, size_t instance_id)
{
    while (p->lambdas) {
        Function *lambda = p->lambdas;
        p->lambdas = lambda->next;
        lambda->next = NULL;
        lambda->instance_id = instance_id;
        append_instance(p->file, lambda);
    }
}

static TypeRef specialized_type_ref(Parser *p, const TypeRef *source, Member *types)
{
    TypeRef *first = NULL, **tail = &first;
    for (const TypeRef *part = source; part; part = part->next) {
        TypeRef *copy = &allocate(p)->ref;
        *copy = *part;
        copy->next = NULL;
        copy->pointers = NULL;
        PointerLayer **layers = &copy->pointers;
        for (PointerLayer *layer = part->pointers; layer; layer = layer->next) {
            *layers = &allocate(p)->pointer_layer;
            **layers = *layer;
            (*layers)->next = NULL;
            layers = &(*layers)->next;
        }
        if (part->type_argument) {
            Member *bound = find_member(types, part->type_argument->name);
            if (!bound) fail(p, part->name, "could not resolve generic type parameter");
            copy->type_argument = bound;
        }
        *tail = copy;
        tail = &copy->next;
    }
    return first ? *first : (TypeRef){0};
}

static FailureSpec *specialized_failures(Parser *p, FailureSpec *source, Member *types)
{
    FailureSpec *result = NULL, **tail = &result;
    for (FailureSpec *failure = source; failure; failure = failure->next) {
        *tail = &allocate(p)->failure_spec;
        **tail = *failure;
        (*tail)->type = specialized_type_ref(p, &failure->type, types);
        (*tail)->next = NULL;
        tail = &(*tail)->next;
    }
    return result;
}

static TypeAlias *specialized_callback(Parser *p, TypeAlias *signature, Member *types)
{
    TypeAlias *copy = &allocate(p)->alias;
    Member **tail = &copy->parameters;
    for (Member *m = signature->parameters; m; m = m->next) {
        *tail = &allocate(p)->member;
        (*tail)->type = specialized_type_ref(p, &m->type, types);
        tail = &(*tail)->next;
    }
    copy->target = specialized_type_ref(p, &signature->target, types);
    copy->errors = specialized_failures(p, signature->errors, types);
    return copy;
}

static Function *instantiate(Parser *p, Expr *call, Function *definition, GenericBody *body,
                             Member *types, bool callbacks)
{
    for (Function *f = body->instances; f; f = f->next_instance) {
        Member *a = f->type_arguments, *b = types;
        while (a && b && a->type.resolved == b->type.resolved && same_name(a->name, b->name) &&
               same_name(a->type.name, b->type.name)) {
            a = a->next;
            b = b->next;
        }
        if (!a && !b) return f;
    }
    if (++p->instance_depth > MAX_DEPTH)
        fail(p, call->token, "Type instantiation is too deeply nested");
    SourceFile *caller = p->file;
    const Scope *caller_types = p->type_scope;
    Member *outer_parsing_types = p->parsing_types;
    bool generic_signature = definition->generic_parameters != NULL;
    p->type_scope = NULL;
    p->file = definition->file;
    Function *f = &allocate(p)->function;
    f->file = p->file;
    f->name = definition->name;
    f->type_arguments = types;
    f->captures = definition->captures;
    f->closure_type = definition->closure_type;
    f->instance_id = ++p->next_instance_id;
    f->result = generic_signature ? specialized_type_ref(p, &definition->result, types) : definition->result;
    f->next_instance = body->instances;
    body->instances = f; /* Recursive calls reuse this specialization. */
    append_instance(p->file, f);
    Member **param = &f->parameters;
    for (Member *m = definition->parameters; m; m = m->next) {
        if (m->compile_time) continue;
        *param = &allocate(p)->member;
        **param = *m;
        if (generic_signature) {
            if (m->callback) (*param)->callback = specialized_callback(p, m->callback, types);
            else (*param)->type = specialized_type_ref(p, &m->type, types);
        } else {
            Member *bound = find_member(types, m->name);
            if (bound) (*param)->type.resolved = bound->type.resolved;
        }
        param = &(*param)->next;
    }
    *param = NULL;
    f->errors = generic_signature ? specialized_failures(p, definition->errors, types) : definition->errors;

    p->token = body->first;
    p->lexer = body->lexer;
    p->parsing_types = callbacks ? NULL : types;
    parse_callable_body(p, &f->body, f->name, body->indent, 1, "expected an indented function body", &f->result, false);
    p->parsing_types = outer_parsing_types;
    resolve_type_names(p);
    finish_lambdas(p, f->instance_id);

    if (generic_signature) {
        p->parsing_types = NULL;
        resolve_signature(p, f);
        Member *capture = types;
        while (capture && capture->compile_time) capture = capture->next;
        for (Member *m = f->parameters; capture && m; m = m->next) {
            if (!same_name(m->name, capture->name)) continue;
            if (matches_capture_contract(capture->type.resolved, m->type.resolved))
                m->type.resolved = capture->type.resolved;
            capture = capture->next;
        }
        p->parsing_types = outer_parsing_types;
    }

    FailureScope *outer = p->failures;
    bool init = p->init;
    bool unevaluated = p->unevaluated;
    p->unevaluated = false;
    p->init = false;
    p->failures = failure_scope(p, f, NULL);
    ReturnBlock *returns = p->return_block;
    p->return_block = NULL;
    resolve_body(p, &f->body, (Scope){.function = f, .parent = body->parent}, f->result.resolved, f->result.resolved != &void_type);
    concrete_storage(p, &f->result, body_result(&f->body));
    p->return_block = returns;
    p->failures = outer;
    p->init = init;
    p->unevaluated = unevaluated;
    p->file = caller;
    p->type_scope = caller_types;
    --p->instance_depth;
    return f;
}

static Function *generic_function_reference(Parser *p, const Scope *scope, Expr *expr, Function *f)
{
    if (expr->generic_arguments && !f->generic_parameters)
        fail(p, expr->token, "type arguments require a generic function");
    if (!f->generic_parameters) return f;
    if (!expr->generic_arguments)
        fail(p, expr->token, "generic function reference requires explicit type arguments");
    Member *types = collect_generic_type_arguments(p, scope, expr, f);
    return instantiate(p, expr, f, f->generic, types, false);
}

/* A direct At receiver can use the concrete environment as its parameter
   representation. All instances of a literal share this specialization. */
static Function *known_receiver(Expr *expr)
{
    if (expr->type->closure) return expr->type->closure;
    while (expr->kind == NAME_REF && expr->binding && !expr->binding->module_storage &&
           !expr->binding->writable && expr->binding->expr)
        expr = expr->binding->expr;
    return expr->kind == FUNCTION_REF ? expr->function : NULL;
}

/* Resolve a function value's body where it appears, so it can capture enclosing names. */
static void resolve_lambda(Parser *p, const Scope *scope, Expr *expr)
{
    Function *f = expr->function;
    Scope lambda = {.function = f, .parent = scope};
    PendingInput *outer_inputs = p->pending_inputs;
    bool outer = p->init;
    p->init = false;
    FailureScope *outer_failures = p->failures;
    p->failures = failure_scope(p, f, NULL);
    resolve_body(p, &f->body, lambda, f->result.resolved, f->result.resolved != &void_type);
    if (p->pending_inputs != outer_inputs) finish_inputs(p, outer_inputs);
    concrete_storage(p, &f->result, body_result(&f->body));
    p->init = outer;
    p->failures = outer_failures;
    function_reference(p, expr, f);
}

/* Replace f with (a, b): R throws wanted => f(a, b). A known function is
   called directly. Any other callable is captured by name. */
static void adapt_callable(Parser *p, const Scope *scope, Expr *expr, Function *known, FailureSpec *errors, Type *wanted)
{
    expr->kind = FUNCTION_REF;
    expr->type_source = expr->second_type_source = NULL;
    expr->type_known = true;
    /* Share one adapter for each contract, so equal functions stay equal. */
    for (Function *f = known ? known->adapters : NULL; f; f = f->next_instance) {
        if (p->unevaluated || !same_failures(f->errors, wanted->errors)) continue;
        function_reference(p, expr, f);
        return;
    }
    Function *f = &allocate(p)->function;
    if (known && !p->unevaluated) {
        f->next_instance = known->adapters;
        known->adapters = f;
    }
    f->name = expr->token;
    f->name.kind = '(';
    f->file = p->file;
    f->errors = wanted->errors;
    f->adapts = known;
    f->result = (TypeRef){.name = wanted->call_result->name, .resolved = wanted->call_result};
    f->unevaluated_lambda = p->unevaluated;
    f->instance_id = ++p->next_instance_id;

    Expr *call = node(p, CALL, expr->token);
    call->call.callee = node(p, NAME_REF, expr->token);
    call->call.target = known;
    if (errors) call->call.failure_suffix = '?';
    for (; errors; errors = errors->next)
        if (errors->panic) call->call.failure_suffix = '!';
    Member **parameter = &f->parameters;
    Expr **argument = &call->call.arguments;
    size_t index = 0;
    for (Member *m = wanted->parameters; m; m = m->next) {
        /* A number cannot clash with a name from the source. */
        char *text = allocate(p)->text;
        Token name = expr->token;
        name.kind = TOK_NAME;
        name.length = (size_t)snprintf(text, sizeof ((Node *)0)->text, "%zu", ++index);
        name.text = text;
        *parameter = &allocate(p)->member;
        (*parameter)->name = name;
        (*parameter)->type = (TypeRef){.name = m->type.resolved->name, .resolved = m->type.resolved};
        parameter = &(*parameter)->next;
        *argument = node(p, NAME_REF, name);
        argument = &(*argument)->next_argument;
    }
    append_statement(p, &f->body)->expr = call;
    append_instance(p->file, f);

    expr->function = f;
    resolve_lambda(p, scope, expr);
}

/* Let a function that can fail in fewer ways stand in for wanted. C already
   agrees when both can fail. Otherwise the function needs wanted's contract. */
static void fit_callable(Parser *p, const Scope *scope, Expr *expr, Type *wanted)
{
    if (!wanted || !wanted->call_result || wanted->closure || !wanted->errors) return;
    if (expr->kind != FUNCTION_REF && expr->kind != NAME_REF) return;
    Function *f = expr->kind == FUNCTION_REF ? expr->function : NULL;
    if (!f && !expr->type_known) return;
    if (!f && !expr->type->call_result) return;
    if (!f) f = known_receiver(expr);
    FailureSpec *errors = f ? f->errors : expr->type->errors;
    Type *result = expr->type_known ? expr->type->call_result : f->result.resolved;
    if (same_failures(errors, wanted->errors) || !failures_fit(errors, wanted->errors) ||
        !same_parameters(f ? f->parameters : expr->type->parameters, wanted->parameters) ||
        (result && result != wanted->call_result)) return;
    if (expr->kind == FUNCTION_REF && f->name.kind == '(') {
        /* This use owns the literal, so it can take on the wider contract. */
        f->written_errors = errors;
        f->widened = true;
        f->errors = wanted->errors;
        if (f->closure_type) f->closure_type->errors = f->errors;
        else if (result) expr->type = function_type(p, f, result);
        return;
    }
    bool captures = f && f->captures;
    if (errors && !captures) return;
    /* A lambda would read shared storage when called, after it may have changed. */
    if (!f && expr->binding && expr->binding->module_storage && expr->binding->writable) return;
    adapt_callable(p, scope, expr, captures ? NULL : f, errors, wanted);
}

static Function *specialize_callbacks(Parser *p, Function *f, Expr *call)
{
    if (!f->callable_body) return f;
    Member *types = NULL, **tail = &types;
    Expr *arg = call->call.arguments;
    Member *field = NULL;
    if (call->call.spread.kind) {
        Member *m = f->parameters;
        while (m && !m->type.resolved->call_result) m = m->next;
        if (!m) return f;
        Type *source = reflection_type(p, arg);
        if (!structure_type(source)) return f; /* check_spread diagnoses the operand. */
        field = source->record->fields;
    }
    for (Member *m = f->parameters; m; m = m->next) {
        Type *wanted = m->type.resolved;
        Type *actual = NULL;
        if (call->call.spread.kind) {
            if (!field) break;
            actual = field->type.resolved;
            field = field->next;
        } else {
            if (wanted->call_result) {
                TypeRef storage = m->type;
                concrete_storage(p, &storage, arg);
                actual = storage.resolved;
            }
            arg = arg->next_argument;
        }
        if (!matches_capture_contract(actual, wanted)) continue;
        Member *bound = *tail = &allocate(p)->member;
        bound->name = m->name;
        bound->type.resolved = actual;
        bound->type.name = actual->name;
        tail = &bound->next;
    }
    return types ? instantiate(p, call, f, f->callable_body, types, true) : f;
}

static void bind_indirect_inputs(Parser *p, const Scope *scope, Expr *call, Type *signature)
{
    /* For visit: F, specialization supplies the entire failure contract.
       Look through captures to the parameter, and erase only a bare bang. */
    Expr *callee = call->call.callee;
    if (!signature->errors && call->call.failure_suffix == '!' && !call->call.handlers &&
        callee->kind == NAME_REF) {
        Member *parameter = find_binding(scope, callee->token).parameter;
        Member *argument = parameter ? parameter->type.type_argument : NULL;
        if (argument && argument->compile_time && argument->type.resolved == signature)
            call->call.failure_suffix = 0;
    }
    resolve_arguments(p, scope, call, signature->parameters);
    Function *receiver = known_receiver(callee);
    if (!receiver) return;
    Function *instance = specialize_callbacks(p, receiver, call);
    if (instance != receiver) {
        call->call.target = instance;
        call->type_source = instance->result.resolved ? NULL : body_result(&instance->body);
        call->type = instance->result.resolved;
    }
}

/* A structure name in the outcome position selects a wrapper. Ordinary values,
   constructors such as T{...}, and calls to functions retain recovery semantics. */
static Function *prepare_wrapper(Parser *p, const Scope *scope, MatchArm *arm)
{
    Expr *outcome = body_result(&arm->body);
    if (!outcome || arm->lambda || arm->body.first != arm->body.last) return NULL;
    Expr *target = outcome->kind == CALL ? outcome->call.callee : outcome;
    if (target->kind != NAME_REF && target->kind != FIELD) return NULL;
    Type *type = named_type_operand(p, scope, target, NULL);
    if (!type || !type->record) return NULL;
    FailureScope *owner = p->failures;
    while (owner && !owner->function) owner = owner->outer;
    FailureSpec *errors = owner ? body_failures(owner->function) : NULL;
    bool panic = has_failure(errors, type, true);
    if (!panic && !has_failure(errors, type, false))
        fail(p, target->token, "declare the wrapper in the enclosing callable's throws clause");
    Function *mapper = NULL;
    Expr *payload;
    if (outcome->kind != CALL) {
        payload = node(p, CONSTRUCT, target->token);
    } else {
        payload = outcome->call.arguments;
        if (outcome->call.failure_suffix || outcome->call.spread.kind || !payload || payload->next_argument ||
            (payload->kind != CONSTRUCT && payload->kind != FUNCTION_REF))
            fail(p, target->token, "a wrapper takes one structure literal or payload mapper");
        if (payload->kind == FUNCTION_REF) {
            mapper = payload->function;
            Member *param = mapper->parameters;
            if (!arm->labels || !param || param->next)
                fail(p, mapper->name, "a wrapper mapper requires one parameter and a typed exception arm");
            if (!mapper->result.name.text) mapper->result.resolved = type;
            arm->parameter = &allocate(p)->statement;
            arm->parameter->name = param->name;
            Expr *invoke = node(p, CALL, mapper->name);
            invoke->call.callee = payload;
            invoke->call.arguments = node(p, NAME_REF, param->name);
            invoke->contains_call = true;
            payload = invoke;
        }
    }
    Token site = target->token;
    site.kind = panic ? TOK_PANIC : TOK_THROW;
    Expr *wrap = node(p, RAISE, site);
    wrap->raised.wrapper = type;
    wrap->raised.payload = payload;
    include_child(p, wrap, payload);
    arm->body.last->expr = wrap;
    return mapper;
}

static void collect_alternatives(Parser *p, Alternative **list, Type *type, Token where);

static Type *handler_payload_type(Parser *p, Expr *labels)
{
    if (!labels->next_argument) return labels->pattern.resolved;
    Alternative *members = NULL;
    for (Expr *label = labels; label; label = label->next_argument)
        collect_alternatives(p, &members, label->pattern.resolved, label->token);
    return variant_type(p, members);
}

static Loop *enclosing_loop(const Scope *scope)
{
    for (const Scope *s = scope; s && s->function == scope->function; s = s->parent)
        if (s->loop) return s->loop;
    return NULL;
}

static Function *execution_owner(const Scope *scope)
{
    for (const Scope *s = scope; s; s = s->parent) {
        if (s->function) return s->function;
        if (s->inline_owner) return s->inline_owner;
    }
    return NULL;
}

/* A placeholder owns a single local slot. References with no contextual type
   depend on a shared type source until we reach the first binding. */
static void declare_inputs(Parser *p, Scope *scope, Statement *s)
{
    Function *owner = execution_owner(scope);
    if (owner) owner->has_placeholders = true;
    else p->entry_placeholders = true;
    for (Placeholder *input = s->inputs; input; input = input->next) {
        Token name = input->use->token;
        Binding existing = find_binding(scope, name);
        Statement *slot = existing.local;
        if (same_name(name, s->name) || existing.parameter ||
            (slot && (!slot->placeholder || existing.owner->function != scope->function)))
            fail(p, name, "placeholder conflicts with an existing binding");
        if (!slot) {
            slot = &allocate(p)->statement;
            slot->name = name;
            slot->placeholder = true;
            slot->local_id = ++p->next_local_id;
            slot->expr = node(p, NAME_REF, name);
            slot->expr->token.kind = '?'; /* Type anchor only, never a storage reference. */
            slot->expr->file = p->file;
            slot->expr->type = NULL;
            slot->previous_binding = scope->locals;
            scope->locals = slot;
            input->declares = true;
        }
        input->slot = input->use->binding = slot;
    }
}

static void set_placeholder_type(Statement *slot, Type *type)
{
    slot->type = (TypeRef){.name = slot->name, .resolved = type};
    slot->expr->type = type;
    slot->expr->type_known = true;
}

/* Arm parameters have an isolated name scope but the arm executes inline. */
static Scope inline_arm_scope(const Scope *scope)
{
    return (Scope){.inline_owner = execution_owner(scope), .loop = enclosing_loop(scope)};
}

static void resolve_handlers(Parser *p, const Scope *scope, Expr *call, Type *result)
{
    Match *handlers = call->call.handlers;
    Alternative *seen = NULL;
    for (MatchArm *arm = handlers->arms; arm; arm = arm->next) {
        arm->outer_local_id = p->next_local_id;
        if (arm->guard) fail(p, arm->guard->token, "exception handlers do not take guards");
        for (Expr *label = arm->labels; label; label = label->next_argument) {
            if (label->kind != TYPE_PATTERN)
                fail(p, label->token, "expected an exception structure type or '_'");
            resolve_storage_type(p, &label->pattern);
            Type *type = label->pattern.resolved;
            Alternative single = {.type = type};
            for (Alternative *a = type->alternatives ? type->alternatives : &single; a; a = a->next) {
                if (!structure_type(a->type)) fail(p, label->token, "exception handlers require a structure type");
                if (has_alternative(seen, a->type)) fail(p, label->token, "duplicate exception handler");
                add_alternative(p, &seen, a->type);
            }
        }
        Function *mapper = prepare_wrapper(p, scope, arm);
        Scope nested = {.function = scope->function, .parent = scope};
        if (arm->lambda) nested = inline_arm_scope(scope);
        if (arm->parameter) {
            Statement *param = arm->parameter;
            if (!arm->labels) fail(p, param->name, "use a typed handler to bind the exception payload");
            arm->input_type = handler_payload_type(p, arm->labels);
            if (mapper && !mapper->parameters->type.name.text)
                mapper->parameters->type.resolved = arm->input_type;
            if (param->type.name.text) {
                resolve_storage_type(p, &param->type);
                if (param->type.resolved != arm->input_type)
                    fail(p, param->name, "handler parameter must match the exception type");
            }
            param->type.name = param->name;
            param->type.resolved = arm->input_type;
            param->local_id = ++p->next_local_id;
            nested.locals = param;
        }
        if (!call->discarded && !body_result(&arm->body))
            fail(p, arm->token, "exception handler must end with a recovery value");
        FailureScope *outer = p->failures;
        p->failures = failure_scope(p, NULL, NULL);
        p->failures->outer = outer;
        p->failures->handler_arm = true;
        /* A lambda needs its own result even when the caller discards recovery. */
        resolve_body(p, &arm->body, nested, call->discarded ? NULL : result,
                     arm->lambda || !call->discarded);
        p->failures = outer;
        if (mapper && (mapper->parameters->type.resolved != arm->input_type ||
                       mapper->result.resolved != body_result(&arm->body)->raised.wrapper))
            fail(p, mapper->name, "wrapper mapper signature must match the caught and wrapper types");
    }
    resolve_body(p, &handlers->cleanup, (Scope){.function = scope->function, .parent = scope}, NULL, false);
}

/* A reference loop's context is a pointer. A slice supplies it from its items. */
static void mark_loop_source(Expr *expr)
{
    expr->loop_source = true;
    if (expr->kind == CONDITIONAL) {
        mark_loop_source(body_result(&expr->branch->yes));
        mark_loop_source(alternative_value(expr));
    } else if (expr->kind == MATCH) {
        for (MatchArm *arm = expr->match->arms; arm; arm = arm->next)
            mark_loop_source(body_result(&arm->body));
    }
}

/* Bind names and contextual types. The return value identifies literal arithmetic. */
static bool resolve(Parser *p, const Scope *scope, Expr *expr, Type *expected)
{
    expr->file = p->file;
    expr->unevaluated = p->unevaluated;
    expr->module_init = p->init;
    expr->next_check = p->file->checks;
    p->file->checks = expr;
    expr->truth_test = expected == &condition_context;
    if (expr->truth_test) {
        /* A choice used solely as a test can join scalar arms in a C _Bool. */
        expected = expr->kind == CONDITIONAL || expr->kind == MATCH ? &bool_type : NULL;
    }
    expr->expected = expected;
    bool constant = false;
    switch (expr->kind) {
    case RESULT_BLOCK: {
        ReturnBlock *block = expr->result_block;
        if (block->declared.name.text) {
            resolve_declared_type(p, &block->declared, FUNCTION_RESULT);
            expected = block->declared.resolved;
        }
        bool void_body = expected == &void_type ||
            (!expected && expr->discarded && !body_result(&block->body));
        if (!void_body && !body_result(&block->body))
            fail(p, expr->token, missing_return);
        block->expected = void_body ? &void_type : expected;
        ReturnBlock *outer_block = p->return_block;
        p->return_block = block;
        resolve_body(p, &block->body, *scope, block->expected, !void_body && !block->sites);
        p->return_block = outer_block;
        if (block->expected) expr->type = block->expected;
        else expr->type_source = body_result(&block->body);
        break;
    }
    case RETURN: {
        ReturnBlock *block = expr->returned.target;
        Expr *value = expr->returned.value;
        bool bare = value->token.kind == TOK_RETURN;
        if (block->expected && bare != (block->expected == &void_type))
            fail(p, expr->token, bare ? "return requires a value for this result type" :
                                       "a Void function requires a bare return");
        resolve(p, scope, value, bare ? NULL : block->expected);
        expr->type = expected ? expected : &never_type;
        break;
    }
    case JUMP:
        expr->type = expected ? expected : &never_type;
        break;
    case ASSERT:
        resolve(p, scope, expr->operands.right, &condition_context);
        expr->type = &void_type;
        break;
    case RAISE:
        if (!expr->raised.wrapper)
            for (FailureScope *s = p->failures; s; s = s->outer)
                if (s->handler_arm)
                    fail(p, expr->token, "use a wrapper outcome instead of throw or panic in a handler arm");
        expr->raised.scope = expr->raised.wrapper ? p->failures->outer : p->failures;
        resolve(p, scope, expr->raised.payload, expr->raised.wrapper);
        expr->type = expected ? expected : &never_type;
        if (!p->unevaluated) {
            if (!p->unit->program.exception_slots)
                fail(p, expr->token, "raising a failure requires exception storage (--exception-slots is zero)");
            p->unit->program.raises = true;
            p->file->raises = true;
        }
        break;
    case ASSOCIATED:
        if (!resolve_table_constant(p, expr))
            fail(p, expr->token, "unknown enum member in valueof");
        constant = expr->kind == LITERAL;
        break;
    case NAME_OF: {
        Expr *operand = expr->memory.operand;
        if (operand->kind != NAME_REF && operand->kind != FIELD &&
            operand->kind != TYPE_OF && operand->kind != PARAMS_OF)
            fail(p, operand->token, "expected ')' after the named type in nameof");
        Token spelling;
        if (!named_type_operand(p, scope, operand, &spelling)) fail(p, operand->token, "unknown type");
        if (!spelling.length) fail(p, operand->token, "nameof requires a named type argument");
        expr->kind = TEXT_LITERAL;
        expr->type = &text_type;
        expr->text.spelling = spelling;
        expr->text.length = (int64_t)spelling.length + 1;
    } /* fall through */
    case TEXT_LITERAL:
        if (expected && expected->element) {
            if (expected->element != &u8_type && expected->element != &native_types[N_CHAR].type)
                fail(p, expr->token, "a string literal requires U8 or CChar array elements");
            expr->type = array_type(p, expected->element, expr->text.length, expr->token);
        } else if (expected && expected->pointee == &native_types[N_CHAR].type) {
            expr->type = pointer_type(p, expected->pointee, READ_POINTER, expr->token);
        }
        break;
    case TYPE_TEST: {
        Expr *pattern = expr->operands.right;
        resolve_storage_type(p, &pattern->pattern);
        pattern->type = pattern->pattern.resolved;
        resolve(p, scope, expr->operands.left, NULL);
        expr->type = &bool_type;
        break;
    }
    case FUNCTION_REF: {
        /* Bind the body at its declaration, before resolving this function value. */
        Function *f = expr->function;
        resolve_signature(p, f);
        f->unevaluated_lambda = p->unevaluated;
        for (Member *m = f->parameters; m; m = m->next)
            if (m->type.resolved && m->type.resolved->call_result) {
                f->callable_body->parent = save_scope(p, scope);
                break;
            }
        resolve_lambda(p, scope, expr);
        break;
    }
    case ALIGN_OF: case SIZE_OF: case REALLOCATE: {
        Expr *operand = expr->memory.operand;
        Type *object = expr->kind == REALLOCATE ? NULL : memory_operand_type(p, scope, operand);
        if (expr->kind == ALIGN_OF && !object) fail(p, operand->token, "alignof requires a type");
        expr->memory.object = object;
        expr->memory.typed = object != NULL;
        if (object == &meta_type) fail(p, operand->token, "Type has no runtime layout");
        if (opaque_type(object)) fail(p, operand->token, "expected a complete object type");
        if (!object) {
            bool outer = p->unevaluated;
            p->unevaluated |= expr->kind == SIZE_OF;
            resolve(p, scope, operand, NULL);
            p->unevaluated = outer;
        }
        if (expr->memory.count) {
            Expr *count = expr->memory.count;
            resolve(p, scope, count, count->kind == WIDE_INTEGER ? &native_types[N_U64].type : NULL);
        }
        if (expr->kind == SIZE_OF || expr->kind == ALIGN_OF) {
            expr->type = &i64_type;
            constant = true;
        } else {
            if (!p->unevaluated) p->unit->program.uses_realloc = true;
            expr->type_source = operand;
        }
        break;
    }
    case FIELDS_OF:
        fail(p, expr->token, "fieldsof requires a for loop");
    case TYPE_OF: case PARAMS_OF:
        fail(p, expr->token, "Type cannot be used as a runtime value");
    case TYPE_PATTERN:
        fail(p, expr->token, "expected a value, got a type");
    case FILL: case STATIC_DECAY: case STATIC_VARIANT:
    case TABLE_REF: case NUMERIC_CAST: case POINTER_CAST: case HEADER_VALUE:
        abort(); /* Created by resolution or handled as a pattern. */
    case REAL_LITERAL:
        if (is_float(expected))
            expr->type = expected;
        break;
    case WIDE_INTEGER:
        if (native_info(expected) && !is_float(expected))
            expr->type = expected;
        break;
    case LITERAL:
        if (expected && expected->closure && is_zero_literal(expr))
            fail(p, expr->token, "a concrete closure requires captured values");
        if (expected && (expected->pointee || expected->call_result) && is_zero_literal(expr))
            expr->type = expected;
        else if (expected == &u8_type && accepts_byte_literal(p, expr))
            expr->type = expected;
        else if (native_info(expected) && expr->token.kind == TOK_INTEGER)
            expr->type = expected;
        constant = true;
        break;
    case LOGICAL_NOT:
        expr->type = &bool_type;
        constant = resolve(p, scope, expr->operands.right, &condition_context);
        break;
    case COMPARE:
        if (is_equality(expr->token.kind)) {
            Expr *left = expr->operands.left, *right = expr->operands.right;
            Token unused;
            Type *a = type_value(p, scope, left, &unused, false);
            if (a) {
                Type *b = type_value(p, scope, right, &unused, true);
                if (!b) fail(p, right->token, "Type equality requires two type operands");
                expr->type = &bool_type;
                expr->kind = LITERAL;
                expr->value = (a == b) == (expr->token.kind == TOK_EQ);
                constant = true;
                break;
            }
        }
        /* fall through */
    case BITWISE:
    case ARITHMETIC: {
        Expr *left_operand = expr->operands.left, *right_operand = expr->operands.right;
        if (expr->kind != BITWISE) {
            mark_scalar_operand(left_operand);
            mark_scalar_operand(right_operand);
        }
        Type *context = expr->kind == ARITHMETIC && native_info(expected) ? expected : NULL;
        if (expr->kind == BITWISE && integer_type(expected)) context = expected;
        bool left = !left_operand || resolve(p, scope, left_operand,
            accepts_numeric_context(left_operand) ? context : NULL);
        bool right = resolve(p, scope, right_operand,
            !shift_operator(expr->token) && accepts_numeric_context(right_operand) ? context : NULL);
        if (expr->kind != COMPARE) {
            expr->type_source = left_operand ? left_operand : right_operand;
            expr->second_type_source = left_operand ? right_operand : NULL;
        } else {
            expr->type = &bool_type;
        }
        constant = left && right;
        break;
    }
    case NAME_REF:
        if (expr->binding && expr->binding->placeholder) {
            Statement *slot = expr->binding;
            if (p->unevaluated)
                fail(p, expr->token, "a placeholder requires an evaluated initializer");
            if (!slot->type.resolved && expected && !unsized_array(expected))
                set_placeholder_type(slot, expected);
            bind_storage(expr, slot);
        } else resolve_name(p, scope, expr);
        constant = expr->kind == LITERAL;
        break;
    case ARRAY_LITERAL: {
        Expr *first = expr->array.items;
        if (!first && expected && expected->slice) {
            expr->kind = CONSTRUCT;
            expr->construct.type = (TypeRef){0};
            expr->construct.items = NULL;
            expr->type = expected;
            break;
        }
        if (!first)
            fail(p, expr->token, "zero-length arrays are not supported yet");
        Type *element = expected ? expected->element : NULL;
        if (expected && !element && !expected->alternatives) {
            element = expected->slice ? expected->slice->pointee : expected->pointee;
            if (!element)
                fail(p, expr->token, "expected a scalar or structure value, got an array literal");
            if (element == &void_type) element = NULL; /* Infer the array before erasing its element type. */
        }
        for (Expr *item = first; item; item = item->next_argument)
            resolve(p, scope, item, element);
        if (element)
            expr->type = array_type(p, element, expr->array.length, expr->token);
        else
            expr->type_source = first;
        break;
    }
    case ITER_VALUE:
        /* The key binding has already resolved the shared loop source. */
        expr->type_source = expr->operands.left;
        break;
    case ITER_ELEMENT:
    case INDEX:
        /* A reference loop borrows the array with the same permissions as a pointer argument. */
        resolve(p, scope, expr->operands.left, expr->kind == ITER_ELEMENT ? expected : NULL);
        if (expr->kind == ITER_ELEMENT && expected) mark_loop_source(expr->operands.left);
        if (expr->kind == INDEX)
            resolve(p, scope, expr->operands.right, &i64_type);
        expr->type_source = expr->operands.left;
        break;
    case SLICE:
        if (expr->operands.left->kind == ARRAY_LITERAL)
            fail(p, expr->operands.left->token, "bind the array to a name before slicing it");
        resolve(p, scope, expr->operands.left, NULL);
        resolve(p, scope, expr->operands.right, &i64_type);
        if (expr->operands.stop) resolve(p, scope, expr->operands.stop, &i64_type);
        expr->type_source = expr->operands.left;
        break;
    case ADDRESS_OF:
    case DEREFERENCE:
        resolve(p, scope, expr->operands.right, NULL);
        expr->type_source = expr->operands.right;
        break;
    case FIELD: {
        Expr *base = expr->operands.left;
        SourceFile *module = base->kind == NAME_REF && (p->file->path_imports || path_namespace(base->token)) ?
            expression_namespace(p, scope, base, false) : NULL;
        if (module) {
            if (resolve_table_constant_from(p, expr, module)) {
                constant = true;
                break;
            }
            RangeTable *table = file_table(p, module, expr->token);
            if (table) {
                use_table(p, table);
                expr->kind = TABLE_REF;
                expr->range = table;
                expr->type = &table->table_type;
                break;
            }
        }
        Statement *global = NULL;
        Function *f = named_function(p, scope, expr, NULL, &global);
        if (global) {
            if (expr->generic_arguments)
                fail(p, expr->token, "type arguments require a named generic function");
            bind_storage(expr, global);
            break;
        }
        if (f) {
            f = generic_function_reference(p, scope, expr, f);
            function_reference(p, expr, f);
            break;
        }
        if (expr->generic_arguments)
            fail(p, expr->token, "type arguments require a named generic function");
        resolve(p, scope, expr->operands.left, NULL);
        expr->type_source = expr->operands.left;
        break;
    }
    case ASSIGN: {
        Expr *target = expr->operands.left;
        if (target->kind == NAME_REF) {
            Binding binding = find_binding(scope, target->token);
            Statement *slot = binding.local;
            if (slot && slot->placeholder) {
                if (binding.owner->function != scope->function || expr->token.kind != '=' ||
                    !scope->current || scope->current->expr != expr || scope->current->name.text ||
                    target->binding || p->unevaluated)
                    fail(p, target->token, "bind a placeholder with a standalone 'name = value' statement");
                Expr *value = expr->operands.right;
                resolve(p, scope, value, slot->type.resolved);
                if (!slot->type.resolved) {
                    Type *type = reflection_type(p, value);
                    if (type == &void_type || type == &never_type)
                        fail(p, target->token, "a placeholder requires a value");
                    set_placeholder_type(slot, type);
                }
                bind_storage(target, slot);
                expr->kind = FILL;
                expr->type = slot->type.resolved;
                expr->operands.next_fill = slot->fills;
                slot->fills = expr;
                break;
            }
        }
        resolve(p, scope, target, NULL);
        if (!p->unevaluated && expr->token.kind == '=' && target->kind == NAME_REF && target->binding)
            target->binding->reassigned = true;
        expr->type_source = target;
        if (!target->type_known) {
            defer_inputs(p, expr, scope);
            break;
        }
        resolve(p, scope, expr->operands.right, assignment_context(p, expr));
        break;
    }
    case CONDITIONAL: {
        Conditional *branch = expr->branch;
        Scope nested = {.parent = scope, .function = scope->function};
        Type *arm_context = expr->truth_test ? &condition_context : expected;
        Type *test_context = retains_condition(expr) && !expr->discarded ? arm_context : &condition_context;
        /* A short-circuit tests the scalar, then tags it only if retained. */
        if (test_context && test_context->alternatives)
            test_context = NULL;
        if (branch->binding.first) {
            resolve_body(p, &branch->binding, nested, NULL, false);
            nested.locals = branch->binding.first;
        }
        resolve(p, branch->binding.first ? &nested : scope, branch->condition, test_context);
        nested.condition = branch->condition;
        nested.condition_true = expr->token.kind != TOK_OR;
        resolve_body(p, &branch->yes, nested, arm_context, !expr->discarded);
        if (branch->no.first) {
            nested.condition_true = false;
            resolve_body(p, &branch->no, nested, arm_context, !expr->discarded);
        } else if (!expr->discarded && !retains_condition(expr)) {
            fail(p, expr->token, expr->token.kind == TOK_UNLESS ?
                 "a value-producing 'unless' requires an explicit else" :
                 "a value-producing 'if' requires an explicit else");
        }
        if (!expr->discarded) {
            /* A computed array retains its value until the pointer conversion. */
            if (branch->scalar_operand || !expected) {
                expr->type_source = body_result(&branch->yes);
                expr->second_type_source = alternative_value(expr);
            } else if (expected && !expected->pointee && !unsized_array(expected))
                expr->type = expected;
            else {
                Expr *no = alternative_value(expr);
                expr->type_source = no && no->type_known ? no : body_result(&branch->yes);
            }
        }
        break;
    }
    case MATCH: {
        Match *match = expr->match;
        resolve(p, scope, match->subject, NULL);
        Scope nested = {.parent = scope, .function = scope->function};
        for (MatchArm *arm = match->arms; arm; arm = arm->next) {
            Type *narrow = NULL;
            Expr *deferred_label = NULL;
            for (Expr *label = arm->labels; label; label = label->next_argument) {
                if (label->kind == ASSOCIATED) {
                    if (!resolve_table_constant(p, label))
                        fail(p, label->token, "unknown associated value in match");
                } else if (label->kind == TYPE_PATTERN) {
                    TypeRef *type = &label->pattern;
                    SourceFile *module = type->qualifiers && !type->qualifiers->next ?
                        configured_source(p->file, type->qualifiers->name) : NULL;
                    if (module && !type->pointers) label->token = type->name;
                    if (type->pointers || (type->qualifiers && !module) ||
                        !resolve_table_constant_from(p, label, module)) {
                        resolve_storage_type(p, type);
                        label->type = type->resolved;
                    }
                }
                if (label->kind == REAL_LITERAL || is_integer_literal(label)) {
                    resolve(p, scope, label, native_info(match->subject->type) ? match->subject->type : NULL);
                    if (!match->subject->type_known) {
                        label->type_source = match->subject;
                        label->type_known = false;
                        deferred_label = label;
                    }
                }
                if (label == arm->labels) narrow = label->type;
                else if (narrow != label->type) narrow = NULL;
            }
            arm->input_type = narrow;
            if (arm->guard)
                resolve(p, scope, arm->guard, &condition_context);
            Scope arm_scope = arm->lambda ? inline_arm_scope(scope) : nested;
            if (!arm->lambda) {
                arm_scope.condition = arm->guard;
                arm_scope.condition_true = true;
            }
            if (arm->parameter) {
                Statement *param = arm->parameter;
                resolve_storage_type(p, &param->type);
                if (!param->type.resolved && narrow && !deferred_label) {
                    param->type.name = param->name;
                    param->type.resolved = narrow;
                }
                param->expr = narrow && deferred_label ? deferred_label : match->subject;
                param->local_id = ++p->next_local_id;
                arm_scope.locals = param;
            }
            bool needs_value = arm->lambda || !expr->discarded;
            Expr *value = body_result(&arm->body);
            if (needs_value && !value)
                fail(p, arm->token, "match arm must end with a value");
            resolve_body(p, &arm->body, arm_scope, expr->truth_test ? &condition_context : expected, needs_value);
            if (!expr->discarded) {
                if (expected && !expected->pointee && !unsized_array(expected))
                    expr->type = expected;
                else if (!expr->type_source || (expected && !expr->type_source->type_known && value->type_known))
                    expr->type_source = value;
            }
        }
        resolve_body(p, &match->cleanup, nested, NULL, false);
        break;
    }
    case CONSTRUCT:
        resolve_constructor(p, scope, expr);
        break;
    case CALL: {
        Expr *callee = expr->call.callee;
        Type *cast_type = expr->call.target ? NULL : pointer_cast_target(p, scope, callee);
        Function *adapted = expr->call.target; /* Already chosen by adapt_callable. */
        Function *f = cast_type || adapted ? adapted : named_function(p, scope, callee, &cast_type, NULL);
        if (cast_type) {
            if (expr->call.failure_suffix) fail(p, expr->token, "exception suffix requires a fallible function");
            Expr *arg = expr->call.arguments;
            bool pointer = cast_type->pointee != NULL;
            if (!pointer && !integer_type(cast_type) && !is_float(cast_type))
                fail(p, callee->token, "cast destination must be an integer, floating-point, or object pointer type");
            if (!arg || arg->next_argument || expr->call.spread.kind)
                fail(p, callee->token, pointer ? "pointer cast requires one positional operand" :
                                                 "numeric cast requires one positional operand");
            expr->kind = pointer ? POINTER_CAST : NUMERIC_CAST;
            expr->type = cast_type;
            expr->operands.left = NULL;
            expr->operands.right = arg;
            if (pointer) {
                /* Erasure uses the ordinary array borrow and null conversions.
                   Recovery needs the original pointer type to check permissions. */
                Type *context = cast_type->pointee == &void_type || is_zero_literal(arg) ? cast_type : NULL;
                resolve(p, scope, arg, context);
                expr->contains_call = arg->contains_call;
                break;
            }
            /* Keep the source value intact until the target C cast, even for UINT64_MAX. */
            Type *source = arg->kind == WIDE_INTEGER ? &native_types[N_U64].type : NULL;
            constant = resolve(p, scope, arg, source) || arg->kind == WIDE_INTEGER;
            /* C11 integer constant expressions cannot contain intermediate float casts. */
            if (is_float(cast_type) || is_float(arg->type)) constant = false;
            expr->contains_call = arg->contains_call;
            break;
        }
        if (f && !adapted) pack_arguments(p, expr, f);
        if (expr->call.spread.kind && expr->call.arguments->next_argument)
            fail(p, expr->call.spread, "a structure spread must supply the entire argument list");
        expr->call.owner = execution_owner(scope);
        expr->call.loop = enclosing_loop(scope);
        FailureScope *outer = p->failures;
        expr->call.failure_scope = expr->call.handlers ? failure_scope(p, NULL, expr) : outer;
        Type *result;
        if (f) {
            if (f->generic_parameters) {
                p->failures = expr->call.failure_scope;
                Member *types = collect_generic_type_arguments(p, scope, expr, f);
                f = instantiate(p, expr, f, f->generic, types, false);
                p->failures = outer;
            } else if (callee->generic_arguments) {
                fail(p, callee->token, "type arguments require a generic function");
            } else if (f->generic) {
                p->failures = expr->call.failure_scope;
                Member *types = collect_type_arguments(p, scope, expr, f);
                f = instantiate(p, expr, f, f->generic, types, false);
                p->failures = outer;
            }
            p->failures = expr->call.failure_scope;
            expr->call.target = f;
            resolve_arguments(p, scope, expr, f->parameters);
            f = specialize_callbacks(p, f, expr);
            p->failures = outer;
            bind_callable_result(p, f);
            expr->call.target = f;
            result = f->result.resolved;
            if (result == &void_type && !expr->discarded)
                fail(p, expr->token, "a Void call does not produce a value");
            if (result) expr->type = result;
            else expr->type_source = body_result(&f->body);
        } else {
            p->failures = expr->call.failure_scope;
            resolve(p, scope, callee, NULL);
            p->failures = outer;
            expr->type_source = callee;
            if (!callee->type_known) {
                defer_inputs(p, expr, scope);
                break;
            }
            Type *signature = checked_callable(p, callee);
            result = signature->call_result;
        }
        if (expr->call.handlers) {
            if (result || expr->discarded) resolve_handlers(p, scope, expr, result);
            else defer_inputs(p, expr, scope);
        }
        p->failures = expr->call.failure_scope;
        if (!f) bind_indirect_inputs(p, scope, expr, callee->type);
        p->failures = outer;
        break;
    }
    }
    if (expr->kind == NAME_REF && !expr->writable)
        for (const Scope *s = scope; s && s->function == scope->function; s = s->parent)
            if (s->condition && refine_name(expr, s->condition, s->condition_true))
                break;
    bool ready = true;
    if (expr->type_source) {
        TypeSources sources = type_sources(expr);
        for (Expr *source; (source = next_source(&sources)); )
            if (!source->type_known) {
                ready = false;
                break;
            }
        expr->type = ready ? evaluate_type(p, expr) : NULL;
    }
    expr->type_known = ready;
    fit_callable(p, scope, expr, expected);
    if (constant && expr->token.kind == TOK_SHL && !unsigned_integer(expr->type)) {
        /* A dynamic power of two uses the signed shift helper in generated C. */
        int64_t count;
        constant = constant_integer(expr->operands.right, &count) && count >= 0 && count < 64;
    }
    expr->c_constant = constant;
    return constant;
}

static Type *common_scalar_type(Parser *p, Token op, Expr *left, Expr *right);
static Type *arithmetic_type(Parser *p, const Expr *expr);

/* Flatten an existing variant only when two branch types actually differ. */
static void collect_alternatives(Parser *p, Alternative **list, Type *type, Token where)
{
    if (type->element)
        fail(p, where, "mixed array result types need an explicit pointer or variant annotation");
    if (type->alternatives) {
        for (Alternative *a = type->alternatives; a; a = a->next)
            if (!has_alternative(*list, a->type))
                add_alternative(p, list, a->type);
    } else {
        /* A table expression knows its shape. Its storable alternative is range. */
        if (type->table) type = &range_type;
        if (!has_alternative(*list, type))
            add_alternative(p, list, type);
    }
}

typedef struct {
    Type *first;
    Alternative *alternatives;
} BranchTypes;

static void add_branch_type(Parser *p, BranchTypes *types, Type *type, Token where)
{
    if (!type || type == types->first) return;
    if (types->first == &never_type) types->first = NULL;
    if (type == &never_type && types->first) return;
    if (!types->first) {
        types->first = type;
        return;
    }
    if (types->first == &void_type || type == &void_type)
        fail(p, where, "cannot combine a bare return with a value result");
    if (type->slice && types->first->slice && type->slice_layout == types->first->slice_layout &&
        !types->alternatives) {
        if (type->slice->pointer_access == READ_POINTER) types->first = type;
        return;
    }
    if (!types->alternatives)
        collect_alternatives(p, &types->alternatives, types->first, where);
    collect_alternatives(p, &types->alternatives, type, where);
}

static Type *joined_type(Parser *p, const BranchTypes *types)
{
    Alternative *list = types->alternatives;
    if (!list) return types->first;
    return list->next ? variant_type(p, list) : list->type;
}

static void collect_sources(Parser *p, BranchTypes *types, Expr *expr)
{
    TypeSources sources = type_sources(expr);
    for (Expr *source; (source = next_source(&sources)); )
        add_branch_type(p, types, source->type, expr->token);
}

/* Keep a more specific type when a general ordinal or range pattern succeeds.
   On failure a partial ordinal range can leave other keys under the same tag. */
static Type *refined_type(Parser *p, Expr *expr, Type *source)
{
    Type *tested = expr->tested;
    bool matched = expr->matched;
    if (matched && tested->alternatives) {
        if (source == tested) return source;
        BranchTypes types = {0};
        Alternative single = {.type = source};
        for (Alternative *a = source->alternatives ? source->alternatives : &single; a; a = a->next) {
            if (type_pattern_covers(tested, a->type)) {
                add_branch_type(p, &types, a->type, expr->token);
            } else {
                /* Only ordinals can overlap without the pattern covering the
                   source alternative. Keep the tested range on this path. */
                for (Alternative *b = tested->alternatives; b; b = b->next)
                    if (type_pattern_overlaps(b->type, a->type))
                        add_branch_type(p, &types, b->type, expr->token);
            }
        }
        return types.first ? joined_type(p, &types) : source;
    }
    if (!source->alternatives) return source;
    Type *fallback = matched ? tested : source;
    Type *remaining = NULL;
    for (Alternative *a = source->alternatives; a; a = a->next) {
        if (type_pattern_covers(tested, a->type) != matched) continue;
        if (remaining) return fallback;
        remaining = a->type;
    }
    return remaining ? remaining : fallback;
}

/* Read the pointer or count of a slice. The new node shares the slice's own evaluation. */
static Expr *slice_field(Parser *p, Expr *slice, Member *field)
{
    Expr *value = node(p, FIELD, field->name);
    value->token.line = slice->token.line;
    include_child(p, value, slice);
    value->file = slice->file;
    value->module_init = slice->module_init;
    value->unevaluated = slice->unevaluated;
    value->operands.left = slice;
    value->operands.field = field;
    value->type = field->type.resolved;
    value->type_known = true;
    return value;
}

static Expr *slice_items(Parser *p, Expr *slice)
{
    return slice_field(p, slice, slice->type->record->fields);
}

static Type *evaluate_slice(Parser *p, Expr *expr, Type *type)
{
    Expr *source = expr->operands.left;
    PointerAccess access = source->writable ? WRITE_POINTER : READ_POINTER;
    int64_t start, stop, limit = INT64_MAX, least = 0;
    if (type->element) {
        limit = type->length;
        type = type->element;
        if (is_ordinal(type)) access = READ_POINTER;
        /* Borrow the array with the ordinary array-to-pointer conversion. */
        source->expected = pointer_type(p, type, access, expr->token);
        if (!expr->operands.stop) {
            Expr *end = expr->operands.stop = node(p, LITERAL, expr->token);
            end->file = expr->file;
            end->type = &i64_type;
            end->value = limit;
            end->type_known = end->c_constant = true;
        }
    } else if (type->slice || type->pointee) {
        if (!expr->operands.stop) {
            if (!type->slice)
                fail(p, expr->token, "a pointer has no count, so its slice needs an end");
            expr->operands.stop = slice_field(p, source, type->record->fields->next);
        }
        if (type->slice) {
            source = expr->operands.left = slice_items(p, source);
            expr->through_slice = true;
        } else least = INT64_MIN;
        access = source->type->pointer_access;
        type = source->type->pointee;
    } else {
        fail(p, expr->token, "slicing requires an array, pointer, or slice");
    }
    bool from = known_integer(expr->operands.right, &start), to = known_integer(expr->operands.stop, &stop);
    if ((from && (start < least || start > limit)) || (to && (stop < least || stop > limit)))
        fail(p, (from && (start < least || start > limit) ? expr->operands.right : expr->operands.stop)->token,
             "slice bounds are outside the array");
    if (from && to && start > stop)
        fail(p, expr->operands.stop->token, "slice end comes before its start");
    return slice_type(p, type, access, expr->token);
}

static Type *evaluate_type(Parser *p, Expr *expr)
{
    p->file = expr->file;
    if (expr->kind == RESULT_BLOCK || infers_branch_type(expr)) {
        BranchTypes types = {0};
        collect_sources(p, &types, expr);
        return joined_type(p, &types);
    }
    Type *type = expr->type_source->type;
    if (!type || (expr->second_type_source && !expr->second_type_source->type))
        return NULL;
    if (expr->kind == REAL_LITERAL || is_integer_literal(expr)) {
        /* A literal pattern follows a forward-inferred scalar subject. On a
           variant subject its spelling selects the tag, as in a direct match. */
        if (expr->kind == REAL_LITERAL)
            return is_float(type) ? type : &native_types[N_F64].type;
        return native_info(type) && !(is_float(type) && expr->kind == WIDE_INTEGER) ? type : &i64_type;
    } else if (expr->kind == REALLOCATE) {
        if (!type->pointee || opaque_type(type->pointee))
            fail(p, expr->token, "realloc requires a pointer to a complete object type");
    } else if (expr->kind == FUNCTION_REF) {
        type = function_type(p, expr->function, type);
    } else if (expr->kind == CALL && !expr->call.target) {
        Type *signature = checked_callable(p, expr->call.callee);
        type = signature->call_result;
        if (type == &void_type && !expr->discarded)
            fail(p, expr->token, "a Void call does not produce a value");
    } else if (expr->kind == NAME_REF && expr->tested) {
        type = refined_type(p, expr, type);
    } else if (expr->kind == ARITHMETIC || expr->kind == BITWISE) {
        type = arithmetic_type(p, expr);
    } else if (expr->kind == CONDITIONAL && expr->branch->scalar_operand && alternative_value(expr)) {
        type = common_scalar_type(p, expr->token, body_result(&expr->branch->yes), alternative_value(expr));
    } else if (expr->kind == ARRAY_LITERAL) {
        type = array_type(p, type, expr->array.length, expr->token);
    } else if (expr->kind == SLICE) {
        type = evaluate_slice(p, expr, type);
    } else if (expr->kind == ADDRESS_OF) {
        Expr *target = expr->operands.right;
        Expr *base = storage_base(target);
        if (base->kind == HEADER_VALUE)
            fail(p, expr->token, "cannot take the address of a C header value");
        if (base->kind == INDEX && is_table(base->operands.left->type))
            fail(p, expr->token, "cannot take the address of an enum lookup");
        if (base->kind != NAME_REF && base->kind != DEREFERENCE && base->kind != INDEX)
            fail(p, expr->token, "taking the address of a temporary is not supported yet");
        if (target->kind == FIELD && target->operands.left->type->slice)
            fail(p, expr->token, "cannot take the address of a slice's field");
        if (type->element)
            fail(p, expr->token, "pointers to whole arrays are not supported yet");
        type = pointer_type(p, type, target->writable ? WRITE_POINTER : READ_POINTER, expr->token);
    } else if (expr->kind == ITER_VALUE || (is_table(type) &&
               (expr->kind == INDEX || expr->kind == ITER_ELEMENT))) {
        if (!is_table(type))
            fail(p, expr->token, "key/value iteration requires an enum table");
        if (expr->kind == ITER_ELEMENT) {
            if (expr->expected)
                fail(p, expr->token, "reference iteration requires an array");
            type = type->table ? &type->table->key_type : &ordinal_type;
        } else {
            RangeTable *table = type->table;
            expr->known_slot = 0;
            type = table ? table->value_type : table_value_type(p, RANGE_ALL);
            int64_t key;
            size_t slot;
            if (table && expr->kind == INDEX && constant_integer(expr->operands.right, &key) &&
                range_slot(table, key, &slot)) {
                expr->known_slot = slot + 1;
                RangeEntry *e = table->entries;
                while (e->slot != slot) e = e->next;
                type = e->value->type;
            }
        }
    } else if (expr->kind == ITER_ELEMENT) {
        if (!type->element && !type->slice)
            fail(p, expr->token, expr->expected ? "reference iteration requires an array or slice" :
                                                  "'in' iteration requires an array, slice, or enum table");
        type = expr->expected ? expr->expected : type->slice ? type->slice->pointee : type->element;
    } else if (expr->kind == DEREFERENCE || (expr->kind == INDEX && borrows_items(type))) {
        if (expr->kind == INDEX && type->slice) {
            int64_t index;
            if (known_integer(expr->operands.right, &index) && index < 0)
                fail(p, expr->operands.right->token, "slice index cannot be negative");
            expr->operands.left = slice_items(p, expr->operands.left);
            type = type->slice;
        }
        if (!type->pointee)
            fail(p, expr->token, "dereference requires a pointer");
        if (opaque_type(type->pointee))
            fail(p, expr->token, "cannot dereference or index a pointer to an opaque type");
        expr->writable = type->pointer_access == WRITE_POINTER;
        type = type->pointee;
    } else if ((expr->kind == CONDITIONAL || expr->kind == MATCH) && type->pointee &&
               expr->expected && expr->expected->pointee) {
        /* The expected pointer type can drop write access in either branch. */
        type = expr->expected;
    } else if (expr->kind == INDEX) {
        if (!type->element)
            fail(p, expr->token, "indexing requires an array, slice, pointer, or enum table");
        int64_t index;
        if (known_integer(expr->operands.right, &index) && (index < 0 || index >= type->length)) {
            char message[96];
            snprintf(message, sizeof message, "array index out of bounds (index %" PRId64 ", length %" PRId64 ")",
                     index, type->length);
            fail(p, expr->operands.right->token, message);
        }
        expr->writable = expr->operands.left->writable;
        type = type->element;
    } else if (expr->kind == FIELD) {
        if (!type->record)
            fail(p, expr->token, "field access requires a structure");
        if (type->record->positional) fail(p, expr->token, "positional structure fields have no labels");
        Member *field = find_member(type->record->fields, expr->token);
        if (!field)
            fail(p, expr->token, type->slice ? "a slice has only the fields 'count' and 'items'" :
                                               "unknown structure field");
        expr->writable = expr->operands.left->writable && field->writable;
        type = field_type(p, type->record, field);
    }
    if (is_ordinal(type))
        expr->writable = false;
    return type;
}

/* In a cycle of choices and aliases every node can reach every base case.
   Collect the concrete exits once, independent of the order of declarations. */
static Type *forwarded_result(Parser *p, Inference *first, Inference *after)
{
    for (Inference *f = first; f != after; f = f->next) {
        Expr *e = f->expr;
        if ((e->kind == NAME_REF && e->tested) || (e->kind == CALL && !e->call.target)) return NULL;
        if (!infers_branch_type(e) && e->kind != CALL && e->kind != NAME_REF && e->kind != ASSIGN)
            return NULL;
    }
    BranchTypes types = {0};
    for (Inference *f = first; f != after; f = f->next) {
        p->file = f->expr->file;
        collect_sources(p, &types, f->expr);
    }
    return types.first ? joined_type(p, &types) : &i64_type;
}

/* A recursive result can acquire alternatives from several base cases, including
   those in mutually recursive functions. Propagate them until the group agrees. */
static void solve_component(Parser *p, Inference *first, Inference *after)
{
    /* A finite solution adds at most one structural layer per expression in
       this component to the types already available outside it. */
    size_t depth_limit = p->max_type_depth;
    for (Inference *f = first; f != after; f = f->next)
        ++depth_limit;
    for (;;) {
        bool changed = false;
        Expr *untyped_call = NULL;
        for (Inference *f = first; f != after; f = f->next) {
            Expr *e = f->expr;
            Type *type = evaluate_type(p, e);
            if (type && type != e->type) {
                if (type->depth > depth_limit)
                    fail(p, e->token, "recursive storage type needs an explicit function result");
                e->type = type;
                changed = true;
            } else if (!e->type && e->kind == CALL) {
                untyped_call = e;
            }
        }
        if (changed) continue;
        /* Preserve the I64 default for recursion with no concrete base type. */
        if (!untyped_call) break;
        untyped_call->type = &i64_type;
    }
}

static void finish_component(Parser *p, Inference *first, Inference *after)
{
    Type *shared = forwarded_result(p, first, after);
    if (!shared)
        solve_component(p, first, after);
    for (Inference *f = first; f != after; f = f->next) {
        if (shared) f->expr->type = shared;
        if (!f->expr->type) {
            p->file = f->expr->file;
            fail(p, f->expr->token, "cannot infer recursive type without an explicit function result");
        }
        f->expr->type_known = true;
        f->expr->inference = NULL;
    }
}

/* A compile-time operand can need an inferred result before the normal
   source-order walk reaches its definition. Bind each ordinary body once. */
static void bind_function_body(Parser *p, Function *f)
{
    if (f->body_bound) return;
    f->body_bound = true;
    SourceFile *file = p->file;
    bool init = p->init;
    FailureScope *failures = p->failures;
    ReturnBlock *returns = p->return_block;
    bool unevaluated = p->unevaluated;
    p->unevaluated = false;
    p->return_block = NULL;
    p->file = f->file;
    p->init = false;
    p->failures = failure_scope(p, f, NULL);
    resolve_body(p, &f->body, (Scope){.function = f}, f->result.resolved, f->result.resolved != &void_type);
    concrete_storage(p, &f->result, body_result(&f->body));
    p->failures = failures;
    p->init = init;
    p->file = file;
    p->return_block = returns;
    p->unevaluated = unevaluated;
}

/* Iterative Tarjan traversal. Acyclic dependencies are evaluated once and only
   a strongly connected group needs iteration. Long forward-call chains use no C stack. */
static void infer_type(Parser *p, Expr *expr)
{
    if (expr->type_known) return;
    Inference *frame = NULL, *stack = NULL;
    size_t index = 0;
    for (;;) {
        if (expr) {
            Function *target = expr->kind == CALL ? expr->call.target :
                               expr->kind == FUNCTION_REF ? expr->function : NULL;
            if (target && target->name.kind == TOK_NAME && !target->instance_id && !target->result.resolved)
                bind_function_body(p, target);
            if (expr->kind == NAME_REF && expr->token.kind == '?')
                fail(p, expr->token, "unresolved placeholder type; check for a cycle or give the initializer an explicit type");
            if (!expr->file || (!expr->type_source && expr->kind != RESULT_BLOCK))
                fail(p, expr->token, "reflection needs a known type; annotate the function result");
            Inference *f = &allocate(p)->inference;
            ++index;
            *f = (Inference){.expr = expr, .sources = type_sources(expr), .index = index,
                             .low = index, .parent = frame, .next = stack};
            expr->inference = f;
            frame = stack = f;
        }
        expr = next_source(&frame->sources);
        if (expr) {
            if (!expr->type_known && !expr->inference) continue;
            if (expr->inference && expr->inference->index < frame->low)
                frame->low = expr->inference->index;
            expr = NULL;
            continue;
        }
        if (frame->low == frame->index) {
            Inference *after = frame->next;
            if (stack == frame && frame->expr->type_source != frame->expr) {
                frame->expr->type = evaluate_type(p, frame->expr);
                frame->expr->type_known = true;
                frame->expr->inference = NULL;
            } else {
                finish_component(p, stack, after);
            }
            stack = after;
        }
        if (!frame->parent) return;
        if (frame->low < frame->parent->low) frame->parent->low = frame->low;
        frame = frame->parent;
    }
}

static void resolve_range(Parser *p, const Scope *scope, ForLoop *range)
{
    resolve(p, scope, range->variable.expr, &i64_type);
    resolve(p, scope, range->stop, &i64_type);
    resolve(p, scope, range->step, &i64_type);
    int64_t step;
    if (known_integer(range->step, &step)) {
        if (step == 0)
            fail(p, range->step->token, "range step must be nonzero");
    } else {
        range->runtime_step_check = true;
        p->unit->program.runtime_step_check = true;
    }
    range->variable.type = (TypeRef){.name = i64_type.name, .resolved = &i64_type};
}

static void warn_unused_local(Parser *p, Statement *binding, const char *message)
{
    if (binding->used)
        return;
    if (!p->pending_inputs) {
        source_warning(p->file->path, binding->name, message);
        return;
    }
    UnusedLocal *entry = &allocate(p)->unused;
    entry->binding = binding;
    entry->file = p->file;
    entry->message = message;
    entry->next = p->unused_locals;
    p->unused_locals = entry;
}

/* Each copy has fresh locals, lambdas and inferred types. Reuse the parsed
   body for the first field, including any returns already linked to its owner. */
static Body repeat_field_body(Parser *p, Loop *loop)
{
    FieldLoop *fields = loop->fields;
    p->token = fields->first;
    p->lexer = fields->lexer;
    p->parsing_types = fields->type_arguments;
    ReturnBlock extra = {0};
    ReturnBlock *owner = p->return_block;
    p->return_block = owner ? &extra : NULL;
    Body body = {0};
    p->loop = loop;
    parse_suite(p, &body, fields->indent, 1, "expected an indented for body");
    p->loop = NULL;
    p->return_block = owner;
    p->parsing_types = NULL;
    while (extra.sites) {
        Expr *site = extra.sites;
        extra.sites = site->returned.next;
        site->returned.target = owner;
        site->returned.next = owner->sites;
        owner->sites = site;
    }
    if (p->lambdas) finish_lambdas(p, ++p->next_instance_id);
    return body;
}

static void resolve_field_loop(Parser *p, const Scope *scope, Loop *loop)
{
    FieldLoop *fields = loop->fields;
    Statement *iterator = &loop->iteration->variable;
    Expr *source = iterator->expr->operands.left->memory.operand;
    resolve(p, scope, source, NULL);
    Type *type = reflection_type(p, source);
    if (!structure_type(type)) fail(p, source->token, "fieldsof requires a structure value");

    Statement *storage = append_statement(p, &fields->storage);
    storage->name = iterator->name;
    storage->local_id = ++p->next_local_id;
    storage->type = (TypeRef){.name = source->token, .resolved = type};
    storage->expr = source;
    Expr *base = node(p, NAME_REF, storage->name);
    Expr *root = storage_base(source);
    if (root->kind == NAME_REF || root->kind == DEREFERENCE || root->kind == INDEX) {
        Expr *address = node(p, ADDRESS_OF, source->token);
        address->operands.right = source;
        address->type = pointer_type(p, type, source->writable ? WRITE_POINTER : READ_POINTER, source->token);
        storage->type.resolved = address->type;
        storage->expr = address;
        bind_storage(base, storage);
        Expr *load = node(p, DEREFERENCE, source->token);
        load->operands.right = base;
        load->type = type;
        base = load;
    } else {
        bind_storage(base, storage);
    }
    if (type->record->fields && fields->lambdas) {
        p->lambdas = fields->lambdas;
        finish_lambdas(p, ++p->next_instance_id);
    }
    FieldBody **tail = &fields->bodies;
    Statement *value = loop->iteration->value_variable;
    int64_t position = 0;
    for (Member *m = type->record->fields; m; m = m->next, ++position) {
        Statement *alias = &allocate(p)->statement;
        alias->name = value ? value->name : iterator->name;
        alias->local_id = ++p->next_local_id;
        alias->type = (TypeRef){.name = alias->name, .resolved = field_type(p, type->record, m)};
        alias->writable = source->writable && m->writable;
        alias->field_alias = true;
        alias->expr = node(p, FIELD, alias->name);
        alias->expr->operands.field = m;
        alias->expr->operands.left = base;
        alias->expr->type = alias->type.resolved;
        FieldBody *copy = *tail = &allocate(p)->field_body;
        copy->body = m == type->record->fields ? loop->body : repeat_field_body(p, loop);
        Scope nested = {.parent = scope, .function = scope->function};
        if (value && !token_is(iterator->name, "_")) {
            /* Each expanded body gets a constant, never a runtime counter. */
            Statement *index = append_statement(p, &fields->storage);
            index->name = iterator->name;
            index->local_id = ++p->next_local_id;
            index->type = (TypeRef){.name = index->name, .resolved = &i64_type};
            index->expr = node(p, LITERAL, index->name);
            index->expr->value = index->integer_value = position;
            index->integer_known = true;
            nested.locals = index;
        }
        if (!token_is(alias->name, "_")) {
            alias->previous_binding = nested.locals;
            nested.locals = alias;
        }
        resolve_body(p, &copy->body, nested, NULL, false);
        tail = &copy->next;
    }
}

static void resolve_loop(Parser *p, const Scope *scope, Loop *loop)
{
    Scope nested = {.parent = scope, .function = scope->function};
    ForLoop *iteration = loop->iteration;
    loop->outer = enclosing_loop(scope);
    nested.loop = loop;
    if (loop->fields) {
        resolve_field_loop(p, scope, loop);
        return;
    }
    if (iteration) {
        if (iteration->stop)
            resolve_range(p, scope, iteration);
        else {
            resolve_storage_type(p, &iteration->variable.type);
            Type *type = iteration->variable.type.resolved;
            if (type && !type->pointee)
                fail(p, iteration->variable.type.name, "expected 'T@' or '~T@' for a reference loop variable");
            resolve(p, scope, iteration->variable.expr, type);
        }
        iteration->variable.local_id = ++p->next_local_id;
        if (!iteration->value_variable || !token_is(iteration->variable.name, "_"))
            nested.locals = &iteration->variable;
        if (iteration->value_variable) {
            Statement *value = iteration->value_variable;
            resolve(p, scope, value->expr, NULL);
            value->local_id = ++p->next_local_id;
            if (!token_is(value->name, "_")) {
                value->previous_binding = nested.locals;
                nested.locals = value;
            }
        }
    } else if (loop->precondition) {
        resolve(p, &nested, loop->precondition, &condition_context);
        nested.condition = loop->precondition;
        nested.condition_true = true;
    }
    resolve_body(p, &loop->body, nested, &condition_context, loop->keyword.kind == TOK_DO);
    if (iteration && !token_is(iteration->variable.name, "_"))
        warn_unused_local(p, &iteration->variable, "unused loop variable");
    if (iteration && iteration->value_variable && !token_is(iteration->value_variable->name, "_"))
        warn_unused_local(p, iteration->value_variable, "unused loop value");
}

static bool resolve_body(Parser *p, Body *body, Scope scope, Type *expected, bool use_result)
{
    const Scope *outer_types = p->type_scope;
    p->type_scope = outer_types && (scope.parent || scope.locals) ? &scope : NULL;
    Expr *result = body_result(body);
    bool runtime_result = false;
    if (result && result->missing_return && expected != &void_type)
        fail(p, result->token, missing_return);
    for (Statement *s = body->first; s; s = s->next) {
        scope.current = s;
        if (s->module_storage) p->init = true;
        if (s->loop) {
            resolve_loop(p, &scope, s->loop);
            continue;
        }
        if (s->name.text) {
            if (find_own_local(&scope, s->name) ||
                (is_function_scope(&scope) && (find_member(scope.function->parameters, s->name) ||
                                               find_member(scope.function->type_arguments, s->name))))
                fail(p, s->name, "duplicate local name");
            s->local_id = ++p->next_local_id;
            if (s->inputs) declare_inputs(p, &scope, s);
        }
        if (s->name.text && !s->module_storage && !s->dimensions && !s->type.qualifiers &&
            !s->type.pointers && !s->type.next && (!s->type.name.text || token_is(s->type.name, "Type"))) {
            Expr *operand = s->expr;
            bool explicit_type = s->type.name.text != NULL;
            Token spelling = {.text = ""};
            Type *type = type_value(p, &scope, operand, &spelling, explicit_type);
            if (type) {
                if (s->writable) fail(p, s->name, "Type bindings are read-only");
                p->type_scope = &scope;
                s->type_value = &allocate(p)->member;
                s->type_value->type = (TypeRef){.name = spelling, .resolved = type};
                s->previous_binding = scope.locals;
                scope.locals = s;
                continue;
            }
            if (explicit_type) fail(p, operand->token, "expected a compile-time type for Type binding");
        }
        if (!s->module_storage)
            resolve_storage_type(p, &s->type);
        if (s->dimensions)
            s->type.resolved = resolve_dimensions(p, &scope, s->type.resolved, s->dimensions, s->name);
        check_writable_type(p, &s->type, s->writable);
        bool yields = s->expr == result && use_result;
        s->expr->discarded = !s->name.text && !yields;
        Type *context = yields ? expected : s->type.resolved;
        if (s->expr == result && s->expr->kind == RESULT_BLOCK && expected == &void_type)
            context = expected;
        bool constant = resolve(p, &scope, s->expr, context);
        if (s->name.text) concrete_storage(p, &s->type, s->expr);
        if (yields)
            runtime_result = !constant;
        if (s->name.text) {
            if (!s->writable) {
                if (is_float(s->expr->type))
                    s->float_known = known_float(s->expr, &s->float_value);
                else {
                    s->integer_known = known_integer(s->expr, &s->integer_value);
                    if (!s->integer_known)
                        s->wide_integer_known = known_wide_integer(s->expr, &s->wide_integer_value);
                }
                if (integer_type(s->expr->type))
                    s->constant_initializer = integer_constant_source(s->expr);
            }
            if (!s->module_storage) {
                s->previous_binding = scope.locals;
                scope.locals = s;
            }
        }
    }
    if (use_result && !result && (scope.parent || scope.function)) {
        Token where = body->last->loop ? body->last->loop->keyword :
                      body->last->name.text ? body->last->name : body->last->expr->token;
        fail(p, where, is_function_scope(&scope) ? missing_return :
             "conditional branch must end with a value");
    }
    for (Statement *s = body->first; s; s = s->next) {
        for (Placeholder *i = s->inputs; i; i = i->next)
            if (i->declares && !i->slot->fills)
                fail(p, i->use->token, "placeholder is never bound in this scope");
        if (s->name.text && !s->module_storage)
            warn_unused_local(p, s, "unused local");
    }
    p->type_scope = outer_types;
    return runtime_result;
}

static void record_conversion(Parser *p, Type *from, Type *to)
{
    if (from == to || !from->alternatives || !to->alternatives ||
        (!from->custom_layout && !to->custom_layout))
        return;
    VariantConversion **list = &p->unit->program.conversions;
    for (VariantConversion *c = *list; c; c = c->next)
        if (c->from == from && c->to == to) return;
    VariantConversion *c = &allocate(p)->conversion;
    *c = (VariantConversion){.from = from, .to = to, .next = *list};
    *list = c;
}

/* Spell a resolved type from the base out, including each pointer's permissions. */
static void describe_type(char *buf, size_t size, const Type *type, bool writable)
{
    if (!borrows_items(type)) {
        snprintf(buf, size, "%s%.*s", writable ? "~" : "",
                 (int)(type->name.length < size ? type->name.length : size), type->name.text);
        return;
    }
    const char *suffix = type->slice ? (writable ? "[]~@" : "[]@") : writable ? "~@" : "@";
    if (type->slice) type = type->slice;
    size_t length = strlen(suffix);
    if (size <= length + 3) {
        snprintf(buf, size, "...");
        return;
    }
    describe_type(buf, size - length, type->pointee, type->pointer_access == WRITE_POINTER);
    strcat(buf, suffix);
}

static void check_type(Parser *p, Token where, Type *wanted, Type *found)
{
    if (wanted == found) return;
    const IntegerRange *to = fixed_integer_range(wanted), *from = fixed_integer_range(found);
    if (to && from) {
        if (range_fits(from, to)) return;
        char message[96];
        snprintf(message, sizeof message, "expected type '%s', got '%s' (use an explicit cast)",
                 wanted->name.text, found->name.text);
        fail(p, where, message);
    }
    if (native_info(wanted) && native_info(found) && !is_float(wanted) && !is_float(found)) {
        p->unit->program.native_integer_inputs[wanted->tag - TAG_NATIVE] |= UINT32_C(1) << (found->tag - TAG_NATIVE);
        return;
    }
    if (wanted == &i64_type && native_info(found) && !is_float(found)) {
        p->unit->program.widen_to_i64 |= UINT32_C(1) << (found->tag - TAG_NATIVE);
        return;
    }
    if ((wanted == &i64_type && (found == &bool_type || is_ordinal(found))) ||
        (wanted == &c_int_type && (found == &bool_type || found == &u8_type)) ||
        (is_float(wanted) && is_float(found) && (!single_precision(wanted) || single_precision(found))) ||
        (wanted == &ordinal_type && is_ordinal(found)) || (wanted == &range_type && is_table(found)))
        return;
    if (wanted->alternatives) {
        if (!found->alternatives) {
            Type *member = variant_member(wanted, found);
            if (!member) fail(p, where, "value does not match any variant alternative");
            if (member == &i64_type) check_type(p, where, member, found);
            return;
        }
        for (Alternative *a = found->alternatives; a; a = a->next)
            if (!variant_contains(wanted, a->type))
                fail(p, where, "destination variant does not admit every source alternative");
        record_conversion(p, found, wanted);
        return;
    }
    if (wanted->slice || found->slice) {
        if (wanted->slice_layout == found->slice_layout) {
            if (wanted->slice->pointer_access == WRITE_POINTER)
                fail(p, where, "writable slice requires writable storage");
            return;
        }
        if (wanted->slice && found->pointee == wanted->slice->pointee)
            fail(p, where, "a pointer has no count (make a slice with 'pointer[0 to count]')");
        if (found->slice && accepts_pointee(wanted, found->slice->pointee))
            fail(p, where, "a slice does not convert to a pointer (pass its 'items' field)");
        char expected[96], actual[96], message[240];
        describe_type(expected, sizeof expected, wanted, false);
        describe_type(actual, sizeof actual, found, false);
        snprintf(message, sizeof message, "expected type '%s', got '%s'", expected, found->element ? "an array" : actual);
        fail(p, where, message);
    }
    if (wanted->pointee) {
        if (accepts_pointee(wanted, found->pointee)) {
            if (wanted->pointer_access == WRITE_POINTER && found->pointer_access != WRITE_POINTER)
                fail(p, where, "writable pointer requires writable storage");
            return;
        }
        char name[128], message[160];
        describe_type(name, sizeof name, wanted, false);
        snprintf(message, sizeof message, "expected pointer of type '%s'", name);
        fail(p, where, message);
    }
    if (found->pointee)
        fail(p, where, "unexpected pointer value");
    if (wanted->element) {
        if (!found->element)
            fail(p, where, "expected an array value");
        if (wanted->element != found->element)
            fail(p, where, "array element types do not match");
        if (wanted->length && wanted->length != found->length)
            fail(p, where, "array length does not match the declared length");
        return;
    }
    if (found->element)
        fail(p, where, "expected a scalar or structure value, got an array");
    if (matches_capture_contract(found, wanted))
        fail(p, where, "capturing function needs storage for its captures; a plain function pointer cannot hold it");
    if (found->call_result && wanted->call_result) {
        Member *a = wanted->parameters, *b = found->parameters;
        for (size_t i = 1; a && b; ++i, a = a->next, b = b->next) {
            if (a->type.resolved == b->type.resolved) continue;
            char expected[96], actual[96], message[320];
            describe_type(expected, sizeof expected, a->type.resolved, false);
            describe_type(actual, sizeof actual, b->type.resolved, false);
            snprintf(message, sizeof message, "incompatible function signature (parameter %zu expects '%s', got '%s')",
                     i, expected, actual);
            fail(p, where, message);
        }
        if (a || b) fail(p, where, "incompatible function signature (parameter counts differ)");
        if (found->call_result != wanted->call_result)
            fail(p, where, "incompatible function signature (result types differ)");
        if (!found->closure && found->errors && failures_fit(found->errors, wanted->errors)) return;
        if (!same_failures(found->errors, wanted->errors))
            fail(p, where, failures_fit(found->errors, wanted->errors) ?
                 "this callable cannot fail but its destination can; call it from a lambda, or bind it to a local and pass that" :
                 "incompatible function signature (throws contracts differ)");
        fail(p, where, "incompatible function signature (capture layouts differ)");
    }
    Token actual = found->name;
    Token expected = wanted->name;
    if (same_name(actual, expected))
        fail(p, where, "expected type and actual type come from different structure declarations");
    char message[256];
    snprintf(message, sizeof message, "expected type '%.*s', got '%.*s'",
             (int)(expected.length < 100 ? expected.length : 100), expected.text,
             (int)(actual.length < 100 ? actual.length : 100), actual.text);
    fail(p, where, message);
}

static void check_value_type(Parser *p, Expr *expr, Type *wanted)
{
    if (expr->type == &never_type) return;
    if (wanted->alternatives && !expr->type->alternatives) {
        Type *member = expr->kind == WIDE_INTEGER && expr->type == &i64_type ? NULL : variant_member(wanted, expr->type);
        int64_t key;
        if ((!member || member == &i64_type) && is_ordinal(expr->type) && known_integer(expr, &key)) {
            for (Alternative *a = wanted->alternatives; a; a = a->next)
                if (a->type->keys && range_slot(a->type->keys, key, NULL)) {
                    member = a->type;
                    break;
                }
        }
        if (!member && expr->type->element)
            member = variant_pointer(wanted, expr->type->element, expr->writable ? WRITE_POINTER : READ_POINTER);
        if (!member && expr->type->element)
            member = variant_slice(wanted, expr->type->element, expr->writable ? WRITE_POINTER : READ_POINTER);
        if (!member && is_zero_literal(expr)) {
            for (Alternative *a = wanted->alternatives; a; a = a->next) {
                if (!a->type->pointee && !a->type->call_result) continue;
                if (member)
                    fail(p, expr->token, "null matches several variant alternatives (give it a pointer type)");
                member = a->type;
            }
        }
        if (!member && (is_integer_literal(expr) || expr->kind == REAL_LITERAL)) {
            for (Alternative *a = wanted->alternatives; a; a = a->next) {
                if (!native_info(a->type) || (expr->kind == REAL_LITERAL && !is_float(a->type)) ||
                    (expr->kind == WIDE_INTEGER && is_float(a->type))) continue;
                const IntegerRange *range = fixed_integer_range(a->type);
                if (range && !literal_fits(expr, range)) continue;
                if (member) fail(p, expr->token, "numeric literal matches several types (give it a type)");
                member = a->type;
            }
            if (member) expr->type = member;
        }
        if (!member && variant_contains(wanted, &u8_type) && accepts_byte_literal(p, expr))
            member = &u8_type;
        if (!member)
            fail(p, expr->token, "value does not match any variant alternative");
        if (member == &i64_type) check_type(p, expr->token, member, expr->type);
        expr->injection = member;
        return;
    }
    int64_t key;
    if (wanted->keys && is_ordinal(expr->type) && known_integer(expr, &key) &&
        range_slot(wanted->keys, key, NULL))
        return;
    if (wanted->slice && expr->type->element) {
        if (wanted->slice->pointee != expr->type->element)
            fail(p, expr->token, "array element type does not match the slice");
        if (wanted->slice->pointer_access == WRITE_POINTER && !expr->writable)
            fail(p, expr->token, "writable slice requires writable storage");
        return;
    }
    if (accepts_pointee(wanted, expr->type->element)) {
        if (wanted->pointer_access == WRITE_POINTER && !expr->writable)
            fail(p, expr->token, "writable pointer requires writable storage");
        return;
    }
    check_type(p, expr->token, wanted, expr->type);
}

/* Numeric literals can take the type of the other operand. Keep named values
   of different native integer types from acquiring an implicit C conversion. */
static bool adapt_literal(Expr *e, Type *target)
{
    if (e->kind == REAL_LITERAL && !is_float(target)) return false;
    if (e->kind != REAL_LITERAL && !is_integer_literal(e)) return false;
    if (e->kind == WIDE_INTEGER && is_float(target)) return false;
    e->type = target;
    return true;
}

static Type *numeric_type(Parser *p, Expr *left, Expr *right)
{
    Type *a = left->type, *b = right->type;
    if (native_info(a) && a != &c_int_type && adapt_literal(right, a)) b = a;
    else if (native_info(b) && b != &c_int_type && adapt_literal(left, b)) a = b;
    if (native_info(a) && a == b) return a;
    if (a != b) {
        const IntegerRange *ar = fixed_integer_range(a), *br = fixed_integer_range(b);
        if (range_fits(ar, br)) return b;
        if (range_fits(br, ar)) return a;
    }
    if (is_float(a) && is_float(b)) {
        if (single_precision(a) != single_precision(b)) return single_precision(a) ? b : a;
        /* Equal precision with different spellings selects the fixed-width type. */
        return single_precision(a) ? &native_types[N_F32].type : &native_types[N_F64].type;
    }
    check_type(p, left->token, &i64_type, a);
    check_type(p, right->token, &i64_type, b);
    return &i64_type;
}

/* Called after both operands have their inferred types. */
static Type *common_scalar_type(Parser *p, Token op, Expr *left, Expr *right)
{
    if (left->type == &never_type) return right->type;
    if (right->type == &never_type) return left->type;
    if (left->type == &rune_type && right->type == &rune_type) return &rune_type;
    if ((left->type->closure || right->type->closure) && !is_zero_literal(left) && !is_zero_literal(right))
        fail(p, op, "capturing function values cannot be compared");
    if (left->type->call_result || right->type->call_result) {
        if (is_zero_literal(left)) return right->type;
        if (is_zero_literal(right) || left->type == right->type) return left->type;
        fail(p, op, "expected matching function signatures or the literal 0");
    }
    if (left->type->pointee || right->type->pointee) {
        if (is_zero_literal(left))
            return right->type;
        if (is_zero_literal(right))
            return left->type;
        if (left->type->pointee != right->type->pointee)
            fail(p, op, "expected pointers to the same type or the literal 0");
        return left->type->pointer_access == READ_POINTER ? left->type : right->type;
    }
    return numeric_type(p, left, right);
}

static Type *arithmetic_type(Parser *p, const Expr *expr)
{
    Expr *right = expr->operands.right;
    Expr *left = expr->operands.left;
    if (expr->kind == BITWISE) {
        require_bitwise_integer(p, right);
        if (!left) return is_ordinal(right->type) ? &i64_type : right->type;
        require_bitwise_integer(p, left);
        if (shift_operator(expr->token)) {
            check_shift_count(p, left, right);
            return is_ordinal(left->type) ? &i64_type : left->type;
        }
        /* Byte and C int arithmetic can promote to I64. Masks keep the
           operand width, including when the other operand is a literal. */
        Type *a = left->type, *b = right->type;
        if (a == b) return is_ordinal(a) ? &i64_type : a;
        if ((a == &u8_type || a == &c_int_type) && adapt_literal(right, a)) return a;
        if ((b == &u8_type || b == &c_int_type) && adapt_literal(left, b)) return b;
        return numeric_type(p, left, right);
    }
    if (!left) {
        if (native_info(right->type)) return right->type;
        check_type(p, right->token, &i64_type, right->type);
        return &i64_type;
    }
    if (!left->type->pointee && !right->type->pointee) {
        Type *result = numeric_type(p, left, right);
        if (is_float(result) && expr->token.kind == '%')
            fail(p, expr->token, "remainder requires integers");
        return result;
    }
    if (expr->token.kind != '+' && expr->token.kind != '-')
        fail(p, expr->token, "unexpected pointer value");
    if (opaque_type(left->type->pointee) || opaque_type(right->type->pointee))
        fail(p, expr->token, "pointer arithmetic requires a known element size");
    if (left->type->pointee && right->type->pointee) {
        if (expr->token.kind == '+')
            fail(p, expr->token, "cannot add two pointers");
        if (left->type->pointee != right->type->pointee)
            fail(p, expr->token, "pointer subtraction requires pointers to the same type");
        return &i64_type;
    }
    if (right->type->pointee && expr->token.kind == '-')
        fail(p, expr->token, "cannot subtract a pointer from an integer");
    if (!left->type->pointee)
        check_type(p, left->token, &i64_type, left->type);
    if (!right->type->pointee)
        check_type(p, right->token, &i64_type, right->type);
    if (left->type->pointee)
        return left->type;
    return right->type->pointee ? right->type : &i64_type;
}

static void native_callback_argument(Parser *p, Expr *call, Expr *arg, Member *param)
{
    Type *signature = param->type.resolved;
    if (!signature->call_result || signature->closure) return;
    Type *actual = concrete_result(p, arg, signature);
    if (!matches_capture_contract(actual, signature)) return;
    arg->expected = actual;
    if (call->unevaluated) return;
    Program *program = &p->unit->program;
    NativeCallback *cb = &allocate(p)->native_callback;
    *cb = (NativeCallback){.call = call, .argument = arg, .signature = signature,
                          .id = ++p->next_callback_id, .next = program->native_callbacks};
    program->native_callbacks = arg->native_callback = cb;
    actual->closure->unbounded_entry = call;
}

static Function *native_receiver(Expr *call)
{
    Function *f = call->call.target;
    if (!f && call->call.callee->type_known)
        f = known_receiver(call->call.callee);
    return f && is_external(f) && !f->interface_decl ? f : NULL;
}

static void check_spread(Parser *p, Expr *call)
{
    Token where = call->call.spread;
    Expr *source = call->call.arguments;
    if (!structure_type(source->type))
        fail(p, where, "argument spread requires a structure");
    call->call.spread_source = source;
    call->call.arguments = NULL; /* No argument survives a zero-field spread. */
    Expr **tail = &call->call.arguments;
    Member *param = call_parameters(call);
    for (Member *field = source->type->record->fields; field; field = field->next) {
        if (!param)
            fail(p, where, "too many arguments from structure spread");
        Expr *arg = *tail = node(p, FIELD, where);
        arg->operands.left = source;
        arg->type = field->type.resolved;
        arg->writable = source->writable && field->writable;
        arg->expected = param->type.resolved;
        arg->type_known = true;
        arg->operands.field = field;
        if (native_receiver(call)) native_callback_argument(p, call, arg, param);
        check_value_type(p, arg, arg->expected);
        tail = &arg->next_argument;
        param = param->next;
    }
    if (param)
        fail(p, where, "too few arguments from structure spread");
}

static bool carries_pointer(const Type *type)
{
    if (borrows_items(type) || type->closure) return true;
    for (Alternative *a = type->alternatives; a; a = a->next)
        if (borrows_items(a->type)) return true;
    return false;
}

static void queue_pointer_source(Parser *p, PointerOrigin **pending, Expr *source, size_t loads)
{
    if (!source) return;
    for (PointerOrigin *seen = source->return_checks; seen && seen->check == p->escape_check; seen = seen->next_for_expr)
        if (seen->loads == loads) return;
    PointerOrigin *origin = &allocate(p)->origin;
    *origin = (PointerOrigin){source, loads, p->escape_check, *pending, source->return_checks};
    *pending = source->return_checks = origin;
}

/* Track addresses separately from the values loaded through them. Returning &p
   exposes the slot; returning *(&p) exposes whatever p holds. */
typedef enum { RETURN_VALUE, MODULE_STORE, THROWN_PAYLOAD, HANDLER_RESULT, NATIVE_CALLBACK } EscapeKind;

static bool outlives_handler(const Expr *base, size_t outer_local_id)
{
    return base->kind == NAME_REF && (!base->binding || base->binding->local_id <= outer_local_id);
}

static void check_pointer_escape(Parser *p, Expr *result, EscapeKind kind, size_t outer_local_id)
{
    ++p->escape_check;
    bool module_store = kind == MODULE_STORE;
    PointerOrigin *pending = NULL;
    queue_pointer_source(p, &pending, result, 0);
    while (pending) {
        Expr *e = pending->expr;
        size_t loads = pending->loads;
        pending = pending->next;
        if (e->kind == FUNCTION_REF && e->function->captures) {
            for (Capture *c = e->function->captures; c; c = c->next)
                if (carries_pointer(c->source->type))
                    queue_pointer_source(p, &pending, c->source, 0);
        }
        bool aggregate = kind != RETURN_VALUE && (e->type->record || e->type->element);
        if (aggregate && (e->kind == CONSTRUCT || e->kind == ARRAY_LITERAL)) {
            Expr *item = e->kind == CONSTRUCT ? e->construct.items : e->array.items;
            for (; item; item = item->next_argument)
                if (carries_pointer(item->type) || item->type->element || item->type->record)
                    queue_pointer_source(p, &pending, item, 0);
        }
        Type *destination = e->injection ? e->injection : e->expected;
        if (e->type->element && !loads && (kind == RETURN_VALUE || borrows_items(destination))) {
            Expr *base = storage_base(e);
            if (kind == HANDLER_RESULT && outlives_handler(base, outer_local_id))
                continue;
            if (base->kind == NAME_REF && base->binding && base->binding->module_storage)
                continue;
            if (module_store && e->module_init && base->kind != NAME_REF &&
                base->kind != DEREFERENCE && base->kind != INDEX)
                continue; /* Startup borrows a computed array in static storage. */
            if (base->kind == DEREFERENCE)
                queue_pointer_source(p, &pending, base->operands.right, 0);
            else if (base->kind == INDEX && base->operands.left->type->pointee)
                queue_pointer_source(p, &pending, base->operands.left, 0);
            else if (kind == HANDLER_RESULT)
                fail(p, e->token, "handler result borrows local array storage");
            else
                fail(p, e->token, kind == THROWN_PAYLOAD ? "exception payload borrows local array storage" :
                                 module_store ? "cannot store a pointer to local array storage in a module binding" :
                                                 "cannot return a pointer to local array storage");
        }
        if (!aggregate && !carries_pointer(e->type))
            continue;
        if (e->kind == ADDRESS_OF) {
            if (loads) {
                queue_pointer_source(p, &pending, e->operands.right, loads - 1);
                continue;
            }
            Expr *base = storage_base(e->operands.right);
            if (kind == HANDLER_RESULT && outlives_handler(base, outer_local_id))
                continue;
            if (base->kind == NAME_REF && base->binding && base->binding->module_storage)
                continue;
            if (base->kind == NAME_REF && kind == HANDLER_RESULT)
                fail(p, e->token, "handler cannot return the address of a local");
            if (base->kind == NAME_REF && kind == NATIVE_CALLBACK)
                fail(p, e->token, "retained C callback captures the address of a local or parameter");
            if (base->kind == NAME_REF && kind == THROWN_PAYLOAD)
                fail(p, e->token, "exception payload contains the address of a local or parameter");
            if (base->kind == NAME_REF && module_store)
                fail(p, e->token, "cannot store the address of a local or parameter in a module binding");
            if (base->kind == NAME_REF)
                fail(p, e->token, base->binding ? "cannot return the address of a local" :
                                                 "cannot return the address of a value parameter");
            /* The address designates storage reached through a pointer. */
            queue_pointer_source(p, &pending, base->kind == DEREFERENCE ? base->operands.right : base->operands.left, 0);
        } else if (e->kind == POINTER_CAST) {
            queue_pointer_source(p, &pending, e->operands.right, loads);
        } else if (e->kind == DEREFERENCE) {
            queue_pointer_source(p, &pending, e->operands.right, loads + 1);
        } else if (e->kind == REALLOCATE && loads) {
            queue_pointer_source(p, &pending, e->memory.operand, loads);
        } else if (e->kind == INDEX && e->operands.left->type->pointee) {
            queue_pointer_source(p, &pending, e->operands.left, loads + 1);
        } else if (e->kind == SLICE || (e->kind == FIELD && e->operands.left->type->slice)) {
            queue_pointer_source(p, &pending, e->operands.left, loads);
        } else if (e->kind == NAME_REF && e->binding && e->binding->placeholder) {
            for (Expr *fill = e->binding->fills; fill; fill = fill->operands.next_fill)
                queue_pointer_source(p, &pending, fill->operands.right, loads);
        } else if (e->kind == NAME_REF && e->binding && !e->binding->module_storage && !e->binding->reassigned) {
            queue_pointer_source(p, &pending, e->binding->expr, loads);
        } else if (e->kind == RESULT_BLOCK) {
            TypeSources sources = type_sources(e);
            for (Expr *source; (source = next_source(&sources)); )
                queue_pointer_source(p, &pending, source, loads);
        } else if (e->kind == CONDITIONAL) {
            queue_pointer_source(p, &pending, alternative_value(e), loads);
            queue_pointer_source(p, &pending, body_result(&e->branch->yes), loads);
        } else if (e->kind == MATCH) {
            for (MatchArm *arm = e->match->arms; arm; arm = arm->next)
                queue_pointer_source(p, &pending, body_result(&arm->body), loads);
        } else if (e->kind == CALL && e->call.handlers) {
            for (MatchArm *arm = e->call.handlers->arms; arm; arm = arm->next)
                queue_pointer_source(p, &pending, body_result(&arm->body), loads);
        } else if (e->kind == ARITHMETIC) {
            queue_pointer_source(p, &pending, e->operands.left->type->pointee ? e->operands.left : e->operands.right, loads);
        } else if (e->kind == ASSIGN || e->kind == FILL) {
            queue_pointer_source(p, &pending, e->token.kind == '=' ? e->operands.right : e->operands.left, loads);
        }
    }
}

static bool covers_key(const Match *match, int64_t key)
{
    for (MatchArm *arm = match->arms; arm; arm = arm->next) {
        if (arm->guard) continue;
        for (Expr *label = arm->labels; label; label = label->next_argument) {
            if (label->kind == TYPE_PATTERN) {
                if (type_pattern_covers_key(label->type, key))
                    return true;
            } else if (is_ordinal(label->type) && label->value == key) {
                return true;
            }
        }
    }
    return false;
}

static bool accepts_subject_pattern(const Type *subject, const Expr *label)
{
    if (label->kind != TYPE_PATTERN && is_ordinal(label->type))
        return type_pattern_covers_key(subject, label->value);
    return type_pattern_overlaps(label->type, subject);
}

static void check_coverage(Parser *p, const Expr *expr, Type *type)
{
    bool seen[UINT8_MAX + 1u] = {0};
    unsigned remaining = 0;
    if (type == &bool_type) remaining = 2;
    if (type == &u8_type || type == &native_types[N_I8].type) remaining = UINT8_MAX + 1u;
    for (MatchArm *arm = expr->match->arms; arm; arm = arm->next) {
        if (arm->guard) continue;
        if (!arm->labels) return;
        for (Expr *label = arm->labels; label; label = label->next_argument) {
            if (label->kind == TYPE_PATTERN && type_pattern_covers(label->type, type))
                return;
            if (remaining && label->type == type && label->kind == LITERAL) {
                uint8_t slot = (uint8_t)label->value;
                if (!seen[slot]) {
                    seen[slot] = true;
                    if (--remaining == 0) return;
                }
            }
        }
    }
    if (type->keys) {
        for (RangeEntry *e = type->keys->entries; e; e = e->next)
            if (!covers_key(expr->match, e->key)) {
                char message[192];
                snprintf(message, sizeof message, "match does not cover '%.*s'",
                         (int)(e->name.length < 150 ? e->name.length : 150), e->name.text);
                fail(p, expr->token, message);
            }
        return;
    }
    if (expr->match->subject->type->alternatives) {
        char name[144], message[220];
        describe_type(name, sizeof name, type, false);
        snprintf(message, sizeof message, "match must cover all possible values (missing coverage for '%s')", name);
        fail(p, expr->token, message);
    }
    fail(p, expr->token, "match must cover all possible values or provide an '_' arm");
}

static void check_match(Parser *p, Expr *expr)
{
    Match *match = expr->match;
    Type *subject = match->subject->type;
    if (!subject->alternatives && (!value_tag(subject) || value_tag(subject) >= TAG_TABLE))
        fail(p, match->subject->token, "match requires a scalar or variant subject");
    for (MatchArm *arm = match->arms; arm; arm = arm->next) {
        for (Expr *label = arm->labels; label; label = label->next_argument) {
            if (label == arm->labels) arm->input_type = label->type;
            else if (label->type != arm->input_type) arm->input_type = NULL;
            if (!accepts_subject_pattern(subject, label)) {
                if (subject->keys && is_ordinal(label->type))
                    fail(p, label->token, "ordinal is outside the subject's enum");
                fail(p, label->token, "match pattern must have the subject's type");
            }
        }
        if (arm->parameter && !arm->parameter->type.resolved)
            arm->parameter->type.resolved = arm->input_type;
        if (arm->parameter && arm->input_type)
            record_conversion(p, subject, arm->input_type);
        if (arm->parameter && arm->parameter->type.resolved)
            check_type(p, arm->parameter->name, arm->parameter->type.resolved,
                       arm->input_type ? arm->input_type : subject);
        Expr *value = body_result(&arm->body);
        if (arm->lambda && carries_pointer(value->type))
            check_pointer_escape(p, value, RETURN_VALUE, 0);
        /* Context can widen scalars and weaken pointers. Array temporaries still
           need one concrete storage type across all arms before any decay. */
        if (!expr->discarded && !infers_branch_type(expr) && value->type != expr->type &&
            (!expr->expected || (value->type->element && !expr->type->alternatives && !expr->type->slice) || expr->type->element))
            fail(p, value->token, "match arms with different result types need an explicit common result type");
    }
    if (subject->alternatives) {
        for (Alternative *a = subject->alternatives; a; a = a->next)
            check_coverage(p, expr, a->type);
    } else {
        check_coverage(p, expr, subject);
    }
}

/* Resolve module declarations dependency-first where possible. Back edges
   are harmless here; cycles in actual initial values are diagnosed separately. */
static void order_module_declarations(Parser *p)
{
    SourceFile **tail = &p->unit->program.initializers;
    SourceFile *file = p->unit->program.files;
    ModuleVisit *parent = NULL;
    while (file) {
        if (!file->visit) {
            ModuleVisit *v = file->visit = &allocate(p)->module_visit;
            *v = (ModuleVisit){.file = file, .edge = file->imports, .parent = parent};
        }
        ModuleVisit *v = file->visit;
        if (v->edge) {
            SourceFile *dep = v->edge->source;
            v->edge = v->edge->next;
            if (!dep->visit) {
                parent = v;
                file = dep;
            }
        } else {
            if (file->bindings.first) {
                *tail = file;
                tail = &file->next_init;
                for (Statement *s = file->bindings.first; s; s = s->next) s->module_storage = true;
            }
            parent = v->parent;
            file = parent ? parent->file : NULL;
        }
    }
}

/* Reduce into a separate expression tree. Function bodies still emit their
   normal run-time code; only this use of the function is specialized to data. */
typedef struct {
    Statement *values;
    Expr *returned, *capture_values;
} StaticFrame;

/* Limit both evaluation work and the expansion of shared values into C syntax. */
enum { STATIC_LIMIT = 100000 };

static void static_child(Parser *p, Expr *parent, const Expr *child)
{
    if (child->height >= MAX_DEPTH || child->static_nodes >= STATIC_LIMIT - parent->static_nodes)
        fail(p, p->static_site, "module initializer exceeds the static evaluation limit");
    if (parent->height <= child->height) parent->height = child->height + 1;
    parent->static_nodes += 1 + child->static_nodes;
}

static _Noreturn void runtime_initializer(Parser *p)
{
    fail(p, p->static_site, "module initializer requires runtime execution (call setup from main.at)");
}

static Expr *static_copy(Parser *p, const Expr *expr)
{
    Expr *copy = &allocate(p)->expr;
    *copy = *expr;
    copy->next_argument = NULL;
    copy->expected = copy->injection = NULL;
    copy->temporary = copy->array_backing = 0;
    return copy;
}

static Type *storage_type(const Statement *s)
{
    return s->type.resolved && !unsized_array(s->type.resolved) ? s->type.resolved : s->expr->type;
}

static Expr *static_zero(Parser *p, Type *type)
{
    Expr *e = &allocate(p)->expr;
    e->kind = type->record || is_table(type) ? CONSTRUCT : type->element ? ARRAY_LITERAL : LITERAL;
    e->type = type;
    return e;
}

static Expr *static_integer(Parser *p, int64_t value)
{
    Expr *e = static_zero(p, &i64_type);
    e->value = value;
    e->c_constant = e->type_known = true;
    return e;
}

/* Find the array behind a constant slice's pointer, adding up its offsets. */
static Expr *static_items(Expr *items, int64_t *offset)
{
    for (;;) {
        Expr *source = items->operands.right;
        if (items->kind == POINTER_CAST && source->type->pointee == items->type->pointee) {
            items = source;
        } else if (items->kind == ARITHMETIC && items->token.kind == '+' && items->type->pointee &&
                   items->operands.left->type->pointee && source->kind == LITERAL &&
                   *offset >= 0 && source->value >= 0 && *offset <= INT64_MAX - source->value) {
            *offset += source->value;
            items = items->operands.left;
        } else return items;
    }
}

/* Build the pointer and count as C address and integer constants. */
static Expr *static_slice(Parser *p, Type *type, Expr *items, int64_t start, int64_t count)
{
    items = static_items(items, &start);
    if (start) {
        Expr *sum = &allocate(p)->expr;
        *sum = (Expr){.kind = ARITHMETIC, .token = {.kind = '+', .text = "+", .length = 1}, .type = items->type};
        sum->operands.left = items;
        sum->operands.right = static_integer(p, start);
        static_child(p, sum, items);
        items = sum;
    }
    Expr *cast = &allocate(p)->expr;
    cast->kind = POINTER_CAST;
    cast->type = type->slice_layout->slice;
    cast->operands.right = items;
    static_child(p, cast, items);
    cast->next_argument = static_integer(p, count);
    Expr *slice = static_zero(p, type);
    slice->construct.items = cast;
    static_child(p, slice, cast);
    static_child(p, slice, cast->next_argument);
    return slice;
}

static Expr *static_convert(Parser *p, Expr *value, Type *to)
{
    if (!value) runtime_initializer(p);
    if (!to || to == value->type || unsized_array(to)) return value;
    if (value->kind == TABLE_REF && is_table(to)) {
        Expr *table = static_copy(p, value);
        table->type = to;
        return table;
    }
    if (value->kind == STATIC_VARIANT && to->alternatives)
        value = value->operands.right;
    if (to->slice && value->type->slice) {
        Expr *view = static_copy(p, value);
        view->type = to;
        return view;
    }
    if (to->slice)
        return static_slice(p, to, static_convert(p, value, to->slice), 0, value->type->length);
    Expr *cast = &allocate(p)->expr;
    cast->type = to;
    cast->operands.right = value;
    if (to->alternatives) {
        Type *member = variant_member(to, value->type);
        if (!member) runtime_initializer(p);
        cast->kind = STATIC_VARIANT;
        cast->operands.right = static_convert(p, value, member);
    } else if (to->pointee && value->type->element) {
        cast->kind = STATIC_DECAY;
        if (value->kind != NAME_REF && value->kind != FIELD && value->kind != INDEX) {
            Statement *storage = append_statement(p, &p->unit->program.static_backings);
            storage->name = (Token){.kind = TOK_NAME, .text = "array", .length = 5};
            storage->local_id = ++p->next_local_id;
            storage->static_value = storage->expr = value;
            storage->module_storage = true;
            storage->writable = true;
            Expr *ref = static_copy(p, value);
            ref->kind = NAME_REF;
            ref->binding = storage;
            ref->unrefined = NULL;
            cast->operands.right = ref;
        }
    } else {
        cast->kind = to->pointee || to->call_result ? POINTER_CAST : NUMERIC_CAST;
    }
    static_child(p, cast, cast->operands.right);
    return cast;
}

static Expr *static_expr(Parser *p, Expr *e, StaticFrame *frame, unsigned depth);
static Expr *static_binding(Parser *p, Statement *s, unsigned depth);

static bool has_defaults(const Type *type)
{
    while (type->element) type = type->element;
    Structure *s = type->record;
    if (!s) return false;
    if (!s->defaults_known) {
        s->defaults_known = true;
        for (const Member *m = s->fields; m && !s->has_defaults; m = m->next)
            s->has_defaults = m->initial || has_defaults(m->type.resolved);
    }
    return s->has_defaults;
}

/* The value of '{}' for this type, with every declared default filled in. */
static Expr *static_default(Parser *p, Type *type, unsigned depth)
{
    Expr *value = static_zero(p, type);
    if (!has_defaults(type)) return value;
    if (type->element) {
        Expr *item = static_default(p, type->element, depth);
        Expr **tail = &value->array.items;
        for (int64_t i = 0; i < type->length; ++i) {
            static_child(p, value, item);
            *tail = static_copy(p, item);
            tail = &(*tail)->next_argument;
        }
        return value;
    }
    Expr **tail = &value->construct.items;
    for (Member *m = type->record->fields; m; m = m->next) {
        if (!m->initial && !has_defaults(m->type.resolved)) continue;
        Expr *item = m->initial ? static_binding(p, m->initial, depth) : static_default(p, m->type.resolved, depth);
        static_child(p, value, item);
        *tail = static_copy(p, item);
        (*tail)->label = m->name;
        tail = &(*tail)->next_argument;
    }
    return value;
}

/* A scalar default is repeated at each use. A larger one gets private storage
   to copy from, so that its size does not multiply. */
static Expr *member_fill(Parser *p, Member *m, unsigned depth)
{
    if (m->fill) return m->fill;
    Expr *value = m->initial ? static_binding(p, m->initial, depth) : static_default(p, m->type.resolved, depth);
    if (value->kind == CONSTRUCT || value->kind == ARRAY_LITERAL || value->kind == STATIC_VARIANT ||
        value->kind == TABLE_REF || (value->kind == TEXT_LITERAL && value->type->element)) {
        Statement *storage = append_statement(p, &p->unit->program.static_backings);
        storage->name = (Token){.kind = TOK_NAME, .text = "default", .length = 7};
        storage->local_id = ++p->next_local_id;
        storage->static_value = storage->expr = value;
        storage->module_storage = true;
        Expr *ref = &allocate(p)->expr;
        *ref = (Expr){.kind = NAME_REF, .token = m->name, .type = value->type, .type_known = true, .binding = storage};
        value = ref;
    }
    return m->fill = value;
}

/* Supply the omitted fields that are not zero. */
static void fill_defaults(Parser *p, Expr *value, unsigned depth)
{
    Structure *s = value->type->record;
    Expr *first = value->construct.items;
    if (!s || !has_defaults(value->type) || (first && !first->label.text)) return;
    Expr **tail = &value->construct.items;
    while (*tail) tail = &(*tail)->next_argument;
    for (Member *m = s->fields; m; m = m->next) {
        if (!m->initial && !has_defaults(m->type.resolved)) continue;
        const Expr *item = value->construct.items;
        while (item && !same_name(item->label, m->name)) item = item->next_argument;
        if (item) continue;
        Expr *copy = *tail = static_copy(p, member_fill(p, m, depth));
        copy->label = m->name;
        copy->file = value->file;
        tail = &copy->next_argument;
    }
}

static Expr *static_as(Parser *, Expr *, Type *, StaticFrame *, unsigned);

static bool static_truth(Parser *p, Expr *value);

static void static_local(Parser *p, StaticFrame *frame, Token name, size_t id, Expr *value)
{
    Statement *slot = &allocate(p)->statement;
    slot->name = name;
    slot->local_id = id;
    slot->expr = value;
    slot->previous_binding = frame->values;
    frame->values = slot;
}

static Expr *static_body(Parser *p, Body body, StaticFrame *frame, unsigned depth)
{
    Expr *value = NULL;
    for (Statement *s = body.first; s && !frame->returned; s = s->next) {
        if (s->type_value) continue;
        if (s->loop) runtime_initializer(p);
        if (s->delayed) continue;
        if (s->expr->kind == ASSERT) {
            if (p->unit->program.testing &&
                !static_truth(p, static_expr(p, s->expr->operands.right, frame, depth)))
                fail(p, p->static_site, "assertion failed while evaluating this initializer");
            continue;
        }
        Type *to = s->name.text ? storage_type(s) : s->expr->expected;
        value = static_as(p, s->expr, to, frame, depth);
        if (s->name.text && !frame->returned)
            static_local(p, frame, s->name, s->local_id, value);
    }
    return frame->returned ? frame->returned : value;
}

/* A relocation refers to storage itself, even when its contents are mutable. */
static Expr *static_lvalue(Parser *p, Expr *e, StaticFrame *frame, unsigned depth)
{
    if (depth > MAX_DEPTH) runtime_initializer(p);
    if (e->kind == NAME_REF && e->binding && e->binding->module_storage) return static_copy(p, e);
    if (e->kind != FIELD && e->kind != INDEX) runtime_initializer(p);
    Expr *ref = static_copy(p, e);
    ref->operands.left = static_lvalue(p, e->operands.left, frame, depth + 1);
    if (e->kind == INDEX) {
        if (!e->operands.left->type->element) runtime_initializer(p);
        ref->operands.right = static_expr(p, e->operands.right, frame, depth + 1);
        int64_t i;
        if (known_integer(ref->operands.right, &i) && (i < 0 || i >= e->operands.left->type->length))
            fail(p, p->static_site, "array index out of bounds");
    }
    return ref;
}

static Expr *static_as(Parser *p, Expr *e, Type *to, StaticFrame *frame, unsigned depth)
{
    Type *target = e->injection ? e->injection : to;
    Expr *base = storage_base(e);
    bool decay = borrows_items(target) && e->type->element && base->kind == NAME_REF &&
                 base->binding && base->binding->module_storage;
    Expr *value = decay ? static_lvalue(p, e, frame, depth) : static_expr(p, e, frame, depth);
    if (frame->returned) return frame->returned;
    return static_convert(p, static_convert(p, value, target), to);
}

static bool static_truth(Parser *p, Expr *value)
{
    if (value->kind == ADDRESS_OF || value->kind == FUNCTION_REF || value->kind == STATIC_DECAY) return true;
    int64_t truth;
    if (known_truth(value, &truth)) return truth != 0;
    runtime_initializer(p);
}

static Expr *static_payload(Expr *value)
{
    return value->kind == STATIC_VARIANT ? value->operands.right : value;
}

static bool static_type_matches(Parser *p, Expr *value, Type *type)
{
    value = static_payload(value);
    if (type_pattern_covers(type, value->type)) return true;
    if (is_ordinal(value->type) && type_pattern_overlaps(type, value->type)) {
        int64_t key;
        if (!known_integer(value, &key)) runtime_initializer(p);
        return type_pattern_covers_key(type, key);
    }
    return false;
}

static bool static_label(Parser *p, Expr *value, Expr *label)
{
    if (label->kind == TYPE_PATTERN) return static_type_matches(p, value, label->type);
    if (value->kind == STATIC_VARIANT && value_tag(static_payload(value)->type) != value_tag(label->type))
        return false;
    Expr *member = static_payload(value);
    if (is_float(member->type)) {
        double actual, pattern;
        if (known_float(member, &actual) && known_float(label, &pattern)) return actual == pattern;
    }
    int order;
    if (known_integer_order(member, label, &order)) return order == 0;
    runtime_initializer(p);
}

static Expr *static_match(Parser *p, Expr *expr, StaticFrame *frame, unsigned depth)
{
    Match *match = expr->match;
    Expr *subject = static_expr(p, match->subject, frame, depth);
    for (MatchArm *arm = match->arms; arm; arm = arm->next) {
        Expr *label = arm->labels;
        while (label && !static_label(p, subject, label)) label = label->next_argument;
        if (arm->labels && !label) continue;
        if (arm->guard && !static_truth(p, static_expr(p, arm->guard, frame, depth))) continue;
        StaticFrame nested = *frame;
        if (arm->parameter) {
            Statement *param = arm->parameter;
            Type *to = param->type.resolved ? param->type.resolved : match->subject->type;
            static_local(p, &nested, param->name, param->local_id, static_convert(p, static_payload(subject), to));
        }
        Expr *value = static_body(p, arm->body, &nested, depth);
        frame->values = nested.values;
        static_body(p, match->cleanup, frame, depth);
        if (nested.returned) frame->returned = nested.returned;
        return frame->returned ? frame->returned : static_convert(p, value, expr->type);
    }
    runtime_initializer(p);
}

static Expr *static_expr(Parser *p, Expr *e, StaticFrame *frame, unsigned depth)
{
    if (frame->returned) return frame->returned;
    if (++depth > MAX_DEPTH || ++p->static_steps > STATIC_LIMIT)
        fail(p, p->static_site, "module initializer exceeds the static evaluation limit");
    Expr *v = static_copy(p, e);
    v->static_nodes = v->height = 0;
    switch (e->kind) {
    case FUNCTION_REF: {
        Expr **tail = &v->capture_values;
        for (Capture *c = e->function->captures; c; c = c->next) {
            Expr *value = static_expr(p, c->source, frame, depth);
            *tail = static_copy(p, value);
            static_child(p, v, value);
            tail = &(*tail)->next_argument;
        }
        *tail = NULL;
        return v;
    }
    case SIZE_OF: case ALIGN_OF: case LITERAL: case WIDE_INTEGER: case REAL_LITERAL:
    case TEXT_LITERAL: case ASSOCIATED: case TABLE_REF:
        return v;
    case HEADER_VALUE:
        /* Even a discarded argument evaluates the macro. Have the target
           validate every evaluated header value as a static initializer. */
        e->binding->static_value = v;
        return v;
    case FILL: {
        Statement *slot = e->operands.left->binding;
        Expr *value = static_as(p, e->operands.right, e->type, frame, depth);
        static_local(p, frame, slot->name, slot->local_id, value);
        for (Initialization *i = e->operands.ready; i; i = i->next) {
            Statement *s = i->target;
            Expr *init = static_as(p, s->expr, storage_type(s), frame, depth);
            static_local(p, frame, s->name, s->local_id, init);
        }
        return value;
    }
    case NAME_REF:
        if (e->unrefined)
            return static_convert(p, static_payload(static_expr(p, e->unrefined, frame, depth)), e->type);
        if (e->capture) {
            Expr *value = frame->capture_values;
            for (size_t i = 0; value && i < e->capture->index; ++i) value = value->next_argument;
            if (!value) runtime_initializer(p);
            return value;
        }
        if (e->binding && e->binding->module_storage)
            return static_binding(p, e->binding, depth);
        for (Statement *s = frame->values; s; s = s->previous_binding)
            if (e->binding ? s->local_id == e->binding->local_id :
                !s->local_id && same_name(s->name, e->token)) return s->expr;
        runtime_initializer(p);
    case ADDRESS_OF:
        v->operands.right = static_lvalue(p, e->operands.right, frame, depth);
        return v;
    case LOGICAL_NOT: case NUMERIC_CAST: case POINTER_CAST: case COMPARE:
    case ARITHMETIC: case BITWISE:
        if (e->operands.left) {
            v->operands.left = static_expr(p, e->operands.left, frame, depth);
            static_child(p, v, v->operands.left);
        }
        v->operands.right = static_expr(p, e->operands.right, frame, depth);
        static_child(p, v, v->operands.right);
        if (shift_operator(e->token) && *e->token.text == '<' && !unsigned_integer(e->type)) {
            int64_t n;
            if (!constant_integer(v->operands.right, &n) || n < 0 || n >= 64)
                runtime_initializer(p);
            v->c_constant = true;
        }
        if (fixed_integer_range(v->type) || v->type == &bool_type) {
            int64_t n;
            if (known_integer(v, &n)) {
                v->kind = LITERAL;
                v->value = n;
                v->static_nodes = v->height = 0;
                v->c_constant = true;
            }
        }
        return v;
    case ARRAY_LITERAL: case CONSTRUCT: {
        if (e->kind == CONSTRUCT) {
            fill_defaults(p, e, depth);
            v->construct.items = e->construct.items;
        }
        Expr **tail = e->kind == CONSTRUCT ? &v->construct.items : &v->array.items;
        Expr *items = *tail;
        *tail = NULL;
        for (Expr *arg = items; arg; arg = arg->next_argument) {
            Expr *value = static_as(p, arg, arg->expected, frame, depth);
            static_child(p, v, value);
            *tail = static_copy(p, value);
            (*tail)->label = arg->label;
            tail = &(*tail)->next_argument;
        }
        return v;
    }
    case FIELD: {
        Expr *record = static_expr(p, e->operands.left, frame, depth);
        if (record->kind != CONSTRUCT) runtime_initializer(p);
        Member *field = record->type->record->fields;
        for (Expr *arg = record->construct.items; arg; arg = arg->next_argument) {
            if (arg->label.text) field = find_member(record->type->record->fields, arg->label);
            if (field == e->operands.field || same_name(field->name, e->token)) return arg;
            field = field->next;
        }
        return static_zero(p, e->type);
    }
    case INDEX: {
        Expr *array = static_expr(p, e->operands.left, frame, depth);
        Expr *index = static_expr(p, e->operands.right, frame, depth);
        if (array->kind == STATIC_DECAY) array = static_expr(p, array->operands.right, frame, depth);
        int64_t i;
        if (!known_integer(index, &i)) runtime_initializer(p);
        const Expr *base = e->operands.left;
        if (base->kind == FIELD && base->operands.left->type->slice) {
            Expr *slice = static_expr(p, base->operands.left, frame, depth);
            if (slice->kind != CONSTRUCT) runtime_initializer(p);
            const Expr *items = slice->construct.items;
            if (i < 0 || i >= (items ? items->next_argument->value : 0))
                fail(p, p->static_site, "slice index out of bounds");
            array = static_items(array, &i);
            if (array->kind == STATIC_DECAY) array = static_expr(p, array->operands.right, frame, depth);
        }
        if (array->kind == TABLE_REF) {
            size_t slot;
            if (!range_slot(array->range, i, &slot)) fail(p, p->static_site, "enum index out of bounds");
            RangeEntry *entry = array->range->entries;
            while (slot--) entry = entry->next;
            Expr *member = static_copy(p, entry->value);
            if (member->type == &text_type) {
                member->kind = ASSOCIATED;
                member->entry = entry;
            }
            return static_convert(p, member, e->type);
        }
        if (array->kind != ARRAY_LITERAL || i < 0 || i >= array->type->length) runtime_initializer(p);
        Expr *item = array->array.items;
        while (i-- && item) item = item->next_argument;
        return item ? item : static_zero(p, e->type);
    }
    case SLICE: {
        Expr *items = static_as(p, e->operands.left, e->operands.left->expected, frame, depth);
        int64_t start, stop;
        if (!known_integer(static_expr(p, e->operands.right, frame, depth), &start) ||
            !known_integer(static_expr(p, e->operands.stop, frame, depth), &stop) || start > stop)
            runtime_initializer(p);
        const Expr *source = e->operands.left;
        int64_t count = source->type->element ? source->type->length : INT64_MAX;
        if (e->through_slice) {
            const Expr *slice = static_expr(p, source->operands.left, frame, depth);
            if (slice->kind != CONSTRUCT) runtime_initializer(p);
            count = slice->construct.items ? slice->construct.items->next_argument->value : 0;
        }
        if ((count != INT64_MAX && start < 0) || stop > count)
            fail(p, p->static_site, "slice bounds are outside the array");
        return static_slice(p, e->type, items, start, stop - start);
    }
    case CONDITIONAL: {
        Conditional *branch = e->branch;
        static_body(p, branch->binding, frame, depth);
        Expr *test = static_expr(p, branch->condition, frame, depth);
        bool truth = static_truth(p, test);
        if (e->token.kind == TOK_OR) truth = !truth;
        if (!truth && retains_condition(e)) return static_convert(p, test, e->type);
        Expr *value = static_body(p, truth ? branch->yes : branch->no, frame, depth);
        if (frame->returned) return value;
        return value ? static_convert(p, value, e->type) : static_zero(p, e->type);
    }
    case MATCH:
        return static_match(p, e, frame, depth);
    case TYPE_TEST:
        v->kind = LITERAL;
        v->value = static_type_matches(p, static_expr(p, e->operands.left, frame, depth), e->operands.right->type);
        return v;
    case RETURN:
        v = static_as(p, e->returned.value, e->returned.value->expected, frame, depth);
        frame->returned = v;
        return v;
    case RESULT_BLOCK: {
        StaticFrame nested = *frame;
        return static_convert(p, static_body(p, e->result_block->body, &nested, depth), e->type);
    }
    case CALL: {
        Function *f = e->call.target;
        StaticFrame call = {0};
        if (!f || f->captures) {
            Expr *callee = static_expr(p, e->call.callee, frame, depth);
            if (callee->kind != FUNCTION_REF) runtime_initializer(p);
            if (!f) f = callee->function;
            call.capture_values = callee->capture_values;
        }
        if (f->interface_decl)
            fail(p, e->token, "a module initializer needs a function body unavailable in the imported interface");
        if (is_external(f) || e->call.handlers) runtime_initializer(p);
        f->used_in_initializer = true;
        Member *parameter = f->parameters;
        for (Expr *arg = e->call.arguments; arg; arg = arg->next_argument) {
            Expr *value = static_as(p, arg, parameter->type.resolved, frame, depth);
            static_local(p, &call, parameter->name, 0, value);
            parameter = parameter->next;
        }
        Expr *value = static_body(p, f->body, &call, depth);
        if (f->result.resolved == &void_type) return static_zero(p, &void_type);
        return static_convert(p, value, f->result.resolved);
    }
    default:
        runtime_initializer(p);
    }
}

static Expr *static_binding(Parser *p, Statement *s, unsigned depth)
{
    if (s->static_value) return s->static_value;
    if (s->reducing) fail(p, p->static_site, "cyclic module initializer");
    s->reducing = true;
    SourceFile *outer = p->file;
    Token site = p->static_site;
    p->file = s->expr->file;
    p->static_site = s->name;
    if (!depth) p->static_steps = 0;
    StaticFrame frame = {0};
    s->static_value = static_as(p, s->expr, storage_type(s), &frame, depth);
    p->file = outer;
    p->static_site = site;
    s->reducing = false;
    return s->static_value;
}

/* Deferred argument resolution can discover a free name. Finish a literal's
   pending inputs before committing to its function-pointer or closure layout. */
static void finish_inputs(Parser *p, PendingInput *stop)
{
    SourceFile *file = p->file;
    FailureScope *failures = p->failures;
    bool init = p->init, unevaluated = p->unevaluated;
    while (p->pending_inputs != stop) {
        PendingInput *input = p->pending_inputs;
        p->pending_inputs = input->next;
        p->init = input->init;
        p->failures = input->failures;
        Expr *e = input->operation;
        p->unevaluated = e->unevaluated;
        infer_type(p, e->type_source);
        p->file = e->file;
        if (e->kind == CALL && e->call.target) {
            resolve_handlers(p, input->scope, e, e->type_source->type);
        } else if (e->kind == CALL) {
            Type *signature = checked_callable(p, e->call.callee);
            if (e->call.handlers) resolve_handlers(p, input->scope, e, signature->call_result);
            p->failures = e->call.failure_scope;
            bind_indirect_inputs(p, input->scope, e, signature);
            if (e->call.target && e->type_source) {
                infer_type(p, e->type_source);
                e->type = e->type_source->type;
            }
        } else {
            resolve(p, input->scope, e->operands.right, assignment_context(p, e));
        }
    }
    p->file = file;
    p->failures = failures;
    p->init = init;
    p->unevaluated = unevaluated;
}

static void check_escaping_failures(Parser *p)
{
    for (SourceFile *file = p->unit->program.files; file; file = file->next) {
        for (Expr *e = file->checks; e; e = e->next_check) {
            if (e->kind == RAISE) {
                infer_type(p, e->raised.payload);
                p->file = file;
                Type *type = e->raised.payload->type;
                if (!structure_type(type)) fail(p, e->token, "exception requires a structure payload");
                if (!e->unevaluated) {
                    record_failure(p, e->raised.scope, type, e->token.kind == TOK_PANIC, e->token);
                    register_exception(p, type);
                }
            } else if (e->kind == CALL && e->call.failure_suffix && !e->unevaluated) {
                FailureSpec *errors;
                if (e->call.target) {
                    errors = e->call.target->errors;
                } else {
                    infer_type(p, e->call.callee);
                    p->file = file;
                    errors = checked_callable(p, e->call.callee)->errors;
                }
                p->file = file;
                for (FailureSpec *m = errors; m; m = m->next)
                    propagate_call_failure(p, e, m);
            }
        }
    }
}

/* Check each exposed type once, including callbacks inside recursive records. */
static void queue_c_type(Parser *p, Alternative **pending, Type *type)
{
    while (type && (type->pointee || type->element))
        type = type->pointee ? type->pointee : type->element;
    if (!type || type->checked_c_abi || !(type->call_result || type->record || type->alternatives))
        return;
    type->checked_c_abi = true;
    add_alternative(p, pending, type);
}

static void check_c_callbacks(Parser *p, Type *root, Token where)
{
    Alternative *pending = NULL;
    queue_c_type(p, &pending, root);
    while (pending) {
        Type *t = pending->type;
        pending = pending->next;
        if (t->errors) fail(p, where, "C callbacks cannot propagate At exceptions");
        queue_c_type(p, &pending, t->call_result);
        for (Member *m = t->record ? t->record->fields : t->parameters; m; m = m->next)
            queue_c_type(p, &pending, m->type.resolved);
        for (Alternative *a = t->alternatives; a; a = a->next)
            queue_c_type(p, &pending, a->type);
    }
}

/* Follow only expressions which can supply the successful function result.
   Assignments in conditions, arguments, cleanup or earlier statements keep
   their ordinary expression semantics. */
static void check_result_expression(Parser *p, Expr *value)
{
    if (!value) return;
    if (value->kind == ASSIGN || value->kind == FILL)
        fail(p, value->token, "an assignment cannot supply a function result; return the stored value separately");
    if (value->kind == RESULT_BLOCK) {
        TypeSources sources = type_sources(value);
        for (Expr *source; (source = next_source(&sources)); )
            check_result_expression(p, source);
    } else if (value->kind == CONDITIONAL) {
        check_result_expression(p, body_result(&value->branch->yes));
        check_result_expression(p, alternative_value(value));
    } else {
        Match *arms = result_arms(value);
        for (MatchArm *arm = arms ? arms->arms : NULL; arm; arm = arm->next)
            check_result_expression(p, body_result(&arm->body));
    }
}

/* A C declaration gives no upper bound on how long it can retain a callback.
   Reserve a fresh slot for every possible registration over the program's life. */
static size_t loop_iterations(const Loop *loop)
{
    const ForLoop *it = loop->iteration;
    if (!it) return SIZE_MAX;
    if (!it->stop) {
        Type *source = it->variable.expr->operands.left->type;
        if (source->table) return source->table->count;
        if (source->element && (uint64_t)source->length < SIZE_MAX) return (size_t)source->length;
        return SIZE_MAX;
    }
    int64_t start, stop, step;
    if (!known_integer(it->variable.expr, &start) || !known_integer(it->stop, &stop) ||
        !known_integer(it->step, &step) || !step) return SIZE_MAX;
    if (step > 0 ? start >= stop : start <= stop) return 0;
    uint64_t distance = step > 0 ? (uint64_t)stop - start : (uint64_t)start - stop;
    uint64_t stride = step > 0 ? (uint64_t)step : 0 - (uint64_t)step;
    uint64_t count = 1 + (distance - 1) / stride;
    return count < SIZE_MAX ? (size_t)count : SIZE_MAX;
}

/* Follow the structured control flow once the names, callable bodies and loop
   bounds are known. Only functions containing placeholders need this pass.
   At a join, paths that continue must agree on each live slot. Otherwise a
   later fill would either bind twice or leave one path uninitialized. */
typedef struct {
    InitState *locals;
    InitState *return_boundary;
    InitState *loop_boundary; /* Outer locals of the innermost loop. */
    struct LoopExits *exits;
    unsigned depth;
} InitFlow;

/* The state of the outer locals on every path that jumps out of a loop body. */
typedef struct LoopExits {
    InitFlow merged;
    bool live;
    const char *message;
} LoopExits;

static InitState *init_state(InitFlow flow, const Statement *binding)
{
    for (InitState *s = flow.locals; s; s = s->next)
        if (s->binding == binding) return s;
    return NULL;
}

static void track_init(Parser *p, InitFlow *flow, Statement *binding)
{
    InitState *s = &allocate(p)->init_state;
    *s = (InitState){.binding = binding, .pending = true, .next = flow->locals};
    flow->locals = s;
}

static void require_initialized(Parser *p, InitState *s, InitState *stop)
{
    for (; s != stop; s = s->next)
        if (s->pending)
            fail(p, s->binding->name, "deferred initializer must resolve before leaving its scope");
}

static InitFlow fork_init(Parser *p, InitFlow flow)
{
    /* Fully initialized outer slots cannot change again. */
    InitState *pending = flow.locals;
    while (pending && !pending->pending) pending = pending->next;
    if (!pending) return flow;
    InitState **tail = &flow.locals;
    for (InitState *s = flow.locals; s; s = s->next) {
        InitState *copy = &allocate(p)->init_state;
        *copy = *s;
        if (flow.return_boundary == s) flow.return_boundary = copy;
        if (flow.loop_boundary == s) flow.loop_boundary = copy;
        *tail = copy;
        tail = &copy->next;
    }
    return flow;
}

static void join_init(Parser *p, InitFlow dest, InitFlow branch, bool compare, const char *message)
{
    InitState *src = branch.locals;
    for (InitState *s = dest.locals; s; s = s->next, src = src->next) {
        if (compare && s->pending != src->pending)
            fail(p, s->binding->name, message);
        s->pending = src->pending;
    }
}

static bool waiting_for_input(InitFlow flow, Statement *s)
{
    for (Placeholder *i = s->inputs; i; i = i->next)
        if (init_state(flow, i->slot)->pending) return true;
    return false;
}

static bool init_body(Parser *p, InitFlow flow, Body body);
static bool init_expr(Parser *p, InitFlow flow, Expr *e);

static bool init_fill(Parser *p, InitFlow flow, Expr *e)
{
    if (!init_expr(p, flow, e->operands.right)) return false;
    Expr *target = e->operands.left;
    InitState *slot = init_state(flow, target->binding);
    if (!slot || !slot->pending)
        fail(p, target->token, "placeholder already bound on this path");
    slot->pending = false;

    /* The scope list is newest first. Prepending restores declaration order. */
    Initialization *ready = NULL;
    for (InitState *s = flow.locals; s; s = s->next) {
        if (!s->pending || s->scheduled || !s->binding->inputs) continue;
        Placeholder *input = s->binding->inputs;
        while (input && input->slot != slot->binding) input = input->next;
        if (!input || waiting_for_input(flow, s->binding)) continue;
        s->scheduled = true;
        Initialization *item = &allocate(p)->initialization;
        *item = (Initialization){s->binding, ready};
        ready = item;
    }
    e->operands.ready = ready;
    for (; ready; ready = ready->next) {
        if (flow.depth >= MAX_DEPTH)
            fail(p, target->token, "deferred initialization is too deeply nested");
        InitFlow nested = flow;
        ++nested.depth;
        if (!init_expr(p, nested, ready->target->expr)) return false;
        init_state(flow, ready->target)->pending = false;
    }
    return true;
}

static const char branch_binding_error[] = "placeholder must be bound consistently on every branch";

static bool init_arms(Parser *p, InitFlow flow, Match *match, bool success_path)
{
    InitFlow merged = fork_init(p, flow);
    bool live = success_path;
    for (MatchArm *arm = match->arms; arm; arm = arm->next) {
        InitFlow path = fork_init(p, flow);
        if (init_expr(p, path, arm->guard) && init_body(p, path, arm->body)) {
            join_init(p, merged, path, live, branch_binding_error);
            live = true;
        }
    }
    if (live) join_init(p, flow, merged, false, NULL);
    return init_body(p, flow, match->cleanup) && live;
}

static bool init_expr(Parser *p, InitFlow flow, Expr *e)
{
    if (!e || e->unevaluated) return true;
    switch (e->kind) {
    case NAME_REF: {
        Statement *s = e->binding;
        if (s && (s->inputs || s->placeholder)) {
            InitState *state = init_state(flow, s);
            if (state && state->pending)
                fail(p, e->token, s->placeholder ? "placeholder used before binding" :
                                                  "use of a deferred value before initialization");
        }
        break;
    }
    case FUNCTION_REF:
        for (Capture *c = e->function->captures; c; c = c->next)
            if (!init_expr(p, flow, c->source)) return false;
        break;
    case FILL:
        return init_fill(p, flow, e);
    case RESULT_BLOCK:
        flow.return_boundary = flow.locals;
        init_body(p, flow, e->result_block->body);
        break;
    case RETURN: case RAISE:
        init_expr(p, flow, e->kind == RETURN ? e->returned.value : e->raised.payload);
        require_initialized(p, flow.locals, e->kind == RETURN ? flow.return_boundary : NULL);
        return false;
    case JUMP:
        require_initialized(p, flow.locals, flow.loop_boundary);
        join_init(p, flow.exits->merged, (InitFlow){.locals = flow.loop_boundary},
                  flow.exits->live, flow.exits->message);
        flow.exits->live = true;
        return false;
    case CONDITIONAL: {
        Conditional *b = e->branch;
        if (!init_body(p, flow, b->binding) || !init_expr(p, flow, b->condition)) return false;
        InitFlow yes = fork_init(p, flow);
        bool then_live = init_body(p, yes, b->yes);
        bool else_live = init_body(p, flow, b->no);
        if (then_live) join_init(p, flow, yes, else_live, branch_binding_error);
        return then_live || else_live;
    }
    case MATCH:
        return init_expr(p, flow, e->match->subject) && init_arms(p, flow, e->match, false);
    case CALL:
        if ((!e->call.target || e->call.target->captures) && !init_expr(p, flow, e->call.callee))
            return false;
        if (e->call.spread_source) {
            if (!init_expr(p, flow, e->call.spread_source)) return false;
        } else {
            for (Expr *arg = e->call.arguments; arg; arg = arg->next_argument)
                if (!init_expr(p, flow, arg)) return false;
        }
        return !e->call.handlers || init_arms(p, flow, e->call.handlers, true);
    case CONSTRUCT: case ARRAY_LITERAL:
        for (Expr *arg = e->kind == CONSTRUCT ? e->construct.items : e->array.items;
             arg; arg = arg->next_argument)
            if (!init_expr(p, flow, arg)) return false;
        break;
    case REALLOCATE:
        return init_expr(p, flow, e->memory.operand) && init_expr(p, flow, e->memory.count);
    case FIELD: case TYPE_TEST: case ITER_ELEMENT: case ITER_VALUE:
        return init_expr(p, flow, e->operands.left);
    case NUMERIC_CAST: case POINTER_CAST: case LOGICAL_NOT: case ADDRESS_OF: case DEREFERENCE: case ASSERT:
        return init_expr(p, flow, e->operands.right);
    case SLICE:
        return init_expr(p, flow, e->operands.left) && init_expr(p, flow, e->operands.right) &&
               init_expr(p, flow, e->operands.stop);
    case INDEX: case ARITHMETIC: case BITWISE: case COMPARE: case ASSIGN:
        return init_expr(p, flow, e->operands.left) && init_expr(p, flow, e->operands.right);
    default:
        break;
    }
    return true;
}

static const char loop_binding_error[] = "binding an outer placeholder requires exactly one loop iteration";

static bool init_loop(Parser *p, InitFlow flow, Loop *loop)
{
    bool jumps = loop->breaks || loop->first_continue.text;
    LoopExits exits = {.merged = flow, .live = true, .message = loop_binding_error};
    if (loop->fields) {
        if (!init_body(p, flow, loop->fields->storage)) return false;
        for (FieldBody *field = loop->fields->bodies; field; field = field->next) {
            if (!jumps) {
                if (!init_body(p, flow, field->body)) return false;
                continue;
            }
            /* A jump can skip some of the copies, so none may bind outer names. */
            InitFlow path = fork_init(p, flow);
            path.exits = &exits;
            path.loop_boundary = path.locals;
            if (init_body(p, path, field->body)) join_init(p, flow, path, true, loop_binding_error);
        }
        return true;
    }
    ForLoop *it = loop->iteration;
    if (it && (!init_expr(p, flow, it->variable.expr) || !init_expr(p, flow, it->stop) ||
               !init_expr(p, flow, it->step))) return false;
    int64_t again;
    if ((it && loop_iterations(loop) == 1) ||
        (loop->keyword.kind == TOK_DO && known_truth(body_result(&loop->body), &again) && !again)) {
        if (!jumps) return init_body(p, flow, loop->body);
        exits = (LoopExits){.merged = fork_init(p, flow), .message = branch_binding_error};
        InitFlow path = fork_init(p, flow);
        path.exits = &exits;
        path.loop_boundary = path.locals;
        if (init_body(p, path, loop->body)) {
            join_init(p, exits.merged, path, exits.live, branch_binding_error);
            exits.live = true;
        }
        if (exits.live) join_init(p, flow, exits.merged, false, NULL);
        return exits.live;
    }
    InitFlow path = fork_init(p, flow);
    path.exits = &exits;
    path.loop_boundary = path.locals;
    if (init_expr(p, path, loop->precondition) && init_body(p, path, loop->body))
        join_init(p, flow, path, true, loop_binding_error);
    return true;
}

static bool init_body(Parser *p, InitFlow flow, Body body)
{
    InitState *outer = flow.locals;
    for (Statement *s = body.first; s; s = s->next) {
        if (s->type_value) continue;
        if (s->loop) {
            if (!init_loop(p, flow, s->loop)) return false;
            continue;
        }
        if (s->inputs) {
            for (Placeholder *i = s->inputs; i; i = i->next)
                if (i->declares) track_init(p, &flow, i->slot);
            if (waiting_for_input(flow, s)) {
                s->delayed = true;
                track_init(p, &flow, s);
                continue;
            }
        }
        if (!init_expr(p, flow, s->expr)) return false;
    }
    require_initialized(p, flow.locals, outer);
    return true;
}

static _Noreturn void unbounded_registration(Parser *p, const Expr *site)
{
    p->file = site->file;
    fail(p, site->token, "cannot bound registrations of this capturing C callback; use a callback with a context pointer");
}

static size_t invocation_bound(Parser *p, const Expr *call, unsigned depth);

static size_t call_bound(Parser *p, const Expr *call, unsigned depth)
{
    size_t bound = 1;
    for (Loop *loop = call->call.loop; loop; loop = loop->outer) {
        size_t count = loop_iterations(loop);
        if (!count) return 0;
        bound = bound > SIZE_MAX / count ? SIZE_MAX : bound * count;
    }
    size_t calls = invocation_bound(p, call, depth);
    /* A program can prove a path is never entered. A library cannot, since a
       later caller may still reach it. */
    if (!calls && !p->unit->program.library) return 0;
    if (bound == SIZE_MAX || calls > (SIZE_MAX - 1) / bound)
        unbounded_registration(p, call);
    return calls * bound;
}

/* Walking back to the entry also identifies the bodies needed in an
   interface. A library has no entry, so its callers supply the count later. */
static size_t invocation_bound(Parser *p, const Expr *call, unsigned depth)
{
    Function *f = call->call.owner;
    if (!f) return 1; /* Program entry. */
    if (f->registers_callback) return f->invocations;
    if (f->unbounded_entry) unbounded_registration(p, f->unbounded_entry);
    if (f->counting || depth >= MAX_DEPTH) unbounded_registration(p, call);
    f->counting = true;
    f->deferred = p->unit->program.separate;
    size_t total = 0;
    for (Expr *caller = f->callers; caller; caller = caller->call.next_caller) {
        size_t count = call_bound(p, caller, depth + 1);
        /* A call inside a zero-trip loop still needs a definition in C. */
        if (!caller->call.owner || !caller->call.owner->deferred) f->deferred = false;
        if (count >= SIZE_MAX - total) unbounded_registration(p, caller);
        total += count;
    }
    f->counting = false;
    f->registers_callback = true;
    return f->invocations = total;
}

static void size_native_callbacks(Parser *p)
{
    Program *program = &p->unit->program;
    if (!program->native_callbacks) return;
    for (SourceFile *file = program->files; file; file = file->next) {
        for (Expr *e = file->checks; e; e = e->next_check) {
            if (e->kind != CALL || e->unevaluated) continue;
            Function *f = e->call.target;
            if (!f) f = known_receiver(e->call.callee);
            if (!f || is_external(f)) continue;
            e->call.next_caller = f->callers;
            f->callers = e;
        }
    }
    /* A captured implementation can serve several registrations and ordinary
       At calls. Only emit it if at least one of those uses needs it here. */
    for (NativeCallback *cb = program->native_callbacks; cb; cb = cb->next) {
        Function *impl = cb->argument->type->closure;
        impl->deferred = program->separate && !impl->callers;
    }
    size_t total = 0;
    for (NativeCallback *cb = program->native_callbacks; cb; cb = cb->next) {
        p->file = cb->call->file;
        cb->slots = call_bound(p, cb->call, 0);
        check_pointer_escape(p, cb->argument, NATIVE_CALLBACK, 0);
        if (cb->call->call.owner && cb->call->call.owner->deferred) continue;
        cb->argument->type->closure->deferred = false;
        /* Even unreachable code needs a valid function pointer in generated C. */
        if (!cb->slots) cb->slots = 1;
        if (cb->slots > STATIC_LIMIT - total)
            fail(p, cb->argument->token, "static C callback wrappers exceed the compiler's code generation limit");
        total += cb->slots;
    }
}

static bool check_files(Parser *p) {
    if (setjmp(p->failed))
        return false;
    Program *program = &p->unit->program;
    AT_TIMER(timer);
    bool has_initializers = false;
    /* Parsing an import appends a previously unseen file to this work list. */
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        const char *text = file->text ? file->text : "";
        p->lexer = (Lexer){text, text, 1};
        parse_file(p);
        if (file->bindings.first) has_initializers = true;
    }
    AT_PHASE(timer, "parse and load imports");
    if (program->testing && !program->files->tests) {
        fprintf(stderr, ATC "no tests in %s\n", program->files->path);
        return false;
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        if (file->path_imports) {
            expand_wildcards(p);
            if (file == program->files) {
                for (Statement *s = program->entry.first; s; s = s->next) {
                    if (s->name.text && find_import(file, s->name))
                        fail(p, s->name, "entry binding conflicts with an import");
                }
            }
        }
        for (TypeAlias *a = file->aliases; a; a = a->next)
            check_package_name(p, a->name);
        for (Function *f = file->functions; f && f->name.kind == TOK_NAME; f = f->next)
            check_package_name(p, f->name);
        for (Structure *s = file->structures; s; s = s->next)
            check_package_name(p, s->type.name);
        for (Statement *s = file->bindings.first; s; s = s->next)
            check_package_name(p, s->name);
        for (Import *i = file->imports; i; i = i->next)
            check_package_name(p, i->name);
    }
    for (SourceFile *file = program->files; file; file = file->next)
        for (Import *import = file->imports; import; import = import->next)
            resolve_import(p, import);
    for (SourceFile *file = program->files; file; file = file->next)
        for (TypeAlias *a = file->aliases; a; a = a->next)
            resolve_alias(p, a);
    resolve_type_names(p);
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        for (Statement *s = file->bindings.first; s; s = s->next)
            resolve_storage_type(p, &s->type);
        for (Statement *s = file->header_values.first; s; s = s->next) {
            check_package_name(p, s->name);
            resolve_storage_type(p, &s->type);
        }
        for (Structure *s = file->structures; s; s = s->next) {
            for (Member *m = s->fields; m; m = m->next) {
                resolve_storage_type(p, &m->type);
                if (!m->dimensions)
                    check_writable_type(p, &m->type, m->writable);
            }
        }
        for (Function *f = file->functions; f; f = f->next)
            if (f->name.kind == TOK_NAME) resolve_signature(p, f);
    }
    AT_PHASE(timer, "resolve imports and declarations");
    if (has_initializers) order_module_declarations(p);
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        p->file = file;
        resolve_body(p, &file->bindings, (Scope){0}, NULL, false);
    }
    for (SourceFile *file = program->files; file; file = file->next)
        for (Structure *s = file->structures; s; s = s->next)
            for (Member *m = s->fields; m; m = m->next) {
                if (!m->initial) continue;
                p->file = file;
                m->initial->type = m->type;
                m->initial->type.resolved = field_type(p, s, m);
                resolve_body(p, &(Body){.first = m->initial, .last = m->initial}, (Scope){0}, NULL, false);
            }
    p->init = false;
    Type **tail = &program->layouts;
    for (SourceFile *file = program->files; file; file = file->next)
        for (Structure *s = file->structures; s; s = s->next)
            tail = resolve_layout(p, &s->type, s->type.name, tail);
    AT_PHASE(timer, "module initializers and declared layouts");
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        /* Header declarations have their actual function and field ABI verified
           by the native compiler. Unchecked linker declarations cannot carry
           At exception pointers, including through nested callback types. */
        for (Function *f = file->functions; f; f = f->next) {
            if (!is_external(f) || f->interface_decl) continue;
            static const char message[] = "a C function cannot use a slice; pass the pointer and count separately";
            if (f->result.resolved->slice) fail(p, f->result.name, message);
            for (Member *m = f->parameters; m; m = m->next)
                if (m->type.resolved->slice) fail(p, m->type.name, message);
        }
        if (!has_header(file)) {
            for (Function *f = file->functions; f; f = f->next) {
                if (!is_external(f) || f->interface_decl) continue;
                check_c_callbacks(p, f->result.resolved, f->result.name);
                for (Member *m = f->parameters; m; m = m->next)
                    check_c_callbacks(p, m->type.resolved, m->type.name);
            }
        }
        for (Function *f = file->functions; f && f->name.kind == TOK_NAME; f = f->next)
            if (!is_external(f) && !f->generic && !f->instance_id)
                bind_function_body(p, f);
        p->init = false;
        if (file == program->files && !program->library)
            program->runtime_exit_check = resolve_body(p, &program->entry, (Scope){0}, &i64_type, true);
        if (file == program->files && program->testing)
            for (Test *t = file->tests; t; t = t->next)
                resolve_body(p, &t->body, (Scope){0}, NULL, false);
    }
    finish_inputs(p, NULL);
    for (SourceFile *file = program->files; file; file = file->next) {
        for (Expr *call = file->checks; call; call = call->next_check) {
            if (call->kind != CALL || call->call.spread.kind) continue;
            Function *f = native_receiver(call);
            if (!f) continue;
            Member *param = f->parameters;
            for (Expr *arg = call->call.arguments; arg && param; arg = arg->next_argument, param = param->next) {
                p->file = file;
                native_callback_argument(p, call, arg, param);
            }
        }
    }
    AT_PHASE(timer, "resolve bodies and specialize");
    p->unevaluated = false;
    check_escaping_failures(p);
    AT_PHASE(timer, "check exception contracts");
    for (UnusedLocal *entry = p->unused_locals; entry; entry = entry->next)
        if (!entry->binding->used)
            source_warning(entry->file->path, entry->binding->name, entry->message);
    for (SourceFile *file = program->files; file; file = file->next) {
        if (!program->testing || file != program->files) mark_test_imports(file);
        for (Import *i = file->imports; i; i = i->next)
            if (!i->used && !file->package_root && !file->interface_file)
                source_warning(file->path, i->name, "unused import");
        for (Expr *e = file->checks; e; e = e->next_check) {
            infer_type(p, e);
            p->file = file;
            if (e->kind == REALLOCATE && e->memory.count && !integer_type(e->memory.count->type) &&
                !is_ordinal(e->memory.count->type))
                fail(p, e->memory.count->token, "allocation count must be an integer");
            if ((e->kind == RESULT_BLOCK && e->type != &void_type) ||
                (infers_branch_type(e) && e->type->alternatives)) {
                TypeSources sources = type_sources(e);
                for (Expr *source; (source = next_source(&sources)); )
                    check_value_type(p, source, e->type);
            }
            if (e->kind == CALL && e->type == &void_type && !e->discarded)
                fail(p, e->token, "a Void call does not produce a value");
            if (e->kind == POINTER_CAST && e->type->pointee != &void_type) {
                Expr *arg = e->operands.right;
                if (!arg->type->pointee || (arg->type->pointee != &void_type && arg->type->pointee != e->type->pointee))
                    fail(p, arg->token, "pointer cast requires a void pointer or a pointer to the same object type");
                if (e->type->pointer_access == WRITE_POINTER && arg->type->pointer_access != WRITE_POINTER)
                    fail(p, arg->token, "writable pointer requires writable storage");
            }
            if (e->truth_test) check_condition(p, e);
            if (e->loop_source && e->expected && e->type->slice)
                check_type(p, e->token, e->expected, e->type->slice);
            else if (e->expected)
                check_value_type(p, e, e->expected);
            if (e->kind == NUMERIC_CAST) {
                Expr *arg = e->operands.right;
                if (arg->type == &rune_type) {
                    if (!integer_type(e->type)) fail(p, e->token, "a Rune can be cast to an integer type");
                } else if (!integer_type(arg->type) && !is_float(arg->type) && !is_ordinal(arg->type))
                    fail(p, arg->token, "numeric cast requires an integer, ordinal, or floating-point operand");
                double x;
                if (integer_type(e->type) && known_float(arg, &x)) {
                    uint64_t magnitude;
                    int shift = float_integer_magnitude(x, &magnitude);
                    const IntegerRange *r = fixed_integer_range(e->type);
                    if (shift < 0 || (r && (shift || magnitude > (x < 0 ? 0 - (uint64_t)r->min : r->max)))) {
                        char message[96];
                        snprintf(message, sizeof message, "float-to-integer cast outside %s range", e->type->name.text);
                        fail(p, e->token, message);
                    }
                }
            }
            if (e->kind == COMPARE) {
                Expr *left = e->operands.left, *right = e->operands.right;
                Type *common = is_equality(e->token.kind) || (left->type == &rune_type && right->type == &rune_type)
                    ? common_scalar_type(p, e->token, left, right)
                    : numeric_type(p, left, right);
                e->i64_operands = common == &i64_type;
            }
            if (e->kind == CALL && e->call.spread.kind)
                check_spread(p, e);
            if (e->kind == CALL) check_c_variadic(p, e);
            if (e->kind == CONSTRUCT)
                check_omitted_fields(p, e);
            if (e->kind == NAME_REF && e->unrefined) {
                infer_type(p, e->unrefined);
                p->file = file;
                record_conversion(p, e->unrefined->type, e->type);
            }
            if (e->kind == ADDRESS_OF) {
                Expr *target = e->operands.right;
                if (target->kind == NAME_REF && target->unrefined && target->type->alternatives &&
                    target->unrefined->type != target->type)
                    fail(p, e->token, "bind the narrowed variant to a local before taking its address");
            }
            if (e->kind == MATCH)
                check_match(p, e);
            if (e->kind == TYPE_TEST && !accepts_subject_pattern(e->operands.left->type, e->operands.right))
                fail(p, e->operands.right->token, "type test cannot match the subject's type");
            if (e->kind == ASSIGN) {
                if (structure_type(e->type) || e->type->element)
                    fail(p, e->token, "assignment requires a scalar target");
                if (is_ordinal(e->type))
                    fail(p, e->token, "ordinals are read-only");
                if (!e->operands.left->writable)
                    fail(p, e->operands.left->token, "assignment requires writable storage");
                if (e->token.kind == TOK_COMPOUND_ASSIGN) {
                    if (e->type->alternatives)
                        fail(p, e->token, "compound assignment requires a numeric or pointer target");
                    if (bitwise_assignment(e->token) || shift_operator(e->token)) {
                        require_bitwise_integer(p, e->operands.right);
                        if (shift_operator(e->token))
                            check_shift_count(p, e->operands.left, e->operands.right);
                    } else if (native_info(e->type)) {
                        if (is_float(e->type) && *e->token.text == '%')
                            fail(p, e->token, "remainder requires integers");
                    } else if (!e->type->pointee)
                        check_type(p, e->token, e->type, &i64_type);
                    else if (opaque_type(e->type->pointee))
                        fail(p, e->token, "pointer arithmetic requires a known element size");
                    else if (*e->token.text != '+' && *e->token.text != '-')
                        fail(p, e->token, "pointer compound assignment requires '+=' or '-='");
                } else if (!e->operands.right->expected)
                    check_type(p, e->operands.right->token, e->type, e->operands.right->type);
            }
            /* Items without a context were inferred, even if the array has since gained one. */
            if (e->kind == ARRAY_LITERAL && (!e->expected || e->expected->alternatives || !e->array.items->expected)) {
                Type *element = e->type->element;
                for (Expr *item = e->array.items; item; item = item->next_argument) {
                    if (element->element && item->type->element && element->length != item->type->length)
                        fail(p, item->token, "inferred array rows must have the same length");
                    if (item->type != element)
                        fail(p, item->token, "inferred array elements must have the same type");
                }
            }
            if (e->kind == CONDITIONAL) {
                if (retains_condition(e)) {
                    Expr *condition = e->branch->condition;
                    if (!condition->truth_test) check_condition(p, condition);
                    if (!e->discarded && e->expected && e->type->alternatives)
                        check_value_type(p, condition, e->type);
                }
                Expr *no = alternative_value(e);
                Expr *yes = body_result(&e->branch->yes);
                if (!e->branch->scalar_operand && !e->discarded && no && no->type != yes->type) {
                    if (unsized_array(e->expected))
                        fail(p, no->token, "conditional branches must supply the same array length");
                    bool both_pointers = yes->type->pointee && no->type->pointee;
                    if (e->expected && e->expected->pointee && !both_pointers)
                        fail(p, no->token, "conditional branches with different types need an explicit common result type");
                }
            }
        }
        for (Function *f = file->functions; f; f = f->next) {
            if (is_external(f) || f->generic) continue;
            if (f->adapts) {
                /* An inferred result may not have been known at the conversion. */
                Type *actual = f->adapts->result.resolved;
                if (!actual) actual = body_result(&f->adapts->body)->type;
                if (actual != f->result.resolved)
                    fail(p, f->name, "incompatible function signature (result types differ)");
            }
            Expr *result = body_result(&f->body);
            if (!f->result.resolved)
                f->result.resolved = result->type;
            if (!f->result.name.text && f->result.resolved == &void_type)
                fail(p, f->name, "declare ': Void' on a callable without a result value");
            if (f->result.resolved != &void_type) check_result_expression(p, result);
            if (f->result.resolved == &never_type)
                fail(p, f->name, "declare a result type when the function has no successful result to infer");
            if (f->result.resolved->element)
                fail(p, f->name, "array return types are not supported yet");
            if (carries_pointer(f->result.resolved))
                check_pointer_escape(p, result, RETURN_VALUE, 0);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        for (Expr *e = file->checks; e; e = e->next_check) {
            if (e->kind == CALL) {
                if (!e->call.target) checked_callable(p, e->call.callee);
                check_call_contract(p, e);
            }
            if (!e->unevaluated && e->kind == ASSIGN && e->token.kind == '=' && carries_pointer(e->type)) {
                Expr *base = storage_base(e->operands.left);
                if (base->kind == NAME_REF && base->binding && base->binding->module_storage)
                    check_pointer_escape(p, e->operands.right, MODULE_STORE, 0);
            }
            if (e->kind == WIDE_INTEGER && !native_info(e->type))
                fail(p, e->token, "integer literal exceeds I64 range (give it U64 or a fitting native integer type)");
            if (is_integer_literal(e)) {
                const IntegerRange *range = fixed_integer_range(e->type);
                if (range && !literal_fits(e, range)) {
                    char message[80];
                    snprintf(message, sizeof message, "integer literal outside %s range", e->type->name.text);
                    fail(p, e->token, message);
                }
            }
            Match *arms = result_arms(e);
            for (MatchArm *arm = arms ? arms->arms : NULL; arm; arm = arm->next) {
                Expr *value = arm->lambda_result;
                if (value && value->type == &void_type && value->kind != RESULT_BLOCK)
                    fail(p, arm->token, "declare ': Void' on a callable without a result value");
                if (!(e->discarded && e->kind == CALL)) check_result_expression(p, value);
            }
            if (e->kind == RAISE && !e->unevaluated)
                check_pointer_escape(p, e->raised.payload, THROWN_PAYLOAD, 0);
            if (e->kind == CALL && e->call.handlers && !e->unevaluated) {
                for (MatchArm *arm = e->call.handlers->arms; arm; arm = arm->next) {
                    for (Expr *label = arm->labels; label; label = label->next_argument)
                        if (!label->handles_failure)
                            fail(p, label->token, "handler cannot match an escaping exception");
                    Expr *value = body_result(&arm->body);
                    if (!e->discarded && (carries_pointer(e->type) || e->type->record))
                        check_pointer_escape(p, value, HANDLER_RESULT, arm->outer_local_id);
                }
            }
            if (e->type == &native_types[N_F32].type) program->uses_f32 = true;
            if (e->type == &native_types[N_F64].type) program->uses_f64 = true;
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        if (p->entry_placeholders)
            init_body(p, (InitFlow){0}, file == program->files ? program->entry : file->bindings);
        if (p->entry_placeholders && program->testing && file == program->files)
            for (Test *t = file->tests; t; t = t->next) init_body(p, (InitFlow){0}, t->body);
        for (Function *f = file->functions; f; f = f->next)
            if (f->has_placeholders) init_body(p, (InitFlow){0}, f->body);
    }
    size_native_callbacks(p);
    AT_PHASE(timer, "check types, calls and escapes");
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        p->file = file;
        for (Statement *s = file->bindings.first; s; s = s->next) {
            Type *type = s->type.resolved ? s->type.resolved : s->expr->type;
            if (carries_pointer(type) || type->record || type->element)
                check_pointer_escape(p, s->expr, MODULE_STORE, 0);
            static_binding(p, s, 0);
        }
    }
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        for (Structure *s = file->structures; s; s = s->next)
            for (Member *m = s->fields; m; m = m->next)
                if (m->initial) {
                    check_pointer_escape(p, m->initial->expr, MODULE_STORE, 0);
                    static_binding(p, m->initial, 0);
                }
    }
    for (SourceFile *file = program->files; file; file = file->next)
        for (Expr *e = file->checks; e; e = e->next_check)
            if (e->kind == CONSTRUCT) {
                p->file = file;
                p->static_site = e->token;
                p->static_steps = 0;
                fill_defaults(p, e, 0);
            }
    for (SourceFile *file = program->files; file; file = file->next)
        for (Function *f = file->functions; f; f = f->next)
            if (f->closure_type)
                tail = resolve_layout(p, f->closure_type, f->name, tail);
    for (Structure *s = p->shapes; s; s = s->next)
        tail = resolve_layout(p, &s->type, s->type.name, tail);
    for (Type *v = program->variants; v; v = v->next)
        tail = resolve_layout(p, v, v->name, tail);
    for (Type *t = program->arrays; t; t = t->next)
        if (!unsized_array(t))
            tail = resolve_layout(p, t, t->name, tail);
    if (program->separate) stabilize_layouts(program);
    AT_PHASE(timer, "finalize layouts and initialization");
    return true;
}

Compilation *at_compile(const char *entry_path, const char *const *import_dirs, const AtPackage *package,
                        size_t exception_slots, bool exclude_c_runtime, bool separate, bool testing) {
    Compilation *unit = calloc(1, sizeof *unit);
    if (!unit) {
        perror(ATC "allocating compilation");
        return NULL;
    }
    AT_TIMER(timer);
    unit->program.exception_slots = exception_slots;
    unit->program.separate = separate;
    const char *base = strrchr(entry_path, '/');
    bool declarations = strcmp(base ? base + 1 : entry_path, "main.at") != 0;
    unit->program.library = separate && declarations;
    unit->program.testing = testing;
    unit->program.entry_module = testing && declarations;
    char *path = strdup(entry_path);
    size_t dir = directory_length(entry_path);
    unit->entry_dir = dir ? strndup(entry_path, dir) : strdup(".");
    if (!path || !unit->entry_dir) {
        free(path);
        perror(ATC "allocating entry path");
    } else if (load_source(&unit->program, path, NULL, package, package ? package->source_dir : unit->entry_dir)) {
        AT_PHASE(timer, "read entry source");
        Parser p = {.unit = unit, .import_dirs = import_dirs, .exclude_c_runtime = exclude_c_runtime, .max_type_depth = text_type.depth};
        if (check_files(&p))
            return unit;
    }
    at_free(unit);
    return NULL;
}

bool at_is_input(const Compilation *unit, const struct stat *info) {
    return find_input(&unit->program, info) != NULL;
}

bool at_needs_libm(const Compilation *unit) {
    return unit->program.c_headers[C_MATH];
}

bool at_write_interface(Compilation *unit, FILE *output)
{
    return write_interface(output, unit->program.files);
}

bool at_write_c(Compilation *unit, FILE *output) {
    emit_program(output, &unit->program);
    if (ferror(output)) {
        perror(ATC "writing generated C");
        return false;
    }
    return true;
}

void at_free(Compilation *unit) {
    if (!unit)
        return;
    free_sources(&unit->program);
    free(unit->entry_dir);
    while (unit->blocks) {
        Block *next = unit->blocks->next;
        free(unit->blocks);
        unit->blocks = next;
    }
    free(unit);
}
