#include "program.h"

/* Native At spellings select a representation here. The C spelling always
   identifies the declared target ABI type. */
#define NATIVE(kind, at, abi, c, low, high) \
    [kind] = {{.name = {.text = abi, .length = sizeof(abi) - 1}, .tag = TAG_NATIVE + kind}, at, c, low, high}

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
    NATIVE(N_FLOAT, "Float", "CFloat", "float", NULL, NULL),
    NATIVE(N_DOUBLE, "Double", "CDouble", "double", NULL, NULL),
    NATIVE(N_F32, NULL, "F32", "float", NULL, NULL),
    NATIVE(N_F64, NULL, "F64", "double", NULL, NULL),
};
