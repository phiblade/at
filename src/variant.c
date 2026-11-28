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

Type *variant_member(const Type *variant, const Type *value)
{
    Type *same_tag = NULL, *widened = NULL;
    for (Alternative *a = variant->alternatives; a; a = a->next) {
        Type *member = a->type;
        if (member == value)
            return member;
        if (admits(member, value))
            same_tag = member;
        else if (member == &i64_type && (is_ordinal(value) || value == &u8_type || value == &bool_type))
            widened = member;
        else if (member->pointer_access == READ_POINTER && member->pointee == value->pointee)
            widened = member;
    }
    return same_tag ? same_tag : widened;
}
