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
typedef struct RangeTable RangeTable;
typedef struct RangeEntry RangeEntry;
typedef enum { NO_POINTER, READ_POINTER, WRITE_POINTER } PointerAccess;

typedef struct Alternative {
    struct Type *type;
    struct Alternative *next;
} Alternative;

typedef struct Type {
    Token name;
    Structure *record;
    struct TypeAlias *native_decl; /* Opaque typedef supplied by a native header. */
    RangeTable *keys;    /* Ordinals known to belong to this table. */
    RangeTable *table;   /* A range descriptor with a known shape. */
    Alternative *alternatives;
    struct Type *call_result; /* Non-null for a function pointer. */
    struct Member *parameters;
    struct FailureSpec *errors; /* Checked and panic entries of a callable type. */
    Function *closure; /* Concrete literal whose captured values form this type. */
    size_t callable_id;
    size_t variant_id;
    uint64_t link_id; /* Cached structural hash during separate emission. */
    size_t depth; /* Structural nesting of array, pointer, and variant types. */
    unsigned tag;
    bool custom_layout;
    bool visiting, complete, checked_c_abi;
    struct Type *next_layout;
    struct Type *element; /* For arrays. Length zero marks an inferred-length annotation. */
    struct Type *pointee;
    PointerAccess pointer_access;
    struct Type *slice; /* For slices, the pointer type of the items field. */
    struct Type *slice_layout; /* Writable slice whose C structure both permissions share. */
    int64_t length;
    size_t array_id;
    struct Type *next;
} Type;

static inline bool unsized_array(const Type *type) {
    return type && type->element && !type->length;
}

extern Type i64_type, never_type;
extern Type bool_type;
extern Type ordinal_type, range_type, u8_type, rune_type, text_type, void_type;
static inline bool structure_type(const Type *t) {
    return t && t->record && !t->slice;
}
static inline bool borrows_items(const Type *t) {
    return t && (t->pointee || t->slice);
}
static inline bool opaque_type(const Type *t) {
    return t && (t == &void_type || t->native_decl);
}
static inline bool accepts_pointee(const Type *pointer, const Type *element) {
    return element && (pointer->pointee == element || pointer->pointee == &void_type);
}
enum NativeKind {
    N_CHAR, N_SCHAR, N_UCHAR, N_SHORT, N_USHORT, N_INT, N_UINT,
    N_LONG, N_ULONG, N_LLONG, N_ULLONG, N_SIZE, N_PTRDIFF,
    N_I8, N_I16, N_I32, N_U16, N_U32, N_U64, N_FLOAT, N_DOUBLE, N_F32, N_F64, N_COUNT
};
enum { RANGE_INTEGER = 1, RANGE_BOOL = 2, RANGE_TEXT = 4, RANGE_ALL = 7,
       TAG_ORDINAL = 8, TAG_BYTE, TAG_RUNE, TAG_NATIVE, TAG_TABLE = TAG_NATIVE + N_COUNT, TAG_FIRST_USER };

typedef struct {
    int64_t min;
    uint64_t max;
} IntegerRange;

typedef struct {
    Type type;
    const char *at_name, *c_name;
    const char *minimum, *maximum; /* Limits from the target C headers for integer types. */
    IntegerRange fixed; /* Nonzero maximum for exact-width integers. */
} NativeType;
extern NativeType native_types[N_COUNT];
const IntegerRange *fixed_integer_range(const Type *type);
unsigned fixed_integer_width(const Type *type);
static inline bool range_fits(const IntegerRange *from, const IntegerRange *to) {
    return from && to && from->min >= to->min && from->max <= to->max;
}
static inline const NativeType *native_info(const Type *t) {
    return t && t->tag >= TAG_NATIVE && t->tag < TAG_TABLE ? &native_types[t->tag - TAG_NATIVE] : NULL;
}
#define c_int_type (native_types[N_INT].type)
#define c_float_type (native_types[N_FLOAT].type)
#define c_double_type (native_types[N_DOUBLE].type)
static inline bool is_float(const Type *t) { return t && t->tag >= TAG_NATIVE + N_FLOAT && t->tag < TAG_TABLE; }
static inline bool single_precision(const Type *t) { return t == &c_float_type || t == &native_types[N_F32].type; }
static inline bool unsigned_integer(const Type *t) {
    const NativeType *n = native_info(t);
    return t == &u8_type || (n && n->minimum && n->minimum[0] == '0');
}
static inline bool is_ordinal(const Type *t) { return t == &ordinal_type || t->keys; }
static inline bool is_table(const Type *t) { return t == &range_type || t->table; }

/* In source order, starting with the pointer closest to the named type. */
typedef struct PointerLayer {
    PointerAccess access;
    bool slice; /* Written '[]@'. */
    struct PointerLayer *next;
} PointerLayer;

typedef struct NamePart {
    Token name;
    struct NamePart *next;
} NamePart;

typedef struct TypeRef {
    struct TypeRef *next;
    Token name;
    NamePart *qualifiers;
    struct Member *type_argument; /* Lexical type parameter in a specialized body. */
    PointerLayer *pointers;
    Type *resolved;
} TypeRef;

typedef struct TypeAlias {
    Token name;
    SourceFile *file;
    TypeRef target;
    Type *resolved;
    SourceFile *value_file; /* For an alias of a named value, not a type. */
    Token value_name;
    bool callable;
    struct Member *parameters, *pending_parameter;
    struct FailureSpec *errors, *pending_error;
    TypeRef *pending; /* Next dependency while resolving the declaration. */
    struct TypeAlias *parent, *next;
} TypeAlias;

/* Innermost dimension first, so T[rows][cols] wraps T in cols, then rows. */
typedef struct ArrayDimension {
    struct Expr *length;
    struct ArrayDimension *outer;
} ArrayDimension;

typedef struct Member {
    Token name;
    TypeRef type;
    union {
        TypeAlias *callback; /* Inline signature on a value parameter. */
        struct Expr *type_query; /* A type query in an explicit type argument. */
    };
    ArrayDimension *dimensions;
    bool writable, compile_time, structure_parameter;
    bool variadic; /* Written 'T...': a slice of the remaining arguments. */
    struct Statement *initial; /* Declared default of a structure field, evaluated as module data. */
    struct Expr *fill; /* Value for an omitted field that is not all zero. */
    struct Member *next;
} Member;

typedef struct FailureSpec {
    TypeRef type;
    bool panic;
    struct FailureSpec *next;
} FailureSpec;

struct Structure {
    Type type;
    SourceFile *file;
    Member *fields;
    size_t shape_id; /* Private C tag for an inferred structure. */
    bool positional;
    bool parameter_list; /* Positional fields that can be filled through fieldsof. */
    bool native; /* The C header supplies the layout and field names. */
    bool needs_initializer;
    bool defaults_known, has_defaults; /* Here or in a field stored by value. */
    Structure *next;
};

typedef enum { LITERAL, WIDE_INTEGER, REAL_LITERAL, NAME_REF, FUNCTION_REF, CALL, NUMERIC_CAST, POINTER_CAST, ARITHMETIC, BITWISE, COMPARE, LOGICAL_NOT, ASSIGN, CONSTRUCT, FIELD, CONDITIONAL,
               ARRAY_LITERAL, INDEX, SLICE, ITER_ELEMENT, DEREFERENCE, ADDRESS_OF, MATCH,
               TABLE_REF, ASSOCIATED, TEXT_LITERAL, TYPE_PATTERN, TYPE_TEST, ITER_VALUE,
               FILL, RETURN, JUMP, ASSERT, RESULT_BLOCK, RAISE, REALLOCATE, SIZE_OF, ALIGN_OF, TYPE_OF, PARAMS_OF, NAME_OF, FIELDS_OF, HEADER_VALUE, STATIC_DECAY, STATIC_VARIANT } ExprKind;

typedef struct Capture {
    struct Expr *source;
    size_t index;
    struct Capture *next;
} Capture;

typedef struct NativeCallback {
    struct Expr *call, *argument;
    Type *signature;
    size_t id, slots;
    struct NativeCallback *next;
} NativeCallback;

typedef struct Expr {
    ExprKind kind;
    Token token;
    unsigned height;
    unsigned static_nodes; /* Descendants when a reduced module value is expanded inline. */
    bool contains_assignment;
    bool contains_call, contains_return;
    bool contains_jump; /* A break or continue can leave this expression. */
    bool missing_return; /* This callable tail is only valid for Void. */
    bool grouped;
    bool handles_failure; /* This handler label matches an escaping exception. */
    size_t temporary;
    size_t array_backing; /* Backing for a borrowed array that outlives the generated expression. */
    size_t known_slot; /* One plus a statically known range-table index. */
    SourceFile *file;
    Type *type;
    struct Expr *type_source; /* First dependency for type inference. */
    struct Expr *second_type_source;
    struct Inference *inference; /* Active frame for a forward type dependency. */
    struct Expr *next_check;
    struct PointerOrigin *return_checks;
    Type *expected;
    NativeCallback *native_callback; /* Adapt this argument at a native call boundary. */
    Type *injection; /* Destination alternative selected by a contextual conversion. */
    bool module_init; /* Checked in a module initializer, where array literals have static backing. */
    bool unevaluated; /* Inside a sizeof operand. */
    bool discarded;
    bool type_known;
    bool c_constant; /* Can be emitted as a C constant expression. */
    bool truth_test, i64_operands;
    bool through_slice; /* This slice expression reads its pointer and count from another slice. */
    bool loop_source; /* A reference loop checks its permissions against this value. */
    bool writable;
    Token label; /* Field label of a named member, or the source text of an assertion. */
    Member *generic_arguments; /* Explicit type arguments on a function call or reference. */
    struct Expr *next_argument;
    union {
        int64_t value;
        uint64_t magnitude;
        struct {
            Function *function;
            struct Expr *capture_values; /* Captured constants in a reduced module initializer. */
        };
        struct {
            struct Statement *binding; /* NULL for a parameter. */
            Member *type_argument; /* Lexical Type operand. */
            Capture *capture; /* Read-only field of the current closure. */
            struct Expr *unrefined; /* Original name whose storage a narrowed read uses. */
            Type *tested; /* Set when refinement depends on the subject's inferred type. */
            bool matched;
            Token local_path_head; /* First segment of an inferred file namespace. */
        };
        struct Conditional *branch;
        struct Match *match;
        struct ReturnBlock *result_block;
        struct { struct Expr *value, *next; struct ReturnBlock *target; } returned;
        RangeTable *range;
        struct { RangeEntry *entry; SourceFile *associated_file; };
        TypeRef pattern;
        struct {
            struct Expr *payload;
            struct FailureScope *scope;
            Type *wrapper; /* Selected by a handler, with the caught exception as its cause. */
        } raised;
        struct { struct Expr *operand, *count; Type *object; bool typed; } memory;
        struct { TypeRef type; struct Expr *items; } construct;
        struct { struct Expr *items; int64_t length; } array;
        struct { Token spelling; int64_t length; } text;
        struct {
            struct Expr *callee;
            Token spread;
            struct Expr *spread_source; /* Shared base of the checked field arguments. */
            Function *target, *owner;
            struct Loop *loop; /* Innermost repeating context within the caller. */
            struct Expr *next_caller; /* Incoming direct calls, for native callback bounds. */
            int failure_suffix; /* '?', '!', or zero for an ordinary call. */
            bool argument_panic_bypasses_handlers;
            struct Match *handlers;
            struct Expr *arguments;
            struct FailureScope *failure_scope;
        } call;
        struct {
            struct Expr *left, *right;
            struct Expr *stop; /* Exclusive end of a slice. */
            Member *field;
            struct Initialization *ready; /* Deferred initializers released by this fill. */
            struct Expr *next_fill;
        } operands;
    };
} Expr;

static inline const Type *size_operand(const Expr *expr)
{
    return expr->memory.typed ? expr->memory.object : expr->memory.operand->type;
}

/* Inline projections share their base's storage; pointer indexing starts a new one. */
static inline Expr *storage_base(Expr *expr)
{
    while (expr->kind == FIELD || (expr->kind == INDEX && expr->operands.left->type->element))
        expr = expr->operands.left;
    return expr;
}

struct RangeEntry {
    Token name;
    int64_t key;
    Expr *value;
    size_t slot;
    struct RangeEntry *next;
};

struct RangeTable {
    SourceFile *file;
    Type key_type, table_type;
    Type *value_type;
    int64_t start, step;
    size_t count, id;
    RangeEntry *entries;
    RangeTable *next;
};

bool range_slot(const RangeTable *table, int64_t key, size_t *slot);
unsigned value_tag(const Type *type);
Type *variant_pointer(const Type *variant, const Type *element, PointerAccess access);
Type *variant_slice(const Type *variant, const Type *element, PointerAccess access);
Type *variant_member(const Type *variant, const Type *value);
bool variant_contains(const Type *variant, const Type *value);
bool type_pattern_covers(const Type *pattern, const Type *type);
bool type_pattern_overlaps(const Type *pattern, const Type *subject);
bool type_pattern_covers_key(const Type *pattern, int64_t key);
typedef struct VariantConversion {
    Type *from, *to;
    struct VariantConversion *next;
} VariantConversion;

typedef struct Placeholder {
    Expr *use;
    struct Statement *slot;
    bool declares;
    struct Placeholder *next;
} Placeholder;

typedef struct Initialization {
    struct Statement *target;
    struct Initialization *next;
} Initialization;

typedef struct Statement {
    Token name; /* Present for a storage declaration. */
    Expr *expr; /* Expression or initializer. NULL for a loop. */
    struct Loop *loop;
    struct Statement *next;
    struct Statement *previous_binding;
    size_t local_id;
    bool used;
    TypeRef type;
    bool reassigned;
    bool field_alias; /* expr is a resolved projection into the loop source. */
    Member *type_value; /* Read-only compile-time Type binding. */
    bool header_value; /* Read the expression supplied by a native header. */
    ArrayDimension *dimensions;
    bool writable;
    bool integer_known, wide_integer_known, float_known;
    bool module_storage, reducing;
    SourceFile *module; /* Linkage owner for separately compiled storage. */
    Placeholder *inputs;
    bool delayed, placeholder;
    Expr *fills; /* All possible sources for a placeholder, including branch alternatives. */
    Expr *static_value;
    union { int64_t integer_value; uint64_t wide_integer_value; double float_value; };
    const Expr *constant_initializer; /* Read-only local with a target C integer constant. */
} Statement;

static inline const Expr *integer_constant_source(const Expr *expr) {
    if (expr->c_constant || expr->kind == WIDE_INTEGER) return expr;
    if (expr->kind == NAME_REF && !expr->unrefined && expr->binding)
        return expr->binding->constant_initializer;
    return NULL;
}

typedef struct {
    Statement *first;
    Statement *last;
} Body;

/* Collect callable exits and apply the result conversion at the lexical boundary. */
typedef struct ReturnBlock {
    Body body;
    bool needs_result_annotation;
    Expr *sites;
    TypeRef declared; /* Optional result annotation on an inline arm lambda. */
    Type *expected;
} ReturnBlock;

static inline bool transfers_control(const Expr *expr) {
    return expr->kind == RAISE || expr->kind == RETURN || expr->kind == JUMP;
}

typedef struct {
    Statement variable; /* Initializer is the range start or the current array element. */
    Statement *value_variable; /* Second binding in a range-table iteration. */
    Expr *stop; /* Present for integer ranges. */
    Expr *step;
    bool runtime_step_check;
} ForLoop;

typedef struct FieldBody {
    Body body;
    struct FieldBody *next;
} FieldBody;

typedef struct {
    Token first;
    Lexer lexer;
    ptrdiff_t indent;
    Member *type_arguments;
    Body storage; /* One pointer to the source lvalue, or one owned temporary. */
    Function *lambdas; /* Keep the first expansion private until a field exists. */
    FieldBody *bodies;
} FieldLoop;

typedef struct Loop {
    Token keyword;
    struct Loop *outer;
    Expr *precondition; /* For do/while, the body's final expression supplies the test. */
    ForLoop *iteration;
    FieldLoop *fields;
    Body body;
    Token first_continue; /* Absent when no path skips the rest of the body. */
    bool breaks;
} Loop;

typedef struct Conditional {
    Body binding; /* Optional read-only declaration scoped to the condition and both arms. */
    Expr *condition;
    bool scalar_operand; /* An operator expects a numeric or pointer value from either arm. */
    /* For and/or, yes evaluates the RHS and the other path retains the LHS. */
    Body yes;
    Body no;
} Conditional;

typedef struct MatchArm {
    Token token;
    Expr *labels; /* NULL for the wildcard. */
    Alternative *caught_types; /* Concrete failures that can reach this handler. */
    Expr *guard;
    bool lambda;
    Expr *lambda_result; /* Original tail, before any declared result conversion. */
    size_t outer_local_id; /* Last local allocated before a handler's bindings. */
    Statement *parameter;
    Type *input_type; /* Common narrowed type of this arm's patterns. */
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
    return last && !last->name.text && last->expr && last->expr->kind != ASSERT ? last->expr : NULL;
}

/* A named block that only a test build of its own file compiles. */
typedef struct Test {
    Token name; /* Quoted text. */
    Token first; /* The body's tokens run from here to the end pointer. */
    Lexer lexer;
    const char *end;
    Body body;
    struct Test *next;
} Test;

struct Function {
    Token name; /* The opening parenthesis for an anonymous function. */
    SourceFile *file;
    Member *parameters;
    Member *generic_parameters; /* Type parameters introduced by <T, ...>. */
    struct GenericBody *generic;
    Member *type_arguments;
    Function *next_instance;
    size_t instance_id;
    TypeRef result;
    FailureSpec *errors;
    FailureSpec *written_errors; /* What the body may raise, when errors was widened. */
    Function *adapters; /* Versions with a wider contract, linked by next_instance. */
    Function *adapts; /* The function an adapter calls. */
    bool widened; /* errors came from a callable type that allows more failures. */
    Body body;
    struct Function *next;
    struct Capture *captures;
    Type *closure_type;
    struct GenericBody *callable_body; /* Source retained for concrete callback parameters. */
    bool body_bound;
    struct Expr *unbounded_entry; /* Thin function pointer or C callback registration. */
    struct Expr *callers;
    size_t invocations;
    bool counting, registers_callback; /* Reverse walk from a captured native registration. */
    bool deferred; /* No emitted caller in this translation unit. */
    bool unevaluated_lambda;
    bool has_placeholders;
    bool variadic; /* The last parameter is variadic. */
    bool c_variadic; /* An external declaration ending in '...'. */
    bool interface_decl, used_in_initializer;
    const char *result_site, *arrow, *body_end; /* Preserve source signatures in .ati files. */
};

static inline FailureSpec *body_failures(const Function *f) {
    return f->widened ? f->written_errors : f->errors;
}

static inline bool is_external(const Function *f) { return !f->body.first; }

static inline Member *call_parameters(const Expr *call) {
    return call->call.target ? call->call.target->parameters : call->call.callee->type->parameters;
}

typedef struct Import {
    Token name;
    SourceFile *owner, *file;
    SourceFile *source; /* Direct edge, even after resolving a re-export. */
    Token member; /* Empty for a namespace. Otherwise a declaration in file. */
    NamePart *pending; /* Module path through public namespace aliases. */
    Token selection; /* Optional public name after the colon. */
    struct Import *parent; /* While resolving a chain of re-exports. */
    Token sole_path; /* Quoted path when this is its only name, without 'as'. */
    bool path_import;
    bool used;
    struct Import *next;
} Import;

typedef enum { C_NONE, C_STDIO, C_STDLIB, C_CTYPE, C_STRING, C_ERRNO, C_MATH, C_HEADER_COUNT } CHeader;
typedef struct {
    const char *module, *header;
} CHeaderBinding;
extern const CHeaderBinding c_bindings[C_HEADER_COUNT];

struct SourceFile {
    const char *source_root;
    char *absolute_directory; /* Cached for imports that ascend directories. */
    const struct AtPackage *package;
    char *path;
    char *text;
    dev_t device;
    ino_t inode;
    dev_t directory_device;
    ino_t directory_inode;
    size_t id;
    CHeader c_header;
    Token native_header;
    bool package_root, has_value_aliases, has_explicit_imports, path_imports;
    bool separate, imported, interface_file, raises;
    Function *functions; /* Named declarations first, then this file's lambda expressions. */
    Function **function_tail; /* Append instantiated bodies after source declarations. */
    Structure *structures;
    TypeAlias *aliases;
    Expr *checks;
    Test *tests;
    Import *imports;
    Import *last_import;
    Body bindings;
    Body header_values; /* Declarations with no At storage or initializer. */
    SourceFile *next_init;
    struct ModuleVisit *visit;
    SourceFile *next;
};

static inline bool has_header(const SourceFile *file)
{
    return file->c_header || file->native_header.text;
}

typedef struct {
    SourceFile *files; /* The entry file is first. */
    SourceFile *last_file;
    bool separate, library;
    bool testing; /* Run the first file's tests and check assertions. */
    bool entry_module; /* The first file holds declarations, as an imported file does. */
    Body entry;
    SourceFile *initializers;
    Body static_backings; /* Storage for array literals borrowed by module pointers. */
    Type *layouts; /* By-value dependencies precede their containing aggregates. */
    Type *variants;
    Type *callables; /* Dependency-first for C typedef declarations. */
    VariantConversion *conversions;
    NativeCallback *native_callbacks;
    Type *arrays;
    RangeTable *tables;
    Alternative *exception_types;
    size_t exception_slots;
    bool raises;
    bool uses_range_type;
    bool c_headers[C_HEADER_COUNT];
    bool uses_realloc;
    bool uses_f32, uses_f64;
    uint32_t native_integer_inputs[N_COUNT];
    uint32_t widen_to_i64; /* Native types whose full range must fit I64 on the target. */
    bool runtime_exit_check;
    bool runtime_step_check;
} Program;

bool write_interface(FILE *out, const SourceFile *file);
bool set_unit_identity(SourceFile *file);
void stabilize_layouts(Program *program);
void emit_program(FILE *out, Program *program);
void emit_table_initializer(FILE *out, const RangeTable *table);
void emit_tables(FILE *out, const Program *program);
void emit_text(FILE *out, Token text);
void emit_member_text(FILE *out, const RangeEntry *entry);
void emit_integer(FILE *out, int64_t value);
bool known_integer(const Expr *expr, int64_t *value);
bool known_truth(const Expr *expr, int64_t *truth);
bool known_integer_order(const Expr *left, const Expr *right, int *order);
bool known_float(const Expr *expr, double *value);
/* Truncated magnitude is magnitude * 2^shift. A negative shift means nonfinite. */
int float_integer_magnitude(double value, uint64_t *magnitude);
bool known_wide_integer(const Expr *expr, uint64_t *value);
bool constant_integer(const Expr *expr, int64_t *value);
/* Takes ownership of path, including on failure or a cache hit. */
SourceFile *load_source(Program *program, char *path, bool *missing, const struct AtPackage *package, const char *source_root);
SourceFile *find_input(const Program *program, const struct stat *info);
void free_sources(Program *program);

#endif
