#define _POSIX_C_SOURCE 200809L
#include "compile.h"
#include "program.h"
#include "timing.h"

#include <inttypes.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 256 };

static Type structure_parameter_type = {.name = {.text = "Structure", .length = 9}};
static Type meta_type = {.name = {.text = "Type", .length = 4}};
/* Resolution context only. A truth test accepts each scalar in its own type. */
static Type condition_context;
Type never_type; /* This path transfers control before it produces a value. */
Type i64_type = {.name = {.text = "I64", .length = 3}};
Type bool_type = {.name = {.text = "Bool", .length = 4}};
Type ordinal_type = {.name = {.text = "ordinal", .length = 7}};
Type range_type = {.name = {.text = "range", .length = 5}};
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
} Scope;

/* Lexical destinations for failures. Deferred type checks keep these arena nodes. */
typedef struct FailureScope {
    Function *function;
    Expr *protected_call;
    struct FailureScope *outer;
} FailureScope;

typedef struct FailureSite {
    Expr *expr;
    struct FailureSite *next;
} FailureSite;

typedef struct PendingInput {
    FailureScope *failures;
    Expr *operation;
    const Scope *scope;
    InitDependencies *init;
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
    size_t index, low;
    bool complete;
    struct ModuleVisit *parent, *next;
} ModuleVisit;

typedef struct PackageIndex {
    const AtPackage *package;
    SourceFile *file; /* NULL for a package that only exposes submodules. */
    struct PackageIndex *next;
} PackageIndex;

typedef struct PointerOrigin {
    Expr *expr;
    size_t loads, check;
    struct PointerOrigin *next, *next_for_expr;
} PointerOrigin;

/* Scratch space only for overloads with competing parameter lists. */
typedef enum { EXACT, CONVERT, FALLBACK, NO_MATCH } MatchRank;
typedef struct OverloadInput {
    Expr *expr;
    Type *type;
    Function *functions;
    bool writable, shared;
    MatchRank best;
    struct OverloadInput *next;
} OverloadInput;

typedef struct OverloadCandidate {
    Function *function;
    Member *parameter;
    struct OverloadCandidate *next;
} OverloadCandidate;

/* Names borrow their source buffers. All nodes live until emission finishes. */
typedef union {
    char identifier[32];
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
    FailureSite failure_caller;
    ArrayDimension dimension;
    Structure structure;
    Import import;
    Scope scope;
    OverloadInput overload_input;
    OverloadCandidate candidate;
    Inference inference;
    ModuleVisit module_visit;
    PackageIndex package_index;
    PendingInput input;
    TypeNameLiteral type_name_literal;
    GenericBody generic;
    PointerOrigin origin;
    UnusedLocal unused;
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
    const char *const *import_dirs;
    PackageIndex *package_indexes;
    SourceFile *file;
    Lexer lexer;
    Token token;
    ReturnBlock *return_block;
    Function *lambdas; /* Appended after the named functions of the current file. */
    size_t next_local_id, escape_check, failure_sites;
    Type *pointers;
    Type *range_values[RANGE_ALL + 1];
    unsigned next_tag;
    size_t max_type_depth;
    PendingInput *pending_inputs;
    TypeNameLiteral *type_names;
    Member *parsing_types;
    const Scope *type_scope;
    size_t next_instance_id, next_shape_id;
    Structure *shapes;
    Expr *type_comparisons;
    unsigned instance_depth;
    InitDependencies *init;
    UnusedLocal *unused_locals;
    FailureScope *failures;
    FailureSpec *pending_failures;
    bool header_expression;
    bool unevaluated;
    bool has_pending_contracts, contracts_settled;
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
    expr->contains_call = kind == CALL || kind == RETURN || kind == RAISE || kind == ALLOCATE || kind == REALLOCATE || kind == RELEASE;
    return expr;
}

static void include_child(Parser *p, Expr *parent, const Expr *child)
{
    /* A lambda's body contributes nesting, but its effects occur only on a call. */
    if (parent->kind != FUNCTION_REF && parent->kind != SIZE_OF && parent->kind != ALIGN_OF) {
        parent->contains_assignment |= child->contains_assignment;
        parent->contains_call |= child->contains_call;
        if (parent->kind != RESULT_BLOCK) parent->contains_return |= child->contains_return;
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
static Expr *block_if(Parser *p, Token header, unsigned depth);
static Expr *block_match(Parser *p, Token header, unsigned depth);
static void parse_arms(Parser *p, Expr *expr, Match *match, Token header, unsigned depth);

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
                if (first && (parent->call.spread.kind || p->token.kind == TOK_SPREAD))
                    fail(p, p->token, "spread must supply the entire argument list");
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

static bool starts_lambda(const Parser *p);
static Expr *lambda_expression(Parser *p, unsigned depth);

static Member *find_member(Member *members, Token name);

static Member *type_parameter(Parser *p, Token name)
{
    Member *member = find_member(p->parsing_types, name);
    return member && member->compile_time ? member : NULL;
}

static TypeRef qualified_type_name(Parser *p, Token first)
{
    TypeRef type = {.name = first};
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

static Expr *name_of(Parser *p, Token keyword)
{
    expect(p, '(', "expected '(' after nameof");
    newlines(p);
    Token first = expect(p, TOK_NAME, "nameof requires a named type");
    TypeNameLiteral *name = &allocate(p)->type_name_literal;
    name->operand = qualified_type_name(p, first);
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
    if ((kind == ALLOCATE || kind == REALLOCATE) && accept(p, ',')) {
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

static Expr *primary(Parser *p, unsigned depth)
{
    Token t = p->token;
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
    if (accept(p, '$'))
        return node(p, ASSOCIATED, expect(p, TOK_NAME, "expected a range member after '$'"));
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
    if (accept(p, '[')) {
        Expr *array = node(p, ARRAY_LITERAL, t);
        array->array.items = items(p, array, ']', depth);
        return array;
    }
    if (t.kind == '(' && starts_lambda(p))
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
        /* A tilde in any pointer layer unambiguously denotes a type. */
        Token layer = next;
        while (layer.kind == '@') layer = next_token(&peek);
        if (layer.kind == '~') {
            Expr *target = node(p, TYPE_PATTERN, t);
            target->pattern = parse_single_type(p, NULL);
            return target;
        }
        take(p);
        if (p->token.kind == '(') {
            if (token_is(t, "alloc")) return memory_expression(p, ALLOCATE, t, depth);
            if (token_is(t, "realloc")) return memory_expression(p, REALLOCATE, t, depth);
            if (token_is(t, "free")) return memory_expression(p, RELEASE, t, depth);
            if (token_is(t, "typeof")) return memory_expression(p, TYPE_OF, t, depth);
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
           p->token.kind == '[' || p->token.kind == '(') {
        Token op = take(p);
        Expr *access;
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
                ++p->failure_sites;
                call->call.failure_suffix = take(p).kind;
                if (!p->header_expression && accept(p, ':')) {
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
            expect(p, ']', "expected ']' after index");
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

/* A tilde qualifies the layer immediately after it: the named type or the pointer. */
static TypeRef parse_single_type(Parser *p, bool *binding_writable)
{
    Token qualifier = p->token;
    bool writable = accept(p, '~');
    if (p->token.kind == '@')
        fail(p, p->token, "pointer types use postfix '@' (write T@ or ~T@)");
    TypeRef type = qualified_type_name(p, expect(p, TOK_NAME, "expected a type name"));
    PointerLayer **tail = &type.pointers;
    while (p->token.kind == '~' || p->token.kind == '@') {
        PointerLayer *layer = *tail = &allocate(p)->pointer_layer;
        layer->access = writable ? WRITE_POINTER : READ_POINTER;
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
    if (token_is(name, "range")) return &range_type;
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

static Import *find_import(SourceFile *file, Token name) {
    for (Import *i = file->imports; i; i = i->next)
        if (same_name(i->name, name))
            return i;
    return NULL;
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

/* Ordinary imports are file-local. An index file also publishes its imports. */
static Import *visible_import(SourceFile *file, Token name, bool qualified)
{
    Import *import = !qualified || file->barrel ? find_import(file, name) : NULL;
    if (qualified && import && import->implicit) return NULL;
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
                !find_structure(i->file, name) && !find_global(i->file, name)) {
                source_error(i->owner->path, name, "unknown name in import");
                fprintf(stderr, "at: selected module is %s\n", i->file->path);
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
    s->expr = parse_context_expression(p, depth, false);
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
    if (accept(p, TOK_THROW) || accept(p, TOK_PANIC)) {
        ++p->failure_sites;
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
    for (RangeTable *t = p->unit->program.tables; t; t = t->next)
        if (t->file->package == p->file->package && same_name(t->key_type.name, name))
            return t;
    return NULL;
}

static RangeEntry *find_entry(Parser *p, Token name, RangeTable **owner)
{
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
    container->pending_contract |= member->pending_contract;
    if (container->depth <= member->depth)
        container->depth = member->depth + 1;
    if (p->max_type_depth < container->depth)
        p->max_type_depth = container->depth;
}

/* Intern sets across files and range declarations, independent of spelling order. */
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
        fail(p, name, "range name already in use in this package");
}

static void check_table_name(Parser *p, Token name)
{
    if (builtin_type(name))
        fail(p, name, "range name already in use in this package");
    check_package_name(p, name);
}

static int64_t table_integer(Parser *p)
{
    bool negative = accept(p, '-');
    if (!negative) accept(p, '+');
    if (p->token.kind != TOK_INTEGER)
        fail(p, p->token, "expected an integer literal in range declaration");
    Expr *value = number_literal(p, negative);
    if (value->kind == WIDE_INTEGER) fail(p, value->token, "integer literal exceeds I64 range");
    return value->value;
}

static void range_definition(Parser *p, ptrdiff_t top_indent)
{
    take(p);
    Token name = expect(p, TOK_NAME, "expected a range name");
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
        if (!t->step) fail(p, name, "range step must be nonzero");
    }
    expect(p, ':', "expected ':' after range header");
    bool indented = accept(p, TOK_NEWLINE);
    newlines(p);
    ptrdiff_t indent = column(p->token);
    if (indented && indent <= top_indent)
        fail(p, p->token, "expected an indented range member");
    int64_t key = t->start;
    unsigned tags = 0;
    RangeEntry **tail = &t->entries;
    for (;;) {
        Token member = expect(p, TOK_NAME, "expected a range member name");
        check_table_name(p, member);
        if (t->count) {
            if ((t->step > 0 && key > INT64_MAX - t->step) ||
                (t->step < 0 && key < INT64_MIN - t->step))
                fail(p, member, "range key overflows I64");
            key += t->step;
        }
        if (bounded && (t->step > 0 ? key >= stop : key <= stop))
            fail(p, member, "range member exceeds the declared bounds");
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
                fail(p, p->token, "unexpected indentation in range");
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
        if (p->token.kind == '=')
            fail(p, p->token, "declared field defaults are not supported yet");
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
            return;
        Token next = after_newlines(p);
        if (next.kind == TOK_END || column(next) < indent)
            return;
        if (column(next) > indent)
            fail(p, next, "unexpected indentation in block");
        newlines(p);
    }
}

static Loop *parse_loop(Parser *p, unsigned depth)
{
    Loop *loop = &allocate(p)->loop;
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
                fail(p, loop->keyword, "key/value iteration requires 'in' and a range table");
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
            if (iteration->value_variable || iteration->variable.type.name.text)
                fail(p, iteration->variable.name, "fieldsof takes one inferred loop variable");
            loop->fields = &allocate(p)->field_loop;
            *loop->fields = (FieldLoop){.first = p->token, .lexer = p->lexer, .indent = indent,
                                        .type_arguments = p->parsing_types};
        }
        parse_suite(p, &loop->body, indent, depth, "expected an indented for body");
    } else if (loop->keyword.kind == TOK_WHILE) {
        loop->precondition = parse_context_expression(p, depth, true);
        expect(p, ':', "expected ':' after while condition");
        parse_suite(p, &loop->body, indent, depth, "expected an indented while body");
    } else {
        expect(p, ':', "expected ':' after do");
        parse_suite(p, &loop->body, indent, depth, "expected an indented do body");
        newlines(p);
        if (p->token.kind != TOK_WHILE || column(p->token) != indent)
            fail(p, p->token, "expected trailing 'while' aligned with 'do'");
        take(p);
        append_statement(p, &loop->body)->expr = expression(p, 1, depth);
        if (p->token.kind == ':')
            fail(p, p->token, "unexpected ':' after trailing while condition");
    }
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
            include_body(p, parent, &s->loop->body);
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
    if (next.kind == TOK_ELSE && column(next) == indent) {
        newlines(p);
        take(p);
        expect(p, ':', "expected ':' after else");
        parse_suite(p, &branch->no, indent, depth + 1, "expected an indented else body");
    }
    include_body(p, expr, &branch->yes);
    include_body(p, expr, &branch->no);
    return expr;
}

static Expr *match_label(Parser *p)
{
    Token label = p->token;
    if (label.kind == TOK_BYTE || label.kind == TOK_RUNE)
        return character_literal(p);
    if (accept(p, '$'))
        return node(p, ASSOCIATED, expect(p, TOK_NAME, "expected a range member"));
    if (label.kind == TOK_NAME || label.kind == '~' || label.kind == '@') {
        Expr *pattern = node(p, TYPE_PATTERN, label);
        pattern->pattern = parse_single_type(p, NULL);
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
static bool starts_lambda(const Parser *p)
{
    Lexer peek = p->lexer;
    Token first = p->token;
    while (first.kind == TOK_NEWLINE)
        first = next_token(&peek);
    if (first.kind != '(')
        return false;
    Token t = next_token(&peek);
    while (t.kind == TOK_NEWLINE)
        t = next_token(&peek);
    if (t.kind == ')') return true;
    if (t.kind != TOK_NAME) return false;
    t = next_token(&peek);
    if (t.kind == ':' || t.kind == ',') return true;
    while (t.kind == TOK_NEWLINE)
        t = next_token(&peek);
    if (t.kind != ')') return false;
    t = next_token(&peek);
    if (t.kind == ':') {
        t = next_token(&peek);
        while (t.kind == TOK_NAME || t.kind == '.' || t.kind == '@' || t.kind == '~' || t.kind == '|')
            t = next_token(&peek);
    }
    return t.kind == TOK_ARROW;
}

static TypeRef lambda_result(Parser *p)
{
    TypeRef result = {0};
    if (accept(p, ':'))
        result = parse_result_type(p);
    expect(p, TOK_ARROW, "expected '=>' before lambda body");
    return result;
}

/* A final if with no else produces its result type's zero on the false path.
   If its true arm only transfers control, take that type from the other exits. */
static void mark_result_context(Expr *value, Expr *wrapper)
{
    if (!value) return;
    if (value->kind == CONDITIONAL) {
        Conditional *branch = value->branch;
        if (!retains_condition(value) && !branch->no.first)
            branch->zero_context = wrapper;
        mark_result_context(body_result(&branch->yes), wrapper);
        mark_result_context(body_result(&branch->no), wrapper);
    } else if (value->kind == MATCH) {
        for (MatchArm *arm = value->match->arms; arm; arm = arm->next)
            if (!arm->lambda) mark_result_context(body_result(&arm->body), wrapper);
    }
}

static void parse_callable_body(Parser *p, Body *body, Token name, ptrdiff_t indent,
                                unsigned depth, const char *missing, bool inline_expression, TypeRef *declared)
{
    ReturnBlock *outer = p->return_block;
    ReturnBlock block = {0};
    p->return_block = &block;
    if (inline_expression && p->token.kind != TOK_RETURN)
        append_statement(p, body)->expr = expression(p, 1, depth);
    else if (inline_expression)
        parse_statement(p, body, depth);
    else
        parse_suite(p, body, indent, depth, missing);
    p->return_block = outer;
    if (!block.sites && !declared) return;
    if (declared) block.declared = *declared;
    Expr *wrapper = node(p, RESULT_BLOCK, name);
    block.body = *body;
    wrapper->result_block = &allocate(p)->return_block;
    *wrapper->result_block = block;
    mark_result_context(body_result(body), wrapper);
    for (Expr *site = block.sites; site; site = site->returned.next) {
        site->returned.target = wrapper->result_block;
        mark_result_context(site->returned.value, wrapper);
    }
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
    ptrdiff_t indent = column(p->token);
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
                    *pattern = match_label(p);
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
            TypeRef result = {0};
            if (starts_lambda(p)) {
                arm->lambda = true;
                if (p->token.kind == TOK_NEWLINE) {
                    newlines(p);
                    body_header = column(p->token);
                    if (body_header <= indent)
                        fail(p, p->token, "expected an indented match arm body");
                }
                take(p);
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
                result = lambda_result(p);
            }
            if (arm->lambda) {
                parse_callable_body(p, &arm->body, label, body_header, depth + 1,
                                    "expected a match arm body", false, result.name.text ? &result : NULL);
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

static void parse_parameters(Parser *p, Function *f)
{
    Member **tail = &f->parameters;
    newlines(p);
    if (!accept(p, ')')) {
        do {
            Token param = expect(p, TOK_NAME, "expected a parameter name");
            ++f->arity;
            if (find_member(f->parameters, param))
                fail(p, param, "duplicate parameter name");
            expect(p, ':', "expected ':' after parameter name");
            *tail = &allocate(p)->member;
            (*tail)->name = param;
            (*tail)->type = parse_storage_type(p, &(*tail)->writable);
            TypeRef *type = &(*tail)->type;
            if (!type->qualifiers && (token_is(type->name, "Type") || token_is(type->name, "Structure")) && !type->pointers && !type->next) {
                if (f->name.kind != TOK_NAME)
                    fail(p, param, "Type and Structure parameters require a named function");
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

static Expr *lambda_expression(Parser *p, unsigned depth)
{
    Token opening = take(p);
    Function *f = &allocate(p)->function;
    f->name = opening;
    f->file = p->file;
    f->next = p->lambdas;
    p->lambdas = f;
    parse_parameters(p, f);
    f->result = lambda_result(p);
    size_t sites = p->failure_sites;
    bool inline_expression = p->token.kind != TOK_NEWLINE;
    ptrdiff_t indent = (ptrdiff_t)strspn(opening.line_start, " \t");
    parse_callable_body(p, &f->body, opening, indent, depth + 1,
                        "expected an indented lambda body", inline_expression, NULL);
    if (!inline_expression) {
        int next = after_newlines(p).kind;
        if (next == ',' || next == ')' || next == ']' || next == '}')
            newlines(p);
    }
    f->infers_failures = p->failure_sites != sites;
    p->failure_sites = sites; /* Constructing a lambda does not call it. */
    Expr *value = node(p, FUNCTION_REF, opening);
    value->function = f;
    include_body(p, value, &f->body);
    return value;
}

static FailureSpec *parse_throws(Parser *p)
{
    FailureSpec *errors = NULL, **tail = &errors;
    if (accept(p, TOK_THROWS)) {
        do {
            newlines(p);
            FailureSpec *error = *tail = &allocate(p)->failure_spec;
            error->type = parse_single_type(p, NULL);
            error->panic = accept(p, '!');
            tail = &error->next;
        } while (accept(p, ','));
    }
    return errors;
}

static Function *function_definition(Parser *p, ptrdiff_t top_indent) {
    take(p);
    Token name = expect(p, TOK_NAME, "expected a function name");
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
    expect(p, '(', "expected '(' after function name");
    parse_parameters(p, f);
    if (accept(p, TOK_ARROW)) {
        f->result = parse_result_type(p);
        f->errors = parse_throws(p);
        f->explicit_throws = f->errors != NULL;
        if (ends_declaration(p->token)) {
            if (f->generic) fail(p, name, "a function with Type parameters requires an At body");
            if (f->errors) fail(p, name, "external C functions cannot declare throws");
            if (token_is(name, "main"))
                fail(p, name, "external symbol 'main' is the executable entry point");
            return f;
        }
        expect(p, ':', "expected ':' after result type");
    } else {
        if (p->token.kind == TOK_THROWS)
            fail(p, p->token, "declare the function result before throws");
        expect(p, ':', "expected ':' or '=>' after parameter list");
    }
    size_t sites = p->failure_sites;
    Function *outer_lambdas = p->lambdas;
    TypeNameLiteral *outer_names = p->type_names;
    if (f->generic) {
        f->generic->first = p->token;
        f->generic->lexer = p->lexer;
        f->generic->indent = top_indent;
    }
    parse_callable_body(p, &f->body, f->name, top_indent, 1, "expected an indented function body", false, NULL);
    if (f->generic) {
        p->lambdas = outer_lambdas;
        p->type_names = outer_names;
    }
    f->infers_failures = !f->explicit_throws && p->failure_sites != sites;
    return f;
}

static void register_overload(Parser *p, Function *f)
{
    Function *first = find_function(p->file, f->name);
    if (!first) return;
    for (Function *other = first; other; other = other->next_overload) {
        if (f->arity == other->arity)
            other->typed_overload = f->typed_overload = true;
        if (is_external(f) && is_external(other))
            fail(p, f->name, "only one overload can declare the external C symbol");
    }
    f->next_overload = first->next_overload;
    first->next_overload = f;
    first->overloaded = f->overloaded = true;
}

static char *import_path(Parser *p, const char *root, size_t dir, Token first, Token last, const char *suffix) {
    const char *end = last.text + last.length;
    size_t span = (size_t)(end - first.text);
    char *path = malloc(dir + span + strlen(suffix) + 2);
    if (!path) {
        perror("at: allocating import path");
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
                           const char *root, size_t dir, const AtPackage *package)
{
    Program *program = &p->unit->program;
    for (NamePart *part = path; part; part = part->next) {
        Token last = part->name;
        bool missing;
        SourceFile *file = load_source(program, import_path(p, root, dir, first, last, ".at"), &missing, package);
        if (file && token_is(last, "main"))
            fail(p, last, "cannot import the entry file main.at");
        if (missing)
            file = load_source(program, import_path(p, root, dir, first, last, "/index.at"), &missing, package);
        if (missing) continue;
        if (!file) fail(p, first, "could not load imported file or directory module");
        if (file == program->files) fail(p, first, "cannot import the entry file main.at");
        select_module(import, file, path, part);
        return true;
    }
    return false;
}

static SourceFile *package_index(Parser *p, const AtPackage *package, Token where)
{
    for (PackageIndex *i = p->package_indexes; i; i = i->next)
        if (i->package == package) return i->file;
    Token index = {.text = "index", .length = 5};
    char *path = import_path(p, package->source_dir, strlen(package->source_dir), index, index, ".at");
    bool missing;
    SourceFile *file = load_source(&p->unit->program, path, &missing, package);
    if (!file && !missing) fail(p, where, "could not load dependency index");
    if (file == p->unit->program.files) fail(p, where, "cannot import the entry file main.at");
    PackageIndex *i = &allocate(p)->package_index;
    *i = (PackageIndex){package, file, p->package_indexes};
    p->package_indexes = i;
    return file;
}

static void load_import(Parser *p, Import *import, Token first, NamePart *path)
{
    bool system_module = load_from_root(p, import, first, path, AT_LIBRARY_DIR, strlen(AT_LIBRARY_DIR), NULL);
    const char *origin = p->file->path;
    const char *slash = strrchr(origin, '/');
    size_t dir = slash ? (size_t)(slash + 1 - origin) : 0;
    const AtPackage *package = p->file->package;
    if (package) {
        for (size_t i = 0; i < package->dependency_count; ++i) {
            const AtDependency *dep = &package->dependencies[i];
            if (!token_is(first, dep->name)) continue;
            if (system_module || load_from_root(p, import, first, path, origin, dir, package))
                fail(p, first, "module conflicts with package dependency (choose an alias with 'as')");
            const AtPackage *target = dep->target;
            if (path->next) {
                /* Strip the namespace before searching the dependency's source root. */
                NamePart *head = path;
                while (head->next->next) head = head->next;
                head->next = NULL;
                if (load_from_root(p, import, head->name, path, target->source_dir,
                                   strlen(target->source_dir), target)) return;
            } else {
                path = NULL;
            }
            SourceFile *index = package_index(p, target, first);
            if (!index) fail(p, first, "dependency has no matching module or index.at");
            select_module(import, index, path, NULL);
            return;
        }
    }
    if (system_module || load_from_root(p, import, first, path, origin, dir, package)) return;
    for (const char *const *root = p->import_dirs; *root; ++root)
        if (load_from_root(p, import, first, path, *root, strlen(*root), package)) return;
    fail(p, first, "could not load imported file or directory module");
}

static void append_import(SourceFile *file, Import *import)
{
    import->owner = file;
    if (file->last_import) file->last_import->next = import;
    else file->imports = import;
    file->last_import = import;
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

static void import_files(Parser *p, ptrdiff_t top_indent)
{
    take(p);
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
    load_import(p, &module, first, path);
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

static void alias_definition(Parser *p)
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
    if (ends_declaration(p->token)) {
        if (!has_header(p->file))
            fail(p, name, "an opaque native type requires a C header binding module");
        alias->resolved = &allocate(p)->type;
        alias->resolved->name = name;
        alias->resolved->native_decl = alias;
        return;
    }
    expect(p, '=', "expected '=' after type alias name");
    if (accept(p, '(')) {
        alias->callable = true;
        Member **tail = &alias->parameters;
        newlines(p);
        if (!accept(p, ')')) {
            do {
                Member *param = &allocate(p)->member;
                param->type = parse_storage_type(p, NULL);
                *tail = param;
                tail = &param->next;
            } while (more_items(p, ')'));
        }
        expect(p, TOK_ARROW, "expected '=>' before callable result type");
    }
    alias->target = parse_storage_type(p, NULL);
    if (alias->callable) alias->errors = parse_throws(p);
    alias->pending_error = alias->errors;
    alias->pending_parameter = alias->parameters;
    alias->pending = alias->parameters ? &alias->parameters->type : &alias->target;
}

static void parse_file(Parser *p)
{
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
        if (token_is(p->token, "type") && next_token(&peek).kind == TOK_NAME) {
            if (next_token(&peek).kind == ':') {
                Structure *s = structure_definition(p, top_indent, true);
                s->next = p->file->structures;
                p->file->structures = s;
                line_start = true;
            } else {
                alias_definition(p);
                line_start = end_statement(p);
            }
        } else if (token_is(p->token, "range") && next_token(&peek).kind == TOK_NAME) {
            range_definition(p, top_indent);
            line_start = true;
        } else if (p->token.kind == TOK_FUNCTION) {
            Function *f = function_definition(p, top_indent);
            register_overload(p, f);
            *tail = f;
            tail = &(*tail)->next;
            line_start = end_statement(p);
        } else if (p->token.kind == TOK_STRUCTURE) {
            Structure *s = structure_definition(p, top_indent, false);
            s->next = p->file->structures;
            p->file->structures = s;
            line_start = true;
        } else {
            if (p->token.kind == TOK_IMPORT)
                import_files(p, top_indent);
            else if (p->file == p->unit->program.files)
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
} Binding;

static bool is_function_scope(const Scope *scope)
{
    return scope->function && (!scope->parent || scope->function != scope->parent->function);
}

static Binding find_binding(Parser *p, const Scope *scope, Token name)
{
    for (const Scope *s = scope; s; s = s->parent) {
        Binding binding = {.local = find_own_local(s, name)};
        if (!binding.local && is_function_scope(s))
            binding.parameter = find_member(s->function->parameters, name);
        if (binding.local || binding.parameter) {
            if (s->function != scope->function && !(binding.local && binding.local->type_value))
                fail(p, name, "lambda cannot capture an enclosing local or parameter");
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

/* Return an unfinished dependency only during the alias declaration pass. */
static TypeAlias *resolve_type(Parser *p, TypeRef *type, Token *declared_name)
{
    if (!type->name.text)
        return NULL;
    if (p->type_scope && !type->qualifiers && !type->type_argument) {
        Binding binding = find_binding(p, p->type_scope, type->name);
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
    SourceFile *file = p->file;
    for (NamePart *part = type->qualifiers; part; part = part->next) {
        Import *import = visible_import(file, part->name, part != type->qualifiers);
        if (!import || import->member.text)
            fail(p, part->name, "unknown import namespace");
        file = import->file;
    }
    Token name = type->name;
    follow_import(&file, &name, type->qualifiers != NULL);
    if (declared_name) *declared_name = name;
    TypeAlias *alias = find_alias(file, name);
    if (alias) {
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
    if ((!type->record && !type->custom_layout && !type->element) || type->complete)
        return tail;
    if (type->visiting)
        fail(p, where, "recursive structure has no finite by-value layout");
    type->visiting = true;
    if (type->element) {
        tail = resolve_layout(p, type->element, where, tail);
    } else if (type->record) {
        Structure *s = type->record;
        for (Member *m = s->fields; m; m = m->next) {
            p->file = s->file;
            Type *member_type = field_type(p, s, m);
            tail = resolve_layout(p, member_type, m->type.name, tail);
            if (needs_initializer(member_type))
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

static bool resolve_table_constant(Parser *p, Expr *expr)
{
    RangeTable *owner;
    RangeEntry *entry = find_entry(p, expr->token, &owner);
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

static Type *callable_type(Parser *p, Member *parameters, Type *result, FailureSpec *errors, Function *owner);

static Type *function_type(Parser *p, Function *f, Type *result)
{
    bool pending = f->infers_failures && (!p->contracts_settled || f->waiting_for_call);
    return callable_type(p, f->parameters, result, f->errors, pending ? f : NULL);
}

static size_t member_count(const Member *member)
{
    size_t count = 0;
    for (; member; member = member->next) ++count;
    return count;
}

static Function *select_arity(Parser *p, Function *first, size_t arity, Token where)
{
    for (Function *f = first; f; f = f->next_overload)
        if (f->arity == arity) return f;
    char message[192];
    snprintf(message, sizeof message, "no overload of '%.*s' accepts %zu argument%s",
             (int)(first->name.length < 100 ? first->name.length : 100), first->name.text,
             arity, arity == 1 ? "" : "s");
    fail(p, where, message);
}

static bool same_parameters(Member *a, Member *b);

static Function *callable_overload(Function *first, Type *signature)
{
    if (!signature || !signature->call_result) return NULL;
    for (Function *f = first; f; f = f->next_overload)
        if (!f->generic && same_parameters(f->parameters, signature->parameters)) return f;
    return NULL;
}

static void function_reference(Parser *p, Expr *expr, Function *f)
{
    if (f->overloaded) {
        if (!expr->expected || !expr->expected->call_result)
            fail(p, expr->token, "overloaded function value requires an expected callable type");
        f = select_arity(p, f, member_count(expr->expected->parameters), expr->token);
        if (f->typed_overload) {
            f = callable_overload(f, expr->expected);
            if (!f) fail(p, expr->token, "no overload matches the callable parameter types");
        }
    }
    if (f->generic) fail(p, expr->token, "a function with Type parameters requires a direct call");
    if (!p->unevaluated) f->address_taken = true;
    expr->kind = FUNCTION_REF;
    expr->function = f;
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

static void resolve_name(Parser *p, const Scope *scope, Expr *expr)
{
    Binding binding = find_binding(p, scope, expr->token);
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
        Statement *global = find_global(file, name);
        if (global) {
            bind_storage(expr, global);
            return;
        }
        Function *f = find_function(file, name);
        if (f) {
            function_reference(p, expr, f);
            return;
        }
        if (resolve_table_constant(p, expr))
            return;
        RangeTable *table = find_table(p, expr->token);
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
        Binding binding = find_binding(p, scope, expr->token);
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
        Binding binding = find_binding(p, scope, expr->token);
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

static bool resolve(Parser *p, const Scope *scope, Expr *expr, Type *expected);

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
            part->resolved = pointer_type(p, part->resolved, layer->access, part->name);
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

static bool same_parameters(Member *a, Member *b)
{
    while (a && b && a->type.resolved == b->type.resolved &&
           a->compile_time == b->compile_time && a->structure_parameter == b->structure_parameter) {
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

static void check_declared_failures(Parser *p, FailureSpec *errors)
{
    for (FailureSpec *m = errors; m; m = m->next) {
        finish_storage_type(p, &m->type, STORAGE_TYPE);
        Type *type = m->type.resolved;
        if (!type->record) fail(p, m->type.name, "throws requires a structure type");
        for (FailureSpec *prev = errors; prev != m; prev = prev->next)
            if (prev->type.resolved == type && prev->panic == m->panic)
                fail(p, m->type.name, "duplicate exception type");
        register_exception(p, type);
    }
}

/* Parameter names and the mutability of a by-value parameter's local copy
   do not affect a positional call. Pointee permissions are part of its type. */
static Type *callable_type(Parser *p, Member *parameters, Type *result, FailureSpec *errors, Function *owner)
{
    Type **tail = &p->unit->program.callables;
    size_t id = 1;
    for (; *tail; tail = &(*tail)->next, ++id) {
        Type *t = *tail;
        if (t->contract_owner == owner && t->call_result == result &&
            (owner || same_failures(t->errors, errors)) && same_parameters(t->parameters, parameters))
            return t;
    }
    Type *t = *tail = &allocate(p)->type;
    t->name = (Token){.text = "function", .length = 8};
    t->call_result = result;
    t->errors = errors;
    t->contract_owner = owner;
    t->pending_contract = owner != NULL;
    if (owner) p->has_pending_contracts = true;
    t->parameters = parameters;
    t->callable_id = id;
    include_type_depth(p, t, result);
    for (Member *m = parameters; m; m = m->next)
        include_type_depth(p, t, m->type.resolved);
    return t;
}

/* Walk forward and cross-file dependencies once, without using the C stack.
   Each right-hand side looks up names in its own declaring file. */
static void resolve_alias(Parser *p, TypeAlias *root)
{
    if (root->resolved) return;
    for (TypeAlias *a = root; a; ) {
        p->file = a->file;
        TypeRef *part = a->pending;
        if (part) {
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
                a->resolved = callable_type(p, a->parameters, a->resolved, a->errors, NULL);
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

static Type *named_type_operand(Parser *p, const Scope *scope, Expr *expr, Token *spelling)
{
    if (spelling) *spelling = expr->token;
    if (expr->kind == TYPE_OF) {
        bool outer = p->unevaluated;
        p->unevaluated = true;
        Expr *operand = expr->memory.operand;
        if (!expr->memory.object) {
            Token unused;
            Type *named = type_value(p, scope, operand, &unused, false);
            if (named) expr->memory.object = &meta_type;
            else {
                resolve(p, scope, operand, NULL);
                expr->memory.object = reflection_type(p, operand);
            }
        }
        p->unevaluated = outer;
        Type *type = expr->memory.object;
        if (spelling) *spelling = type->record && type->record->shape_id ? (Token){.text = ""} : type->name;
        return type;
    }
    SourceFile *file = p->file;
    if (expr->kind == NAME_REF) {
        Binding value = find_binding(p, scope, expr->token);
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
    if (expr->kind == NAME_REF || expr->kind == FIELD || expr->kind == TYPE_OF) {
        Type *type = named_type_operand(p, scope, expr, name);
        if (type && type->keys && !explicit_type && expr->kind == NAME_REF &&
            !expr->type_argument && !find_binding(p, scope, expr->token).local)
            return NULL;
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

static bool literal_fits(const Expr *expr, const IntegerRange *range)
{
    if (expr->kind == WIDE_INTEGER) return expr->magnitude <= range->max;
    return expr->value >= range->min && (expr->value < 0 || (uint64_t)expr->value <= range->max);
}

static bool infers_branch_type(const Expr *expr)
{
    return (!expr->expected || expr->overload_input) && !expr->discarded &&
           (expr->kind == MATCH || (expr->kind == CONDITIONAL && !expr->branch->scalar_operand));
}

static TypeSources type_sources(Expr *expr)
{
    if (expr->kind == RESULT_BLOCK)
        return (TypeSources){.first = body_result(&expr->result_block->body),
                             .returns = expr->result_block->sites};
    if (expr->kind == MATCH && infers_branch_type(expr))
        return (TypeSources){.arm = expr->match->arms};
    return (TypeSources){.first = expr->type_source, .second = expr->second_type_source};
}

static TypeSources type_dependencies(Expr *expr)
{
    TypeSources sources = type_sources(expr);
    if (expr->kind == CONDITIONAL && infers_branch_type(expr) && expr->branch->zero_context &&
        (!sources.first->type_known || sources.first->type == &never_type))
        sources.second = expr->branch->zero_context;
    return sources;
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
        if (s->positional != positional) continue;
        Member *m = s->fields;
        Expr *item = first;
        while (item && m && item->type == m->type.resolved && (positional || same_name(item->label, m->name))) {
            item = item->next_argument;
            m = m->next;
        }
        if (!item && !m) return &s->type;
    }
    Structure *s = &allocate(p)->structure;
    s->file = p->file;
    s->shape_id = ++p->next_shape_id;
    s->positional = positional;
    s->type.record = s;
    s->type.name = value->token; /* Source location. The generated C tag uses shape_id. */
    s->next = p->shapes;
    p->shapes = s;
    size_t index = 0;
    Member **tail = &s->fields;
    for (Expr *item = first; item; item = item->next_argument) {
        Member *m = *tail = &allocate(p)->member;
        m->name = item->label;
        if (positional) {
            Node *slot = allocate(p);
            int length = snprintf(slot->identifier, sizeof slot->identifier, "_%zu", index++);
            m->name = (Token){.text = slot->identifier, .length = (size_t)length, .line = item->token.line};
        }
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
            if (!a->type->record) continue;
            if (expr->type)
                fail(p, expr->token, "name the structure when several variant alternatives are structures");
            expr->type = a->type;
        }
    }
    if (!type->name.text && !expr->expected && expr->construct.items) {
        expr->type = anonymous_structure(p, scope, expr);
        return;
    }
    if (!expr->type || !expr->type->record)
        fail(p, expr->token, "initializer needs a structure type");
    Expr *first = expr->construct.items;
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
        if (!needs_initializer(m->type.resolved)) continue;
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

/* A choice between functions can acquire one signature after contract inference.
   All parameters have declared types, so they already supply argument context. */
static Type *call_shape(Type *type)
{
    if (type->call_result) return type;
    if (!type->pending_contract || !type->alternatives) return NULL;
    Type *first = type->alternatives->type;
    if (!first->call_result) return NULL;
    for (Alternative *a = type->alternatives->next; a; a = a->next) {
        if (!a->type->call_result || !same_parameters(first->parameters, a->type->parameters))
            return NULL;
    }
    return first;
}

static Type *checked_callable(Parser *p, const Expr *callee)
{
    Type *type = call_shape(callee->type);
    if (type) return type;
    if (callee->kind == NAME_REF && callee->binding && callee->binding->init.order)
        fail(p, callee->token, "module binding cannot be called");
    if (callee->kind == NAME_REF)
        fail(p, callee->token, callee->binding ? "local cannot be called" : "parameter cannot be called");
    fail(p, callee->token, "call requires a function value");
}

/* Inspect spread fields once and reuse their source for ordinary call lowering. */
static Member *spread_fields(Parser *p, const Scope *scope, Expr *call)
{
    Expr *source = call->call.arguments;
    if (!call->call.spread_source) {
        resolve(p, scope, source, NULL);
        call->call.spread_source = source;
    }
    Type *type = reflection_type(p, source);
    if (!type->record) fail(p, call->call.spread, "argument spread requires a structure");
    return type->record->fields;
}

static Type *parameter_type(Member *m)
{
    if (m->compile_time) return &meta_type;
    if (m->structure_parameter) return &structure_parameter_type;
    return m->type.resolved;
}

/* A type argument may have pointer, array or variant syntax. Probe only the
   root name here. Resolving array bounds or typeof belongs to the chosen call. */
static bool spells_type(Parser *p, const Scope *scope, Expr *expr)
{
    while (expr->kind == INDEX || postfix_dereference(expr) ||
           (expr->kind == BITWISE && expr->token.kind == '|'))
        expr = expr->kind == DEREFERENCE ? expr->operands.right : expr->operands.left;
    return expr->kind == TYPE_PATTERN || expr->kind == TYPE_OF ||
           named_type_operand(p, scope, expr, NULL) != NULL;
}

static void inspect_overload_input(Parser *p, const Scope *scope, OverloadInput *input, bool accepts_type)
{
    Expr *arg = input->expr;
    if (accepts_type && spells_type(p, scope, arg)) {
        input->type = &meta_type;
        return;
    }
    /* Literals and function names receive their context exactly once, after
       selection. In particular an untyped {} has no standalone type. */
    if (arg->kind == CONSTRUCT && !arg->construct.type.name.text) return;
    if (arg->kind == LITERAL || arg->kind == REAL_LITERAL || arg->kind == WIDE_INTEGER ||
        arg->kind == TEXT_LITERAL || arg->kind == NAME_OF) {
        input->type = arg->kind == NAME_OF ? &text_type : arg->type;
        return;
    }
    Function *f = named_function(p, scope, arg, NULL, NULL);
    if (f && f->overloaded) {
        input->functions = f;
        return;
    }
    resolve(p, scope, arg, NULL);
    input->type = reflection_type(p, arg);
    input->writable = arg->writable;
    arg->overload_input = true;
}

/* Match the scalar conversions accepted by check_type. Target-dependent
   integer width checks are emitted only for the selected declaration. */
static bool scalar_conversion(Type *wanted, Type *found)
{
    const IntegerRange *to = fixed_integer_range(wanted), *from = fixed_integer_range(found);
    if (to && from) return range_fits(from, to);
    if ((native_info(wanted) || wanted == &i64_type) && native_info(found) &&
        !is_float(wanted) && !is_float(found)) return true;
    return (wanted == &i64_type && (found == &bool_type || is_ordinal(found))) ||
           (wanted == &c_int_type && (found == &bool_type || found == &u8_type)) ||
           (is_float(wanted) && is_float(found) && (!single_precision(wanted) || single_precision(found))) ||
           (wanted == &ordinal_type && is_ordinal(found)) || (wanted == &range_type && is_table(found));
}

/* Select a variant alternative without committing conversions while ranking overloads. */
static Type *variant_input(const Expr *expr, Type *wanted, const char **error, bool *retype)
{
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
    if (!member && is_zero_literal(expr)) {
        for (Alternative *a = wanted->alternatives; a; a = a->next) {
            if (!a->type->pointee && !a->type->call_result) continue;
            if (member) {
                *error = "null matches several variant alternatives (give it a pointer type)";
                return NULL;
            }
            member = a->type;
        }
    }
    if (!member && (is_integer_literal(expr) || expr->kind == REAL_LITERAL)) {
        for (Alternative *a = wanted->alternatives; a; a = a->next) {
            if (!native_info(a->type) || (expr->kind == REAL_LITERAL && !is_float(a->type)) ||
                (expr->kind == WIDE_INTEGER && is_float(a->type))) continue;
            const IntegerRange *range = fixed_integer_range(a->type);
            if (range && !literal_fits(expr, range)) continue;
            if (member) {
                *error = "numeric literal matches several types (give it a type)";
                return NULL;
            }
            member = a->type;
        }
        if (member) *retype = true;
    }
    if (!member && variant_contains(wanted, &u8_type) && expr->kind == LITERAL &&
        expr->token.kind == TOK_INTEGER && expr->type == &i64_type) {
        if (literal_fits(expr, fixed_integer_range(&u8_type))) member = &u8_type;
        else *error = "integer literal outside U8 range (0 to 255)";
    }
    return member;
}

static MatchRank overload_rank(const OverloadInput *input, Type *wanted)
{
    if (input->shared) return EXACT;
    Type *found = input->type;
    Expr *arg = input->expr;
    if (input->functions) {
        Function *f = callable_overload(input->functions, wanted);
        if (!f || (f->result.resolved && f->result.resolved != wanted->call_result)) return NO_MATCH;
        if (!f->infers_failures && !same_failures(f->errors, wanted->errors)) return NO_MATCH;
        return EXACT;
    }
    if (!found) {
        if (wanted->record) return CONVERT;
        if (wanted == &structure_parameter_type && arg->construct.items) return EXACT;
        if (wanted->alternatives) {
            unsigned records = 0;
            for (Alternative *a = wanted->alternatives; a; a = a->next)
                records += a->type->record != NULL;
            if (records == 1) return FALLBACK;
        }
        return NO_MATCH;
    }
    if (arg && arg->kind == WIDE_INTEGER && wanted == &i64_type) return NO_MATCH;
    if (found == wanted) return EXACT;
    if (found == &meta_type || wanted == &meta_type) return NO_MATCH;
    if (wanted == &structure_parameter_type) return found->record ? FALLBACK : NO_MATCH;
    if (arg && is_integer_literal(arg) && (native_info(wanted) || wanted == &u8_type)) {
        const IntegerRange *range = fixed_integer_range(wanted);
        if ((range && !literal_fits(arg, range)) || (arg->kind == WIDE_INTEGER && is_float(wanted)))
            return NO_MATCH;
        return CONVERT;
    }
    if (arg && arg->kind == REAL_LITERAL && is_float(wanted)) return CONVERT;
    if (arg && (wanted->pointee || wanted->call_result) && is_zero_literal(arg)) return CONVERT;
    if (arg && (arg->kind == TEXT_LITERAL || arg->kind == NAME_OF) &&
        wanted->pointee == &native_types[N_CHAR].type && wanted->pointer_access == READ_POINTER)
        return CONVERT;
    if (wanted->pointee) {
        Type *element = found->element ? found->element : found->pointee;
        bool writable = found->element ? input->writable : found->pointer_access == WRITE_POINTER;
        if (!accepts_pointee(wanted, element) || (wanted->pointer_access == WRITE_POINTER && !writable))
            return NO_MATCH;
        if (wanted->pointee != element) return FALLBACK;
        if (found->element && writable == (wanted->pointer_access == WRITE_POINTER)) return EXACT;
        return CONVERT;
    }
    if (wanted->alternatives) {
        if (found->alternatives) {
            for (Alternative *a = found->alternatives; a; a = a->next)
                if (!variant_contains(wanted, a->type)) return NO_MATCH;
            return FALLBACK;
        }
        Expr projection = {.kind = FIELD, .type = found, .writable = input->writable};
        const char *error;
        bool retype = false;
        return variant_input(arg ? arg : &projection, wanted, &error, &retype) ? FALLBACK : NO_MATCH;
    }
    int64_t key;
    if (wanted->keys && is_ordinal(found) && arg && known_integer(arg, &key) &&
        range_slot(wanted->keys, key, NULL)) return CONVERT;
    if (found->pending_contract && wanted->call_result && found->call_result == wanted->call_result &&
        same_parameters(found->parameters, wanted->parameters)) return CONVERT;
    return scalar_conversion(wanted, found) ? CONVERT : NO_MATCH;
}

static Function *select_parameter_types(Parser *p, const Scope *scope, Expr *call, Function *first,
                                        Member *fields)
{
    OverloadCandidate *choices = NULL;
    for (Function *f = first; f; f = f->next_overload) {
        if (f->arity != first->arity) continue;
        OverloadCandidate *c = &allocate(p)->candidate;
        *c = (OverloadCandidate){f, f->parameters, choices};
        choices = c;
    }
    OverloadInput *inputs = NULL, **tail = &inputs;
    Expr *arg = call->call.arguments;
    for (Member *m = first->parameters; m; m = m->next) {
        OverloadInput *in = *tail = &allocate(p)->overload_input;
        in->shared = true;
        bool accepts_type = false;
        for (OverloadCandidate *c = choices; c; c = c->next) {
            in->shared &= parameter_type(c->parameter) == parameter_type(m);
            accepts_type |= c->parameter->compile_time;
            c->parameter = c->parameter->next;
        }
        if (fields) {
            in->type = field_type(p, arg->type->record, fields);
            in->writable = arg->writable && fields->writable;
            fields = fields->next;
        } else {
            in->expr = arg;
            if (!in->shared) inspect_overload_input(p, scope, in, accepts_type);
            arg = arg->next_argument;
        }
        in->best = NO_MATCH;
        tail = &in->next;
    }
    /* Among viable declarations the winner must match every argument at
       least as well as every competitor. Parameter order never breaks a tie. */
    for (OverloadCandidate **link = &choices; *link;) {
        OverloadCandidate *c = *link;
        Member *param = c->function->parameters;
        OverloadInput *in = inputs;
        while (in && overload_rank(in, parameter_type(param)) != NO_MATCH) {
            in = in->next;
            param = param->next;
        }
        if (in) {
            *link = c->next;
        } else {
            param = c->function->parameters;
            for (in = inputs; in; in = in->next, param = param->next) {
                MatchRank rank = overload_rank(in, parameter_type(param));
                if (rank < in->best) in->best = rank;
            }
            link = &c->next;
        }
    }
    Function *winner = NULL;
    for (OverloadCandidate *c = choices; c; c = c->next) {
        Member *param = c->function->parameters;
        OverloadInput *in = inputs;
        while (in && overload_rank(in, parameter_type(param)) == in->best) {
            in = in->next;
            param = param->next;
        }
        if (in) continue;
        if (winner) {
            winner = NULL;
            break;
        }
        winner = c->function;
    }
    if (winner) return winner;
    char message[192];
    snprintf(message, sizeof message, choices ? "ambiguous overload for '%.*s'; give an argument an explicit type" :
                                               "no overload matches the argument types for '%.*s'",
             (int)(first->name.length < 100 ? first->name.length : 100), first->name.text);
    fail(p, call->call.callee->token, message);
}

static Function *call_overload(Parser *p, const Scope *scope, Expr *call, Function *first)
{
    size_t count = 0;
    Member *fields = call->call.spread.kind ? spread_fields(p, scope, call) : NULL;
    if (call->call.spread.kind)
        count = member_count(fields);
    else
        for (Expr *arg = call->call.arguments; arg; arg = arg->next_argument) ++count;
    Function *f = select_arity(p, first, count, call->call.callee->token);
    return f->typed_overload ? select_parameter_types(p, scope, call, f, fields) : f;
}

static void resolve_arguments(Parser *p, const Scope *scope, Expr *call, Member *param)
{
    if (call->call.spread.kind) {
        if (!call->call.spread_source) resolve(p, scope, call->call.arguments, NULL);
        return;
    }
    for (Expr *arg = call->call.arguments; arg; arg = arg->next_argument) {
        if (!param) fail(p, arg->token, "too many arguments");
        if (arg->overload_input)
            arg->expected = param->type.resolved;
        else if (!param->structure_parameter)
            resolve(p, scope, arg, param->type.resolved);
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

/* Publish each (function, payload, kind) once, including the explicit promises.
   Drain after all call sites are bound so recursive and forward edges are complete. */
static void queue_failure(Parser *p, Function *owner, FailureSpec *error)
{
    error->owner = owner;
    error->next_pending = p->pending_failures;
    p->pending_failures = error;
}

static void record_failure(Parser *p, FailureScope *scope, Type *type, bool panic, Token where)
{
    for (; scope; scope = scope->outer) {
        Expr *call = scope->protected_call;
        if (call) {
            if (panic && call->call.failure_suffix == '?') {
                call->call.argument_panic_bypasses_handlers = true;
                continue;
            }
            for (MatchArm *arm = call->call.handlers->arms; arm; arm = arm->next)
                if (!arm->labels || arm->input_type == type) {
                    arm->handles_failure = true;
                    return;
                }
        } else {
            Function *f = scope->function;
            if (has_failure(f->errors, type, panic)) return;
            if (!f->explicit_throws) {
                FailureSpec *error = &allocate(p)->failure_spec;
                error->type.resolved = type;
                error->panic = panic;
                error->next = f->errors;
                f->errors = error;
                queue_failure(p, f, error);
                return;
            }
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

static void propagate_contracts(Parser *p)
{
    while (p->pending_failures) {
        FailureSpec *error = p->pending_failures;
        p->pending_failures = error->next_pending;
        for (FailureSite *edge = error->owner->failure_callers; edge; edge = edge->next) {
            Expr *call = edge->expr;
            p->file = call->file;
            propagate_call_failure(p, call, error);
        }
    }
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

static void resolve_signature(Parser *p, Function *f)
{
    for (Member *m = f->parameters; m; m = m->next) {
        if (m->compile_time || m->structure_parameter) continue;
        check_fixed_signature(p, f, &m->type);
        resolve_storage_type(p, &m->type);
        check_writable_type(p, &m->type, m->writable);
        if (m->writable && m->type.resolved->pointee)
            fail(p, m->name, "rebinding pointer parameters is not supported yet");
    }
    check_fixed_signature(p, f, &f->result);
    resolve_declared_type(p, &f->result, FUNCTION_RESULT);
    for (FailureSpec *m = f->errors; m; m = m->next) {
        check_fixed_signature(p, f, &m->type);
        resolve_type(p, &m->type, NULL);
    }
    check_declared_failures(p, f->errors);
    if (f->generic) return;
    for (FailureSpec *m = f->errors; m; m = m->next)
        queue_failure(p, f, m);
}

/* Keep type operands out of the runtime argument list, preserving value argument order. */
static Member *collect_type_arguments(Parser *p, const Scope *scope, Expr *call, Function *definition)
{
    bool spread = call->call.spread.kind != 0;
    Member *field = spread ? spread_fields(p, scope, call) : NULL;
    Member *types = NULL, **tail = &types;
    Expr **at = &call->call.arguments;
    for (Member *m = definition->parameters; m; m = m->next) {
        Expr *arg = *at;
        if (spread ? !field : !arg) fail(p, call->token, "too few arguments");
        if (m->compile_time || m->structure_parameter) {
            Token spelling = {.text = ""};
            Type *type;
            if (m->compile_time) {
                if (spread) fail(p, call->call.spread, "a structure cannot supply compile-time Type arguments");
                type = type_value(p, scope, arg, &spelling, true);
                if (!type) fail(p, arg->token, "expected a type for this Type argument");
                if (!spelling.text) spelling.text = "";
            } else {
                if (spread) {
                    type = field_type(p, arg->type->record, field);
                } else {
                    if (!arg->overload_input) resolve(p, scope, arg, NULL);
                    type = reflection_type(p, arg);
                }
                if (!type->record) fail(p, arg->token, "Structure parameter requires a structure value");
            }
            Member *bound = *tail = &allocate(p)->member;
            bound->name = m->name;
            bound->compile_time = m->compile_time;
            bound->structure_parameter = m->structure_parameter;
            bound->type = (TypeRef){.name = spelling, .resolved = type};
            tail = &bound->next;
        }
        if (spread) field = field->next;
        else if (m->compile_time) *at = arg->next_argument;
        else at = &arg->next_argument;
    }
    if (spread ? field != NULL : *at != NULL)
        fail(p, spread ? call->call.spread : (*at)->token, "too many arguments");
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

static Function *specialize(Parser *p, const Scope *scope, Expr *call, Function *definition)
{
    Member *types = collect_type_arguments(p, scope, call, definition);
    GenericBody *body = definition->generic;
    for (Function *f = body->instances; f; f = f->next_instance) {
        Member *a = f->type_arguments, *b = types;
        while (a && a->type.resolved == b->type.resolved && same_name(a->type.name, b->type.name)) {
            a = a->next;
            b = b->next;
        }
        if (!a) return f;
    }
    if (++p->instance_depth > MAX_DEPTH)
        fail(p, call->token, "Type instantiation is too deeply nested");
    SourceFile *caller = p->file;
    const Scope *caller_types = p->type_scope;
    p->type_scope = NULL;
    p->file = definition->file;
    Function *f = &allocate(p)->function;
    f->file = p->file;
    f->name = definition->name;
    f->type_arguments = types;
    f->instance_id = ++p->next_instance_id;
    f->result = definition->result;
    f->explicit_throws = definition->explicit_throws;
    f->infers_failures = definition->infers_failures;
    f->next_instance = body->instances;
    body->instances = f; /* Recursive calls reuse this specialization. */
    append_instance(p->file, f);
    Member **param = &f->parameters;
    for (Member *m = definition->parameters; m; m = m->next) {
        if (m->compile_time) continue;
        *param = &allocate(p)->member;
        **param = *m;
        if (m->structure_parameter)
            (*param)->type.resolved = find_member(types, m->name)->type.resolved;
        param = &(*param)->next;
    }
    *param = NULL;
    FailureSpec **error = &f->errors;
    for (FailureSpec *e = definition->errors; e; e = e->next) {
        *error = &allocate(p)->failure_spec;
        (*error)->type = e->type;
        (*error)->panic = e->panic;
        queue_failure(p, f, *error);
        error = &(*error)->next;
    }

    p->token = body->first;
    p->lexer = body->lexer;
    p->parsing_types = types;
    parse_callable_body(p, &f->body, f->name, body->indent, 1, "expected an indented function body", false, NULL);
    p->parsing_types = NULL;
    resolve_type_names(p);
    finish_lambdas(p, f->instance_id);

    FailureScope *outer = p->failures;
    InitDependencies *init = p->init;
    bool unevaluated = p->unevaluated;
    p->unevaluated = false;
    p->init = p->unit->program.initializers ? &f->init : NULL;
    p->failures = failure_scope(p, f, NULL);
    resolve_body(p, &f->body, (Scope){.function = f}, f->result.resolved, f->result.resolved != &void_type);
    p->failures = outer;
    p->init = init;
    p->unevaluated = unevaluated;
    p->file = caller;
    p->type_scope = caller_types;
    --p->instance_depth;
    return f;
}

static void resolve_handlers(Parser *p, const Scope *scope, Expr *call, Type *result)
{
    Match *handlers = call->call.handlers;
    for (MatchArm *arm = handlers->arms; arm; arm = arm->next) {
        Expr *label = arm->labels;
        arm->outer_local_id = p->next_local_id;
        if (arm->guard || (label && (label->kind != TYPE_PATTERN || label->next_argument)))
            fail(p, arm->token, "expected one exception structure type or '_' per handler");
        if (label) {
            resolve_storage_type(p, &label->pattern);
            arm->input_type = label->pattern.resolved;
            if (!arm->input_type->record) fail(p, arm->token, "exception handlers require a structure type");
            for (MatchArm *old = handlers->arms; old != arm; old = old->next)
                if (old->input_type == arm->input_type) fail(p, arm->token, "duplicate exception handler");
        }
        Scope nested = {.function = scope->function, .parent = scope};
        if (arm->lambda) nested = (Scope){0}; /* Same noncapturing parameter scope as match arms. */
        if (arm->parameter) {
            Statement *param = arm->parameter;
            if (!label) fail(p, param->name, "use a typed handler to bind the exception payload");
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
        resolve_body(p, &arm->body, nested, result, !call->discarded);
    }
    resolve_body(p, &handlers->cleanup, (Scope){.function = scope->function, .parent = scope}, NULL, false);
}

/* Bind names and contextual types. The return value identifies literal arithmetic. */
static bool resolve(Parser *p, const Scope *scope, Expr *expr, Type *expected)
{
    expr->file = p->file;
    expr->unevaluated = p->unevaluated;
    expr->module_init = p->init && p->init->order;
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
            fail(p, expr->token, "function must end with an expression that produces a value");
        block->expected = void_body ? &void_type : expected;
        ReturnBlock *outer_block = p->return_block;
        p->return_block = block;
        resolve_body(p, &block->body, *scope, block->expected, !void_body);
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
    case RAISE:
        expr->raised.scope = p->failures;
        resolve(p, scope, expr->raised.payload, NULL);
        expr->type = expected ? expected : &never_type;
        if (!p->unevaluated) {
            if (!p->unit->program.exception_slots)
                fail(p, expr->token, "raising a failure requires exception storage (--exception-slots is zero)");
            p->unit->program.raises = true;
        }
        break;
    case ASSOCIATED:
        if (!resolve_table_constant(p, expr))
            fail(p, expr->token, "unknown range member after '$'");
        constant = expr->kind == LITERAL;
        break;
    case NAME_OF: {
        Expr *operand = expr->memory.operand;
        if (operand->kind != NAME_REF && operand->kind != FIELD && operand->kind != TYPE_OF)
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
        Scope lambda = {.function = f, .parent = scope};
        InitDependencies *outer = p->init;
        p->init = p->unit->program.initializers ? &f->init : NULL;
        FailureScope *outer_failures = p->failures;
        p->failures = failure_scope(p, f, NULL);
        resolve_body(p, &f->body, lambda, f->result.resolved, f->result.resolved != &void_type);
        p->init = outer;
        p->failures = outer_failures;
        function_reference(p, expr, f);
        break;
    }
    case ALIGN_OF: case SIZE_OF: case ALLOCATE: case REALLOCATE: {
        Expr *operand = expr->memory.operand;
        Type *object = expr->kind == REALLOCATE ? NULL : memory_operand_type(p, scope, operand);
        if (expr->kind == ALIGN_OF && !object) fail(p, operand->token, "alignof requires a type");
        expr->memory.object = object;
        expr->memory.typed = object != NULL;
        if (object == &meta_type) fail(p, operand->token, "Type has no runtime layout");
        if (opaque_type(object)) fail(p, operand->token, "expected a complete object type");
        if (!object) {
            if (expr->kind == ALLOCATE && expr->memory.count)
                fail(p, operand->token, "counted allocation requires a type");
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
        } else if (expr->kind == REALLOCATE) {
            if (!p->unevaluated) p->unit->program.uses_realloc = true;
            expr->type_source = operand;
        } else {
            if (!p->unevaluated) p->unit->program.uses_alloc = true;
            if (object)
                expr->type = pointer_type(p, object, is_ordinal(object) ? READ_POINTER : WRITE_POINTER, expr->token);
            else expr->type_source = operand;
        }
        break;
    }
    case RELEASE:
        if (!expr->discarded) fail(p, expr->token, "free does not produce a value");
        if (!p->unevaluated) p->unit->program.uses_free = true;
        resolve(p, scope, expr->memory.operand, NULL);
        expr->type = &void_type;
        break;
    case TYPE_EQUALITY:
        abort(); /* Created during resolution and folded after contract inference. */
    case FIELDS_OF:
        fail(p, expr->token, "fieldsof requires a for loop");
    case TYPE_OF:
        fail(p, expr->token, "Type cannot be used as a runtime value");
    case TYPE_PATTERN:
        fail(p, expr->token, "expected a value, got a type");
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
                if (a != b && (a->pending_contract || b->pending_contract)) {
                    expr->kind = TYPE_EQUALITY;
                    expr->type_equality.left = a;
                    expr->type_equality.right = b;
                    expr->type_equality.next = p->type_comparisons;
                    p->type_comparisons = expr;
                    break;
                }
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
            left_operand->kind == REAL_LITERAL || is_integer_literal(left_operand) ? context : NULL);
        bool right = resolve(p, scope, right_operand,
            !shift_operator(expr->token) && (right_operand->kind == REAL_LITERAL || is_integer_literal(right_operand)) ? context : NULL);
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
        resolve_name(p, scope, expr);
        constant = expr->kind == LITERAL;
        break;
    case ARRAY_LITERAL: {
        Expr *first = expr->array.items;
        if (!first)
            fail(p, expr->token, "zero-length arrays are not supported yet");
        Type *element = expected ? expected->element : NULL;
        if (expected && !element && !expected->alternatives) {
            element = expected->pointee;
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
        if (expr->kind == INDEX)
            resolve(p, scope, expr->operands.right, &i64_type);
        expr->type_source = expr->operands.left;
        break;
    case ADDRESS_OF:
    case DEREFERENCE:
        resolve(p, scope, expr->operands.right, NULL);
        expr->type_source = expr->operands.right;
        break;
    case FIELD: {
        Statement *global = NULL;
        Function *f = named_function(p, scope, expr, NULL, &global);
        if (global) {
            bind_storage(expr, global);
            break;
        }
        if (f) {
            function_reference(p, expr, f);
            break;
        }
        resolve(p, scope, expr->operands.left, NULL);
        expr->type_source = expr->operands.left;
        break;
    }
    case ASSIGN: {
        Expr *target = expr->operands.left;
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
                } else if (label->kind == TYPE_PATTERN &&
                           (label->pattern.pointers || label->pattern.qualifiers || !resolve_table_constant(p, label))) {
                    resolve_storage_type(p, &label->pattern);
                    label->type = label->pattern.resolved;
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
            Scope arm_scope = arm->lambda ? (Scope){0} : nested;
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
        Type *cast_type = pointer_cast_target(p, scope, callee);
        Function *f = cast_type ? NULL : named_function(p, scope, callee, &cast_type, NULL);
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
        FailureScope *outer = p->failures;
        expr->call.failure_scope = expr->call.handlers ? failure_scope(p, NULL, expr) : outer;
        Type *result;
        Member *parameters;
        if (f) {
            p->failures = expr->call.failure_scope;
            if (f->overloaded) f = call_overload(p, scope, expr, f);
            if (f->generic) f = specialize(p, scope, expr, f);
            p->failures = outer;
            expr->call.target = f;
            parameters = f->parameters;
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
            parameters = signature->parameters;
            result = signature->call_result;
        }
        if (expr->call.handlers) {
            if (result || expr->discarded) resolve_handlers(p, scope, expr, result);
            else defer_inputs(p, expr, scope);
        }
        p->failures = expr->call.failure_scope;
        resolve_arguments(p, scope, expr, parameters);
        p->failures = outer;
        break;
    }
    }
    if (expr->kind == NAME_REF && !expr->writable)
        for (const Scope *s = scope; s && s->function == scope->function; s = s->parent)
            if (s->condition && refine_name(expr, s->condition, s->condition_true))
                break;
    if (!p->unevaluated && p->init && (expr->kind == CALL ||
        (expr->kind == NAME_REF && expr->binding && expr->binding->init.order))) {
        if (expr->kind == NAME_REF && p->init->order && expr->binding->init.order >= p->init->order)
            fail(p, expr->token, "module binding used before initialization");
        expr->next_init_use = p->init->uses;
        p->init->uses = expr;
    }
    bool ready = true;
    if (expr->type_source) {
        TypeSources sources = type_dependencies(expr);
        for (Expr *source; (source = next_source(&sources)); )
            if (!source->type_known) {
                ready = false;
                break;
            }
        expr->type = ready ? evaluate_type(p, expr) : NULL;
    }
    expr->type_known = ready;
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

/* While the failure set is unknown, differing parameter or result types
   already prove that a function cannot match a particular callable pattern. */
static bool could_match_callable(Type *pattern, Type *subject)
{
    if (type_pattern_covers(pattern, subject)) return true;
    if (!subject->pending_contract || !subject->call_result) return false;
    if (pattern->alternatives) {
        for (Alternative *a = pattern->alternatives; a; a = a->next)
            if (could_match_callable(a->type, subject)) return true;
        return false;
    }
    return pattern->call_result && same_parameters(pattern->parameters, subject->parameters) &&
           (pattern->call_result == subject->call_result || subject->call_result->pending_contract);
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
    if (!matched && source->pending_contract) {
        BranchTypes remaining = {0};
        for (Alternative *a = source->alternatives; a; a = a->next)
            if (!could_match_callable(tested, a->type))
                add_branch_type(p, &remaining, a->type, expr->token);
        if (remaining.first) return joined_type(p, &remaining);
    }
    Type *fallback = matched ? tested : source;
    Type *remaining = NULL;
    for (Alternative *a = source->alternatives; a; a = a->next) {
        if (type_pattern_covers(tested, a->type) != matched) continue;
        if (remaining) return fallback;
        remaining = a->type;
    }
    return remaining ? remaining : fallback;
}

static Type *evaluate_type(Parser *p, Expr *expr)
{
    p->file = expr->file;
    if (p->has_pending_contracts) {
        TypeSources inputs = type_sources(expr);
        expr->pending_type_test = false;
        for (Expr *source; (source = next_source(&inputs)); )
            expr->pending_type_test |= source->pending_type_test;
    }
    if (expr->kind == RESULT_BLOCK || infers_branch_type(expr)) {
        BranchTypes types = {0};
        collect_sources(p, &types, expr);
        Type *type = joined_type(p, &types);
        if (type == &never_type && expr->kind == CONDITIONAL && !expr->branch->no.first &&
            !retains_condition(expr)) {
            Expr *context = expr->branch->zero_context;
            if (context) return context->type ? context->type : &never_type;
            if (expr->contains_return) return &i64_type;
        }
        return type;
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
    } else if (expr->kind == ALLOCATE) {
        expr->memory.object = type;
        type = pointer_type(p, type, is_ordinal(type) ? READ_POINTER : WRITE_POINTER, expr->token);
    } else if (expr->kind == FUNCTION_REF) {
        type = function_type(p, expr->function, type);
    } else if (expr->kind == CALL && !expr->call.target) {
        Type *signature = checked_callable(p, expr->call.callee);
        if (type->alternatives) {
            BranchTypes results = {0};
            for (Alternative *a = type->alternatives; a; a = a->next)
                add_branch_type(p, &results, a->type->call_result, expr->token);
            type = joined_type(p, &results);
        } else type = signature->call_result;
        if (type == &void_type && !expr->discarded)
            fail(p, expr->token, "a Void call does not produce a value");
    } else if (expr->kind == NAME_REF && expr->tested) {
        expr->pending_type_test |= type->pending_contract;
        type = refined_type(p, expr, type);
    } else if (expr->kind == ARITHMETIC || expr->kind == BITWISE) {
        type = arithmetic_type(p, expr);
    } else if (expr->kind == CONDITIONAL && expr->branch->scalar_operand && alternative_value(expr)) {
        type = common_scalar_type(p, expr->token, body_result(&expr->branch->yes), alternative_value(expr));
    } else if (expr->kind == ARRAY_LITERAL) {
        type = array_type(p, type, expr->array.length, expr->token);
    } else if (expr->kind == ADDRESS_OF) {
        Expr *target = expr->operands.right;
        Expr *base = storage_base(target);
        if (base->kind == HEADER_VALUE)
            fail(p, expr->token, "cannot take the address of a C header value");
        if (base->kind == INDEX && is_table(base->operands.left->type))
            fail(p, expr->token, "cannot take the address of a range lookup");
        if (base->kind != NAME_REF && base->kind != DEREFERENCE && base->kind != INDEX)
            fail(p, expr->token, "taking the address of a temporary is not supported yet");
        if (type->element)
            fail(p, expr->token, "pointers to whole arrays are not supported yet");
        type = pointer_type(p, type, target->writable ? WRITE_POINTER : READ_POINTER, expr->token);
    } else if (expr->kind == ITER_VALUE || (is_table(type) &&
               (expr->kind == INDEX || expr->kind == ITER_ELEMENT))) {
        if (!is_table(type))
            fail(p, expr->token, "key/value iteration requires a range table");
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
        if (!type->element)
            fail(p, expr->token, expr->expected ? "reference iteration requires an array" :
                                                  "'in' iteration requires an array or range table");
        type = expr->expected ? expr->expected : type->element;
    } else if (expr->kind == DEREFERENCE || (expr->kind == INDEX && type->pointee)) {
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
            fail(p, expr->token, "indexing requires an array, pointer, or range table");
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
            fail(p, expr->token, "unknown structure field");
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
        /* Preserve the I64 default for recursion with no concrete base type.
           An implicit zero on a recursive return path also needs this seed. */
        if (untyped_call) {
            untyped_call->type = &i64_type;
            continue;
        }
        for (Inference *f = first; f != after; f = f->next) {
            Expr *e = f->expr;
            if (e->kind == CONDITIONAL && e->contains_return && e->type == &never_type &&
                e->branch->zero_context && e->branch->zero_context->type == &never_type) {
                e->branch->zero_context = NULL;
                changed = true;
            }
        }
        if (!changed) break;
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
    InitDependencies *init = p->init;
    FailureScope *failures = p->failures;
    ReturnBlock *returns = p->return_block;
    bool unevaluated = p->unevaluated;
    p->unevaluated = false;
    p->return_block = NULL;
    p->file = f->file;
    p->init = p->unit->program.initializers ? &f->init : NULL;
    p->failures = failure_scope(p, f, NULL);
    resolve_body(p, &f->body, (Scope){.function = f}, f->result.resolved, f->result.resolved != &void_type);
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
            if (!expr->file || (!expr->type_source && expr->kind != RESULT_BLOCK))
                fail(p, expr->token, "reflection needs a known type; annotate the function result");
            Inference *f = &allocate(p)->inference;
            ++index;
            *f = (Inference){.expr = expr, .sources = type_dependencies(expr), .index = index,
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
static Body repeat_field_body(Parser *p, FieldLoop *fields)
{
    p->token = fields->first;
    p->lexer = fields->lexer;
    p->parsing_types = fields->type_arguments;
    ReturnBlock extra = {0};
    ReturnBlock *owner = p->return_block;
    p->return_block = owner ? &extra : NULL;
    Body body = {0};
    parse_suite(p, &body, fields->indent, 1, "expected an indented for body");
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
    if (!type->record) fail(p, source->token, "fieldsof requires a structure value");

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
    FieldBody **tail = &fields->bodies;
    for (Member *m = type->record->fields; m; m = m->next) {
        Statement *alias = &allocate(p)->statement;
        alias->name = iterator->name;
        alias->local_id = ++p->next_local_id;
        alias->type = (TypeRef){.name = iterator->name, .resolved = field_type(p, type->record, m)};
        alias->writable = source->writable && m->writable;
        alias->field_alias = true;
        alias->expr = node(p, FIELD, iterator->name);
        alias->expr->operands.field = m;
        alias->expr->operands.left = base;
        alias->expr->type = alias->type.resolved;
        FieldBody *copy = *tail = &allocate(p)->field_body;
        copy->body = m == type->record->fields ? loop->body : repeat_field_body(p, fields);
        Scope nested = {.parent = scope, .function = scope->function, .locals = alias};
        resolve_body(p, &copy->body, nested, NULL, false);
        tail = &copy->next;
    }
}

static void resolve_loop(Parser *p, const Scope *scope, Loop *loop)
{
    Scope nested = {.parent = scope, .function = scope->function};
    ForLoop *iteration = loop->iteration;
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
        resolve(p, scope, loop->precondition, &condition_context);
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
    for (Statement *s = body->first; s; s = s->next) {
        scope.current = s;
        if (s->init.order) p->init = &s->init;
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
        }
        if (s->name.text && !s->init.order && !s->dimensions && !s->type.qualifiers &&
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
        if (!s->init.order)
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
            if (!s->init.order) {
                s->previous_binding = scope.locals;
                scope.locals = s;
            }
        }
    }
    if (use_result && !result && (scope.parent || scope.function)) {
        Token where = body->last->loop ? body->last->loop->keyword :
                      body->last->name.text ? body->last->name : body->last->expr->token;
        fail(p, where, is_function_scope(&scope) ? "function must end with an expression that produces a value" :
             "conditional branch must end with a value");
    }
    for (Statement *s = body->first; s; s = s->next)
        if (s->name.text && !s->init.order)
            warn_unused_local(p, s, "unused local");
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
    if (!type->pointee) {
        snprintf(buf, size, "%s%.*s", writable ? "~" : "",
                 (int)(type->name.length < size ? type->name.length : size), type->name.text);
        return;
    }
    const char *suffix = writable ? "~@" : "@";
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
    if (scalar_conversion(wanted, found)) return;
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
    if (found->call_result && wanted->call_result) {
        if (found->call_result == wanted->call_result && same_parameters(found->parameters, wanted->parameters))
            fail(p, where, "incompatible function signature (throws contracts differ)");
        fail(p, where, "incompatible function signature");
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
        const char *error = "value does not match any variant alternative";
        bool retype = false;
        Type *member = variant_input(expr, wanted, &error, &retype);
        if (!member) fail(p, expr->token, error);
        if (retype) expr->type = member;
        if (member == &i64_type) check_type(p, expr->token, member, expr->type);
        expr->injection = member;
        return;
    }
    int64_t key;
    if (wanted->keys && is_ordinal(expr->type) && known_integer(expr, &key) &&
        range_slot(wanted->keys, key, NULL))
        return;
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
    if (left->type->call_result || right->type->call_result) {
        if (is_zero_literal(left)) return right->type;
        if (is_zero_literal(right) || left->type == right->type) return left->type;
        if (left->type->pending_contract || right->type->pending_contract) {
            BranchTypes choices = {.first = left->type};
            add_branch_type(p, &choices, right->type, op);
            return joined_type(p, &choices);
        }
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

static void check_spread(Parser *p, Expr *call)
{
    Token where = call->call.spread;
    Expr *source = call->call.arguments;
    if (!source->type->record)
        fail(p, where, "argument spread requires a structure");
    call->call.spread_source = source;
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
        check_value_type(p, arg, arg->expected);
        arg->operands.field = field;
        tail = &arg->next_argument;
        param = param->next;
    }
    if (param)
        fail(p, where, "too few arguments from structure spread");
}

static bool carries_pointer(const Type *type)
{
    if (type->pointee) return true;
    for (Alternative *a = type->alternatives; a; a = a->next)
        if (a->type->pointee) return true;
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
typedef enum { RETURN_VALUE, MODULE_STORE, THROWN_PAYLOAD, HANDLER_RESULT } EscapeKind;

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
        bool aggregate = kind != RETURN_VALUE && (e->type->record || e->type->element);
        if (aggregate && (e->kind == CONSTRUCT || e->kind == ARRAY_LITERAL)) {
            Expr *item = e->kind == CONSTRUCT ? e->construct.items : e->array.items;
            for (; item; item = item->next_argument)
                if (carries_pointer(item->type) || item->type->element || item->type->record)
                    queue_pointer_source(p, &pending, item, 0);
        }
        Type *destination = e->injection ? e->injection : e->expected;
        if (e->type->element && !loads && (kind == RETURN_VALUE || (destination && destination->pointee))) {
            Expr *base = storage_base(e);
            if (kind == HANDLER_RESULT && outlives_handler(base, outer_local_id))
                continue;
            if (base->kind == NAME_REF && base->binding && base->binding->init.order)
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
            if (base->kind == NAME_REF && base->binding && base->binding->init.order)
                continue;
            if (base->kind == NAME_REF && kind == HANDLER_RESULT)
                fail(p, e->token, "handler cannot return the address of a local");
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
        } else if (e->kind == ALLOCATE && !e->memory.typed && loads) {
            queue_pointer_source(p, &pending, e->memory.operand, loads - 1);
        } else if (e->kind == REALLOCATE && loads) {
            queue_pointer_source(p, &pending, e->memory.operand, loads);
        } else if (e->kind == INDEX && e->operands.left->type->pointee) {
            queue_pointer_source(p, &pending, e->operands.left, loads + 1);
        } else if (e->kind == NAME_REF && e->binding && !e->binding->init.order && !e->binding->reassigned) {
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
        } else if (e->kind == ASSIGN) {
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
                    fail(p, label->token, "ordinal is outside the subject's range");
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
            (!expr->expected || (value->type->element && !expr->type->alternatives) || expr->type->element))
            fail(p, value->token, "match arms with different result types need an explicit common result type");
    }
    if (subject->alternatives) {
        for (Alternative *a = subject->alternatives; a; a = a->next)
            check_coverage(p, expr, a->type);
    } else {
        check_coverage(p, expr, subject);
    }
}

/* Visit imports in written order. Collapse declaration cycles before scheduling
   their initializer, so even a back edge can bring an outside dependency first. */
static void order_initializers(Parser *p)
{
    Program *program = &p->unit->program;
    SourceFile **tail = &program->initializers;
    size_t index = 0, order = 0;
    ModuleVisit *parent = NULL, *stack = NULL;
    SourceFile *file = program->files;
    while (file) {
        ModuleVisit *v = file->visit;
        if (!v) {
            file->visit = v = &allocate(p)->module_visit;
            ++index;
            *v = (ModuleVisit){.file = file, .edge = file->imports, .parent = parent,
                               .next = stack, .index = index, .low = index};
            stack = v;
        }
        if (v->edge) {
            SourceFile *dependency = v->edge->source;
            v->edge = v->edge->next;
            if (!dependency->visit) {
                parent = v;
                file = dependency;
            } else if (dependency->visit->complete) {
                file->initializes |= dependency->initializes;
            } else if (dependency->visit->index < v->low) {
                v->low = dependency->visit->index;
            }
            continue;
        }
        if (v->index == v->low) {
            SourceFile *owner = NULL;
            bool initializes = false;
            for (ModuleVisit *m = stack; m != v->next; m = m->next) {
                if (m->file->bindings.first) {
                    if (owner) {
                        char message[256];
                        snprintf(message, sizeof message, "module initialization cycle with %s", owner->path);
                        p->file = m->file;
                        fail(p, m->file->bindings.first->name, message);
                    }
                    owner = m->file;
                }
                initializes |= m->file->initializes;
            }
            if (owner) {
                *tail = owner;
                tail = &owner->next_init;
                for (Statement *s = owner->bindings.first; s; s = s->next)
                    s->init.order = ++order;
            }
            while (stack != v->next) {
                stack->complete = true;
                stack->file->initializes = initializes || owner;
                stack = stack->next;
            }
        }
        parent = v->parent;
        if (parent) {
            if (v->low < parent->low) parent->low = v->low;
            parent->file->initializes |= file->initializes;
        }
        file = parent ? parent->file : NULL;
    }
}

static void queue_init_call(Function **pending, Function *f, Statement *initializer)
{
    if (f->init_visit != initializer && f->init.uses) {
        f->init_visit = initializer;
        f->next_init_check = *pending;
        *pending = f;
    }
}

/* An unknown indirect call can reach any address-taken function with its
   signature. An immutable function binding identifies its target directly. */
static void queue_init_targets(Parser *p, Function **pending, Expr *call, Statement *s)
{
    if (call->call.target) {
        queue_init_call(pending, call->call.target, s);
        return;
    }
    Expr *callee = call->call.callee;
    while (callee->kind == NAME_REF && callee->binding && !callee->writable &&
           !callee->unrefined && callee->binding->expr && callee->binding->expr->type == callee->type)
        callee = callee->binding->expr;
    if (callee->kind == FUNCTION_REF) {
        queue_init_call(pending, callee->function, s);
        return;
    }
    for (SourceFile *file = p->unit->program.files; file; file = file->next)
        for (Function *f = file->functions; f; f = f->next)
            if (f->address_taken && callable_type(p, f->parameters, f->result.resolved, f->errors, NULL) == call->call.callee->type)
                queue_init_call(pending, f, s);
}

static void check_initializers(Parser *p)
{
    Program *program = &p->unit->program;
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        for (Statement *s = file->bindings.first; s; s = s->next) {
            Function *pending = NULL;
            Expr *use = s->init.uses;
            while (use || pending) {
                if (!use) {
                    use = pending->init.uses;
                    pending = pending->next_init_check;
                }
                if (use->kind == NAME_REF) {
                    if (use->binding->init.order >= s->init.order) {
                        p->file = use->file;
                        fail(p, use->token, "module binding used before initialization");
                    }
                } else {
                    queue_init_targets(p, &pending, use, s);
                }
                use = use->next_init_use;
            }
        }
    }
}

/* Implicit dependencies are local namespaces, including inside a barrel.
   An explicit import of the namespace can still publish it from index.at. */
static void bind_package_dependencies(Parser *p)
{
    SourceFile *file = p->file;
    const AtPackage *package = file->package;
    for (size_t i = 0; i < package->dependency_count; ++i) {
        const AtDependency *dep = &package->dependencies[i];
        Token name = {.kind = TOK_NAME, .text = dep->name, .line_start = dep->name,
                      .length = strlen(dep->name), .line = 1};
        SourceFile *index = package_index(p, dep->target, p->token);
        Import *existing = find_import(file, name);
        if (existing && index && existing->file == index && !existing->pending && !existing->selection.text)
            continue;
        if (builtin_type(name) || file_name_taken(file, name)) {
            char message[200];
            snprintf(message, sizeof message, "name conflicts with package dependency '%s'", dep->name);
            fail(p, existing ? existing->name : p->token, message);
        }
        if (!index) continue; /* Files in the package can still be imported directly. */
        Import *import = &allocate(p)->import;
        import->name = name;
        import->implicit = true;
        import->file = import->source = index;
        append_import(file, import);
    }
}

/* An inferred function value carries its declaration until the worklist has
   its complete contract. Then intern its ordinary structural type, including
   when the value is nested in a pointer, array, variant or returned callback. */
static Type *settle_type(Parser *p, Type *type, Token where)
{
    if (!type || !type->pending_contract) return type;
    if (type->settled) return type->settled;
    Type *resolved;
    if (type->call_result) {
        Function *owner = type->contract_owner;
        FailureSpec *errors = owner ? owner->errors : type->errors;
        Type *result = settle_type(p, type->call_result, where);
        resolved = callable_type(p, type->parameters, result, errors, owner && owner->waiting_for_call ? owner : NULL);
    } else if (type->element) {
        resolved = array_type(p, settle_type(p, type->element, where), type->length, where);
    } else if (type->pointee) {
        resolved = pointer_type(p, settle_type(p, type->pointee, where), type->pointer_access, where);
    } else {
        BranchTypes types = {0};
        for (Alternative *a = type->alternatives; a; a = a->next)
            add_branch_type(p, &types, settle_type(p, a->type, where), where);
        resolved = joined_type(p, &types);
    }
    if (!resolved->pending_contract) type->settled = resolved;
    return resolved;
}

static void add_failure_site(Parser *p, FailureSite **list, Expr *expr)
{
    FailureSite *edge = &allocate(p)->failure_caller;
    edge->expr = expr;
    edge->next = *list;
    *list = edge;
}

static void observe_callback(Parser *p, Expr *call)
{
    Type *type = checked_callable(p, call->call.callee);
    Alternative single = {.type = type};
    Alternative *choices = call->call.callee->type->alternatives;
    for (Alternative *a = choices ? choices : &single; a; a = a->next) {
        Function *owner = a->type->contract_owner;
        if (owner) add_failure_site(p, &owner->failure_callers, call);
        FailureSpec *errors = owner ? owner->errors : a->type->errors;
        for (FailureSpec *m = errors; m; m = m->next)
            propagate_call_failure(p, call, m);
    }
}

/* Calls whose target depends on testing an inferred signature need the
   producer's contract first. Its downstream callers must wait with it. */
static void mark_waiting_call(Parser *p, FailureSite **work, Expr *expr)
{
    bool raised = expr->kind == RAISE;
    bool checked_only = raised ? expr->token.kind == TOK_THROW : expr->call.failure_suffix == '?';
    FailureScope *scope = raised ? expr->raised.scope : expr->call.failure_scope;
    while (scope && scope->protected_call) {
        Expr *protected = scope->protected_call;
        if (protected->call.failure_suffix == '!' || checked_only)
            for (MatchArm *arm = protected->call.handlers->arms; arm; arm = arm->next)
                if (!arm->labels) return;
        scope = scope->outer;
    }
    Function *f = scope ? scope->function : NULL;
    if (!f || f->explicit_throws || f->waiting_for_call) return;
    f->waiting_for_call = true;
    for (FailureSite *edge = f->failure_callers; edge; edge = edge->next)
        add_failure_site(p, work, edge->expr);
}

static void settle_callbacks(Parser *p, FailureSite *deferred)
{
    p->contracts_settled = true;
    if (!p->has_pending_contracts) return;
    for (SourceFile *file = p->unit->program.files; file; file = file->next)
        for (Function *f = file->functions; f; f = f->next)
            f->waiting_for_call = false;
    FailureSite *work = deferred;
    while (work) {
        Expr *expr = work->expr;
        work = work->next;
        mark_waiting_call(p, &work, expr);
    }
    for (Structure *s = p->shapes; s; s = s->next)
        for (Member *m = s->fields; m; m = m->next)
            m->type.resolved = settle_type(p, m->type.resolved, m->type.name);
    for (SourceFile *file = p->unit->program.files; file; file = file->next) {
        p->file = file;
        for (Expr *e = file->checks; e; e = e->next_check) {
            e->expected = settle_type(p, e->expected, e->token);
            if (e->pending_type_test || (e->type && e->type->pending_contract)) {
                e->type = settle_type(p, e->type, e->token);
                if (e->type_source) e->type_known = false;
            }
            if (e->kind == ALLOCATE)
                e->memory.object = settle_type(p, e->memory.object, e->token);
        }
    }
}

static bool observe_failure_site(Parser *p, Expr *expr)
{
    bool raised = expr->kind == RAISE;
    Expr *source = raised ? expr->raised.payload : expr->call.callee;
    infer_type(p, source);
    p->file = expr->file;
    if (source->pending_type_test) return false;
    if (raised) {
        Type *error = source->type;
        if (!error->record) fail(p, expr->token, "exception requires a structure payload");
        if (!expr->unevaluated) {
            record_failure(p, expr->raised.scope, error, expr->token.kind == TOK_PANIC, expr->token);
            register_exception(p, error);
        }
    } else {
        observe_callback(p, expr);
    }
    return true;
}

static void infer_contracts(Parser *p)
{
    FailureSite *deferred = NULL;
    for (SourceFile *file = p->unit->program.files; file; file = file->next) {
        for (Expr *e = file->checks; e; e = e->next_check) {
            if (e->kind != RAISE) {
                if (e->kind != CALL || !e->call.failure_suffix || e->unevaluated) continue;
                if (e->call.target) {
                    add_failure_site(p, &e->call.target->failure_callers, e);
                    continue;
                }
            }
            if (!observe_failure_site(p, e)) add_failure_site(p, &deferred, e);
        }
    }
    for (;;) {
        propagate_contracts(p);
        settle_callbacks(p, deferred);
        if (!deferred) return;
        bool progress = false;
        for (FailureSite **link = &deferred; *link; ) {
            if (observe_failure_site(p, (*link)->expr)) {
                *link = (*link)->next;
                progress = true;
            } else {
                link = &(*link)->next;
            }
        }
        if (!progress) {
            p->file = deferred->expr->file;
            fail(p, deferred->expr->token, "recursive callback type test needs an explicit throws contract");
        }
    }
}

static void remove_pending_types(Type **types)
{
    while (*types) {
        if ((*types)->pending_contract) *types = (*types)->next;
        else types = &(*types)->next;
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

static Match *result_arms(const Expr *expr)
{
    if (expr->kind == MATCH) return expr->match;
    if (expr->kind == CALL) return expr->call.handlers;
    return NULL;
}

/* Follow only expressions which can supply the successful function result.
   Assignments in conditions, arguments, cleanup or earlier statements keep
   their ordinary expression semantics. */
static void check_implicit_result(Parser *p, Expr *value)
{
    if (!value) return;
    if (value->kind == ASSIGN)
        fail(p, value->token, "an assignment cannot supply a function result; write the result on its own line");
    if (value->kind == RESULT_BLOCK) {
        TypeSources sources = type_sources(value);
        for (Expr *source; (source = next_source(&sources)); )
            check_implicit_result(p, source);
    } else if (value->kind == CONDITIONAL) {
        check_implicit_result(p, body_result(&value->branch->yes));
        check_implicit_result(p, alternative_value(value));
    } else {
        Match *arms = result_arms(value);
        for (MatchArm *arm = arms ? arms->arms : NULL; arm; arm = arm->next)
            check_implicit_result(p, body_result(&arm->body));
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
        if (file->package) bind_package_dependencies(p);
        if (file->bindings.first) has_initializers = true;
    }
    AT_PHASE(timer, "parse and load imports");
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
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
        /* Aliases and imported types now have their canonical identities. */
        for (Function *f = file->functions; f; f = f->next) {
            if (!f->typed_overload) continue;
            for (Function *other = f->next_overload; other; other = other->next_overload)
                if (other->arity == f->arity && same_parameters(f->parameters, other->parameters))
                    fail(p, other->name, "duplicate function name with identical parameter types");
        }
    }
    AT_PHASE(timer, "resolve imports and declarations");
    if (has_initializers) order_initializers(p);
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        p->file = file;
        resolve_body(p, &file->bindings, (Scope){0}, NULL, false);
    }
    p->init = NULL;
    Type **tail = &program->layouts;
    for (SourceFile *file = program->files; file; file = file->next)
        for (Structure *s = file->structures; s; s = s->next)
            tail = resolve_layout(p, &s->type, s->type.name, tail);
    AT_PHASE(timer, "module initializers and declared layouts");
    for (SourceFile *file = program->files; file; file = file->next) {
        p->file = file;
        for (Structure *s = file->structures; s; s = s->next)
            if (s->native) check_c_callbacks(p, &s->type, s->type.name);
        for (Statement *s = file->header_values.first; s; s = s->next)
            check_c_callbacks(p, s->type.resolved, s->name);
        for (Function *f = file->functions; f; f = f->next) {
            if (!is_external(f)) continue;
            check_c_callbacks(p, f->result.resolved, f->result.name);
            for (Member *m = f->parameters; m; m = m->next)
                check_c_callbacks(p, m->type.resolved, m->type.name);
        }
        for (Function *f = file->functions; f && f->name.kind == TOK_NAME; f = f->next)
            if (!is_external(f) && !f->generic && !f->instance_id)
                bind_function_body(p, f);
        p->init = NULL;
        if (file == program->files)
            program->runtime_exit_check = resolve_body(p, &program->entry, (Scope){0}, &i64_type, true);
    }
    while (p->pending_inputs) {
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
            resolve_arguments(p, input->scope, e, signature->parameters);
        } else {
            resolve(p, input->scope, e->operands.right, assignment_context(p, e));
        }
    }
    AT_PHASE(timer, "resolve bodies and specialize");
    p->unevaluated = false;
    infer_contracts(p);
    while (p->type_comparisons) {
        Expr *e = p->type_comparisons;
        p->type_comparisons = e->type_equality.next;
        p->file = e->file;
        Type *a = settle_type(p, e->type_equality.left, e->token);
        Type *b = settle_type(p, e->type_equality.right, e->token);
        e->kind = LITERAL;
        e->value = (a == b) == (e->token.kind == TOK_EQ);
        e->c_constant = true;
    }
    AT_PHASE(timer, "infer exception contracts");
    for (UnusedLocal *entry = p->unused_locals; entry; entry = entry->next)
        if (!entry->binding->used)
            source_warning(entry->file->path, entry->binding->name, entry->message);
    for (SourceFile *file = program->files; file; file = file->next) {
        for (Import *i = file->imports; i; i = i->next)
            if (!i->used && !i->implicit && !file->barrel && !i->source->initializes)
                source_warning(file->path, i->name, "unused import");
        for (Expr *e = file->checks; e; e = e->next_check) {
            infer_type(p, e);
            p->file = file;
            if ((e->kind == ALLOCATE || e->kind == REALLOCATE) && e->memory.count && !integer_type(e->memory.count->type) &&
                !is_ordinal(e->memory.count->type))
                fail(p, e->memory.count->token, "allocation count must be an integer");
            if (e->kind == RELEASE && !e->memory.operand->type->pointee && !is_zero_literal(e->memory.operand))
                fail(p, e->token, "free requires an object pointer or 0");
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
            if (e->expected)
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
                if (e->type->record || e->type->element)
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
            if (e->kind == ARRAY_LITERAL && (e->overload_input || !e->expected || e->expected->alternatives)) {
                Type *element = e->type->element;
                for (Expr *item = e->array.items; item; item = item->next_argument) {
                    if (element->element && item->type->element && element->length != item->type->length)
                        fail(p, item->token, "inferred array rows must have the same length");
                    if (item->type != element)
                        fail(p, item->token, "inferred array elements must have the same type");
                }
            }
            if (e->kind == CONDITIONAL) {
                if (!e->discarded && !e->branch->no.first && !retains_condition(e) &&
                    needs_initializer(e->type))
                    fail(p, e->token, "this result type requires an explicit else");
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
            Expr *result = body_result(&f->body);
            if (!f->result.resolved)
                f->result.resolved = result->type;
            if (f->result.resolved != &void_type) check_implicit_result(p, result);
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
                if (base->kind == NAME_REF && base->binding && base->binding->init.order)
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
            Match *arms = e->discarded && e->kind == CALL ? NULL : result_arms(e);
            for (MatchArm *arm = arms ? arms->arms : NULL; arm; arm = arm->next)
                check_implicit_result(p, arm->lambda_result);
            if (e->kind == RAISE && !e->unevaluated)
                check_pointer_escape(p, e->raised.payload, THROWN_PAYLOAD, 0);
            if (e->kind == CALL && e->call.handlers && !e->unevaluated) {
                for (MatchArm *arm = e->call.handlers->arms; arm; arm = arm->next) {
                    if (arm->labels && !arm->handles_failure)
                        fail(p, arm->token, "handler cannot match an escaping exception");
                    Expr *value = body_result(&arm->body);
                    if (!e->discarded && (carries_pointer(e->type) || e->type->record))
                        check_pointer_escape(p, value, HANDLER_RESULT, arm->outer_local_id);
                }
            }
            if (e->type == &native_types[N_F32].type) program->uses_f32 = true;
            if (e->type == &native_types[N_F64].type) program->uses_f64 = true;
        }
    }
    AT_PHASE(timer, "check types, calls and escapes");
    check_initializers(p);
    for (SourceFile *file = program->initializers; file; file = file->next_init) {
        p->file = file;
        for (Statement *s = file->bindings.first; s; s = s->next) {
            Type *type = s->type.resolved ? s->type.resolved : s->expr->type;
            if (carries_pointer(type) || type->record || type->element)
                check_pointer_escape(p, s->expr, MODULE_STORE, 0);
        }
    }
    remove_pending_types(&program->callables);
    remove_pending_types(&program->arrays);
    remove_pending_types(&program->variants);
    for (Structure *s = p->shapes; s; s = s->next)
        tail = resolve_layout(p, &s->type, s->type.name, tail);
    for (Type *v = program->variants; v; v = v->next)
        tail = resolve_layout(p, v, v->name, tail);
    for (Type *t = program->arrays; t; t = t->next)
        if (!unsized_array(t))
            tail = resolve_layout(p, t, t->name, tail);
    AT_PHASE(timer, "finalize layouts and initialization");
    return true;
}

Compilation *at_compile(const char *entry_path, const char *const *import_dirs, const AtPackage *package, size_t exception_slots) {
    Compilation *unit = calloc(1, sizeof *unit);
    if (!unit) {
        perror("at: allocating compilation");
        return NULL;
    }
    AT_TIMER(timer);
    unit->program.exception_slots = exception_slots;
    char *path = strdup(entry_path);
    if (!path) {
        perror("at: allocating entry path");
    } else if (load_source(&unit->program, path, NULL, package)) {
        AT_PHASE(timer, "read entry source");
        Parser p = {.unit = unit, .import_dirs = import_dirs, .max_type_depth = text_type.depth};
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
