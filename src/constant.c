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

/* The array length and index evaluator consumes I64. Keep signed narrowing
   with a target-defined result and unsigned values above INT64_MAX for C. */
static bool fold_unsigned(uint64_t magnitude, const IntegerRange *range, int64_t *value)
{
    magnitude &= range->max;
    if (magnitude > INT64_MAX) return false;
    *value = (int64_t)magnitude;
    return true;
}

static bool fold_integer(const Expr *expr, int64_t *value, bool require_constant)
{
    /* Folding native operations with I64 rules would lose their target semantics. */
    const IntegerRange *range = fixed_integer_range(expr->type);
    if (!range && native_info(expr->type) && expr->type != &c_int_type)
        return false;
    int64_t left = 0, right;
    switch (expr->kind) {
    case LITERAL:
        *value = expr->value;
        return true;
    case INTEGER_CAST: {
        const Expr *arg = expr->operands.right;
        if (range && range->min == 0 && arg->kind == WIDE_INTEGER)
            return fold_unsigned(arg->magnitude, range, value);
        if (!fold_integer(arg, &right, require_constant))
            return false;
        if (range && range->min == 0)
            return fold_unsigned((uint64_t)right, range, value);
        /* Leave target-dependent native widths and signed narrowing to C. */
        if ((range && right >= range->min && right <= (int64_t)range->max) ||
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
        if (range && range->min == 0) {
            uint64_t a = (uint64_t)left, b = (uint64_t)right;
            switch (expr->token.kind) {
            case '+': return fold_unsigned(a + b, range, value);
            case '-': return fold_unsigned(a - b, range, value);
            case '*': return fold_unsigned(a * b, range, value);
            }
        }
        if (!calculate(expr->token.kind, left, right, value)) return false;
        return !range || (*value >= range->min && (*value < 0 || (uint64_t)*value <= range->max));
    case BITWISE:
        if (!range || (expr->operands.left && !fold_integer(expr->operands.left, &left, require_constant)) ||
            !fold_integer(expr->operands.right, &right, require_constant))
            return false;
        switch (expr->token.kind) {
        case '!': *value = ~right; break;
        case '&': *value = left & right; break;
        case '|': *value = left | right; break;
        case '^': *value = left ^ right; break;
        default: return false;
        }
        return range->min < 0 || fold_unsigned((uint64_t)*value, range, value);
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
