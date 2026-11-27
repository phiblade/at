#include "program.h"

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

/* Used for range-step diagnostics. Emission still evaluates the source expression. */
bool known_integer(const Expr *expr, int64_t *value)
{
    int64_t left = 0, right;
    switch (expr->kind) {
    case LITERAL:
        *value = expr->value;
        return true;
    case NAME_REF:
        if (!expr->binding || !expr->binding->integer_known)
            return false;
        *value = expr->binding->integer_value;
        return true;
    case COMPARE: case ARITHMETIC:
        if (expr->operands.left && !known_integer(expr->operands.left, &left))
            return false;
        return known_integer(expr->operands.right, &right) &&
               calculate(expr->token.kind, left, right, value);
    case LOGICAL_NOT:
        if (!known_integer(expr->operands.right, &right))
            return false;
        *value = !right;
        return true;
    case CONDITIONAL: {
        const Conditional *branch = expr->branch;
        if (!known_integer(branch->condition, &left))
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
        const Expr *result = body_result(arm);
        return result && known_integer(result, value);
    }
    default:
        return false;
    }
}
