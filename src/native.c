#include "program.h"

/* Native At spellings select a representation here. The C spelling always
   identifies the declared target ABI type. */
#define SCALAR(kind, at, abi, c, low, high) \
    .type = {.name = {.text = abi, .length = sizeof(abi) - 1}, .tag = TAG_NATIVE + kind}, \
    .at_name = at, .c_name = c, .minimum = low, .maximum = high
#define NATIVE(kind, at, abi, c, low, high) [kind] = {SCALAR(kind, at, abi, c, low, high)}
#define FIXED(kind, spelling, c, low, high) \
    [kind] = {SCALAR(kind, NULL, spelling, #c, #low, #high), .fixed = {low, high}}

NativeType native_types[N_COUNT] = {
    NATIVE(N_CHAR, "Char", "CChar", "char", "CHAR_MIN", "CHAR_MAX"),
    NATIVE(N_SCHAR, "SChar", "CSChar", "signed char", "SCHAR_MIN", "SCHAR_MAX"),
    NATIVE(N_UCHAR, "UChar", "CUChar", "unsigned char", "0", "UCHAR_MAX"),
    NATIVE(N_SHORT, "Short", "CShort", "short", "SHRT_MIN", "SHRT_MAX"),
    NATIVE(N_USHORT, "UShort", "CUShort", "unsigned short", "0", "USHRT_MAX"),
    NATIVE(N_INT, "Int", "CInt", "int", "INT_MIN", "INT_MAX"),
    NATIVE(N_UINT, "UInt", "CUInt", "unsigned int", "0", "UINT_MAX"),
    NATIVE(N_LONG, "Long", "CLong", "long", "LONG_MIN", "LONG_MAX"),
    NATIVE(N_ULONG, "ULong", "CULong", "unsigned long", "0", "ULONG_MAX"),
    NATIVE(N_LLONG, "LongLong", "CLongLong", "long long", "LLONG_MIN", "LLONG_MAX"),
    NATIVE(N_ULLONG, "ULongLong", "CULongLong", "unsigned long long", "0", "ULLONG_MAX"),
    NATIVE(N_SIZE, NULL, "CSize", "size_t", "0", "SIZE_MAX"),
    NATIVE(N_PTRDIFF, NULL, "CPtrDiff", "ptrdiff_t", "PTRDIFF_MIN", "PTRDIFF_MAX"),
    FIXED(N_I8, "I8", int8_t, INT8_MIN, INT8_MAX),
    FIXED(N_I16, "I16", int16_t, INT16_MIN, INT16_MAX),
    FIXED(N_I32, "I32", int32_t, INT32_MIN, INT32_MAX),
    FIXED(N_U16, "U16", uint16_t, 0, UINT16_MAX),
    FIXED(N_U32, "U32", uint32_t, 0, UINT32_MAX),
    FIXED(N_U64, "U64", uint64_t, 0, UINT64_MAX),
    NATIVE(N_FLOAT, "Float", "CFloat", "float", NULL, NULL),
    NATIVE(N_DOUBLE, "Double", "CDouble", "double", NULL, NULL),
    NATIVE(N_F32, NULL, "F32", "float", NULL, NULL),
    NATIVE(N_F64, NULL, "F64", "double", NULL, NULL),
};

const IntegerRange *fixed_integer_range(const Type *type)
{
    static const IntegerRange byte = {0, UINT8_MAX}, integer = {INT64_MIN, INT64_MAX};
    if (type == &u8_type) return &byte;
    if (type == &i64_type) return &integer;
    const NativeType *n = native_info(type);
    return n && n->fixed.max ? &n->fixed : NULL;
}

unsigned fixed_integer_width(const Type *type)
{
    const IntegerRange *range = fixed_integer_range(type);
    if (!range) return 0;
    unsigned width = range->min < 0;
    for (uint64_t bits = range->max; bits; bits >>= 1) ++width;
    return width;
}
