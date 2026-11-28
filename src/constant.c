#include "program.h"

bool range_slot(const RangeTable *table, int64_t key, size_t *slot)
{
    bool up = table->step > 0;
    if (up ? key < table->start : key > table->start)
        return false;
    uint64_t distance = up ? (uint64_t)key - (uint64_t)table->start :
                             (uint64_t)table->start - (uint64_t)key;
    uint64_t stride = up ? (uint64_t)table->step : 0 - (uint64_t)table->step;
    if (distance % stride || distance / stride >= table->count)
        return false;
    if (slot) *slot = (size_t)(distance / stride);
    return true;
}

/* Only evaluate arithmetic whose result is defined for I64. */
static bool calculate(int op, int64_t a, int64_t b, int64_t *value)
{
    switch (op) {
    case '+':
        if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
            return false;
        *value = a + b;
        break;
    case '-':
        if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
            return false;
        *value = a - b;
        break;
    case '*':
        if (b > 0 && (a > INT64_MAX / b || a < INT64_MIN / b))
            return false;
        if (b < -1 && (a < INT64_MAX / b || a > INT64_MIN / b))
            return false;
        if (b == -1 && a == INT64_MIN)
            return false;
        *value = a * b;
        break;
    case '/': case '%':
        if (b == 0 || (a == INT64_MIN && b == -1))
            return false;
        *value = op == '/' ? a / b : a % b;
        break;
    case TOK_EQ: *value = a == b; break;
    case TOK_NE: *value = a != b; break;
    case TOK_LE: *value = a <= b; break;
    case TOK_GE: *value = a >= b; break;
    case '<': *value = a < b; break;
    case '>': *value = a > b; break;
    default: return false;
    }
    return true;
}

static bool fold_integer(const Expr *expr, int64_t *value, bool require_constant);

static bool unsigned_operation(const Expr *expr, const IntegerRange *range)
{
    return range && !range->min &&
           (expr->kind == BITWISE || expr->kind == INTEGER_CAST || expr->kind == ARITHMETIC);
}

/* A U64 mask or shift may use all 64 bits before yielding a small integer. */
static bool fold_bits(const Expr *expr, uint64_t *value, bool require_constant)
{
    const IntegerRange *range = fixed_integer_range(expr->type);
    if (expr->kind == WIDE_INTEGER) {
        *value = expr->magnitude;
    } else if (expr->kind == NAME_REF && expr->binding && expr->binding->wide_integer_known) {
        *value = expr->binding->wide_integer_value;
    } else if (unsigned_operation(expr, range)) {
        uint64_t a = 0, b;
        if (expr->operands.left && !fold_bits(expr->operands.left, &a, require_constant)) return false;
        if (!fold_bits(expr->operands.right, &b, require_constant)) return false;
        if (expr->kind == INTEGER_CAST) {
            *value = b & range->max;
            return true;
        }
        switch (expr->token.kind) {
        case '!': a = ~b; break;
        case '&': a &= b; break;
        case '|': a |= b; break;
        case '^': a ^= b; break;
        case '+': a += b; break;
        case '-': a -= b; break;
        case '*': a *= b; break;
        case '/': case '%':
            if (!b) return false;
            a = expr->token.kind == '/' ? a / b : a % b;
            break;
        case TOK_SHL: case TOK_SHR:
            if (b >= fixed_integer_width(expr->type)) return false;
            a = expr->token.kind == TOK_SHL ? a << b : a >> b;
            break;
        default: return false;
        }
        *value = a & range->max;
    } else {
        int64_t signed_value;
        if (!fold_integer(expr, &signed_value, require_constant)) return false;
        *value = (uint64_t)signed_value;
    }
    return true;
}

bool known_wide_integer(const Expr *expr, uint64_t *value)
{
    return (unsigned_integer(expr->type) || expr->kind == WIDE_INTEGER) &&
           fold_bits(expr, value, false) && *value > INT64_MAX;
}

static bool fold_signed_shift(const Expr *expr, const IntegerRange *range, int64_t left, int64_t count, int64_t *value)
{
    if (count < 0 || count >= fixed_integer_width(expr->type)) return false;
    if (expr->token.kind == TOK_SHR) {
        if (left < 0 && count != 0) return false; /* The target defines signed right shift. */
        *value = left >> count;
        return true;
    }
    /* Scale in two steps so even -1 << 63 has a representable factor. */
    int64_t partial;
    if (!calculate('*', left, INT64_C(1) << (count / 2), &partial) ||
        !calculate('*', partial, INT64_C(1) << (count - count / 2), value))
        return false;
    return *value >= range->min && *value <= (int64_t)range->max;
}

static bool fold_integer(const Expr *expr, int64_t *value, bool require_constant)
{
    /* Folding native operations with I64 rules would lose their target semantics. */
    const IntegerRange *range = fixed_integer_range(expr->type);
    if (unsigned_operation(expr, range)) {
        uint64_t bits;
        if (!fold_bits(expr, &bits, require_constant) || bits > INT64_MAX) return false;
        *value = (int64_t)bits;
        return true;
    }
    const NativeType *native = native_info(expr->type);
    if (!range && native && expr->type != &c_int_type &&
        (is_float(expr->type) || (expr->kind != LITERAL && expr->kind != NAME_REF && expr->kind != INTEGER_CAST)))
        return false;
    int64_t left = 0, right;
    switch (expr->kind) {
    case LITERAL:
        *value = expr->value;
        return true;
    case INTEGER_CAST: {
        const Expr *arg = expr->operands.right;
        if (!fold_integer(arg, &right, require_constant))
            return false;
        /* Leave target-dependent native widths and signed narrowing to C. */
        if ((range && right >= range->min && right <= (int64_t)range->max) ||
            (native && !range && right >= -127 && right <= 127 &&
             (right >= 0 || (!unsigned_integer(expr->type) && expr->type != &native_types[N_CHAR].type))) ||
            (expr->type == &c_int_type && right >= -32767 && right <= 32767)) {
            *value = right;
            return true;
        }
        return false;
    }
    case NAME_REF:
        if (!expr->binding || !expr->binding->integer_known)
            return false;
        *value = expr->binding->integer_value;
        return true;
    case TYPE_TEST: {
        const Expr *subject = expr->operands.left;
        const Type *tested = expr->operands.right->type;
        if (!subject->type_known || subject->type->alternatives)
            return false;
        bool check_key = is_ordinal(subject->type) && !type_pattern_covers(tested, subject->type);
        if ((require_constant || check_key) && !fold_integer(subject, &left, require_constant))
            return false;
        *value = check_key ? type_pattern_covers_key(tested, left) : type_pattern_covers(tested, subject->type);
        return true;
    }
    case COMPARE: case ARITHMETIC:
        if (expr->operands.left && !fold_integer(expr->operands.left, &left, require_constant))
            return false;
        if (!fold_integer(expr->operands.right, &right, require_constant))
            return false;
        if (!calculate(expr->token.kind, left, right, value)) return false;
        return !range || (*value >= range->min && (*value < 0 || (uint64_t)*value <= range->max));
    case BITWISE:
        if (!range || (expr->operands.left && !fold_integer(expr->operands.left, &left, require_constant)) ||
            !fold_integer(expr->operands.right, &right, require_constant))
            return false;
        if (shift_operator(expr->token)) return fold_signed_shift(expr, range, left, right, value);
        switch (expr->token.kind) {
        case '!': *value = ~right; break;
        case '&': *value = left & right; break;
        case '|': *value = left | right; break;
        case '^': *value = left ^ right; break;
        default: return false;
        }
        return true;
    case LOGICAL_NOT:
        if (!fold_integer(expr->operands.right, &right, require_constant))
            return false;
        *value = !right;
        return true;
    case CONDITIONAL: {
        const Conditional *branch = expr->branch;
        if (!fold_integer(branch->condition, &left, require_constant))
            return false;
        if ((expr->token.kind == TOK_AND && !left) || (expr->token.kind == TOK_OR && left)) {
            *value = left;
            return true;
        }
        const Body *arm = (left || retains_condition(expr)) ? &branch->yes : &branch->no;
        if (!arm->first) {
            *value = 0;
            return true;
        }
        /* A compile-time expression must account for every executed statement. */
        if (require_constant) {
            for (Statement *s = arm->first; s != arm->last; s = s->next)
                if (!s->expr || !fold_integer(s->expr, &right, true))
                    return false;
        }
        const Expr *result = body_result(arm);
        return result && fold_integer(result, value, require_constant);
    }
    default:
        return false;
    }
}

/* Index and step checks can use a known result even if producing it has effects. */
bool known_integer(const Expr *expr, int64_t *value)
{
    return fold_integer(expr, value, false);
}

bool constant_integer(const Expr *expr, int64_t *value)
{
    return fold_integer(expr, value, true);
}
