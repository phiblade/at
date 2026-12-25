#include "program.h"

/* A refined ordinal has the ordinal tag. Its numeric value determines membership. */
unsigned value_tag(const Type *type)
{
    if (type == &i64_type) return RANGE_INTEGER;
    if (type == &bool_type) return RANGE_BOOL;
    if (type == &text_type) return RANGE_TEXT;
    if (type == &u8_type) return TAG_BYTE;
    if (is_ordinal(type)) return TAG_ORDINAL;
    if (is_table(type)) return TAG_TABLE;
    return type->tag;
}

static bool admits(const Type *member, const Type *value)
{
    return member == value || (member == &ordinal_type && is_ordinal(value)) ||
           (member == &range_type && is_table(value));
}

bool variant_contains(const Type *variant, const Type *value)
{
    for (Alternative *a = variant->alternatives; a; a = a->next)
        if (admits(a->type, value))
            return true;
    return false;
}

/* Type patterns use tag identity and ordinal membership. A variant pattern
   accepts any of its alternatives without applying assignment conversions. */
bool type_pattern_covers(const Type *pattern, const Type *type)
{
    return admits(pattern, type) || variant_contains(pattern, type);
}

bool type_pattern_overlaps(const Type *pattern, const Type *subject)
{
    if (subject->alternatives) {
        for (Alternative *a = subject->alternatives; a; a = a->next)
            if (type_pattern_overlaps(pattern, a->type)) return true;
        return false;
    }
    if (pattern->alternatives) {
        for (Alternative *a = pattern->alternatives; a; a = a->next)
            if (type_pattern_overlaps(a->type, subject)) return true;
        return false;
    }
    return admits(pattern, subject) || (is_ordinal(pattern) && is_ordinal(subject));
}

bool type_pattern_covers_key(const Type *pattern, int64_t key)
{
    if (is_ordinal(pattern))
        return !pattern->keys || range_slot(pattern->keys, key, NULL);
    for (Alternative *a = pattern->alternatives; a; a = a->next)
        if (type_pattern_covers_key(a->type, key)) return true;
    return false;
}

/* Prefer a typed pointer over Void@, then preserve the source's write access. */
Type *variant_pointer(const Type *variant, const Type *element, PointerAccess access)
{
    Type *best = NULL;
    for (Alternative *a = variant->alternatives; a; a = a->next) {
        Type *t = a->type;
        if (!accepts_pointee(t, element) || (t->pointer_access == WRITE_POINTER && access == READ_POINTER))
            continue;
        if (!best || (best->pointee != element && t->pointee == element) ||
            (best->pointee == t->pointee && t->pointer_access == access))
            best = t;
    }
    return best;
}

Type *variant_slice(const Type *variant, const Type *element, PointerAccess access)
{
    Type *best = NULL;
    for (Alternative *a = variant->alternatives; a; a = a->next) {
        const Type *items = a->type->slice;
        if (!items || items->pointee != element ||
            (items->pointer_access == WRITE_POINTER && access == READ_POINTER)) continue;
        if (!best || items->pointer_access == access) best = a->type;
    }
    return best;
}

Type *variant_member(const Type *variant, const Type *value)
{
    if (value->slice) return variant_slice(variant, value->slice->pointee, value->slice->pointer_access);
    if (value->pointee) return variant_pointer(variant, value->pointee, value->pointer_access);
    Type *same_tag = NULL, *widened = NULL;
    Type *fixed = NULL;
    bool ambiguous = false;
    const IntegerRange *from = fixed_integer_range(value);
    for (Alternative *a = variant->alternatives; a; a = a->next) {
        Type *member = a->type;
        if (member == value)
            return member;
        if (admits(member, value))
            same_tag = member;
        else if (member == &i64_type && (is_ordinal(value) || value == &u8_type || value == &bool_type ||
                                         (!from && native_info(value) && !is_float(value))))
            widened = member;
        else if (range_fits(from, fixed_integer_range(member))) {
            if (fixed) ambiguous = true;
            fixed = member;
        }
        else if (member == &c_double_type && value == &c_float_type)
            widened = member;
        else if (member == &c_int_type && !widened && (value == &u8_type || value == &bool_type))
            widened = member;
    }
    if (same_tag || widened) return same_tag ? same_tag : widened;
    return ambiguous ? NULL : fixed;
}
