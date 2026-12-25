
//
// @author hxAri (hxari)
// @create 2026-12-21 00:00
// @github https://github.com/uranite-lang/uranite
//
// Real C11 shared-library fixture for the FFI test suite. Built as
// build/liburanite-ffi-test.so and loaded through the Uranite FFI runtime.
//
// Uranite Copyright (c) 2025 - hxAri <hxari@proton.me>
// Uranite Licence under GNU General Public Licence v3
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// any later version.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

typedef struct FfiTestPair {
    int32_t first;
    int32_t second;
} FfiTestPair;

int32_t ffi_test_global_counter = 5;
FfiTestPair ffi_test_global_pair = { 3, 4 };

int32_t ffi_test_add_i32( int32_t left, int32_t right ) {
    return left + right;
}

double ffi_test_scale_f64( double value, double factor ) {
    return value * factor;
}

int32_t ffi_test_read_counter( void ) {
    return ffi_test_global_counter;
}

int32_t ffi_test_sum_pair( FfiTestPair pair ) {
    return pair.first + pair.second;
}

typedef struct FfiTestI64Pair {
    int64_t left;
    int64_t right;
} FfiTestI64Pair;

FfiTestI64Pair ffi_test_make_i64_pair( int64_t left, int64_t right ) {
    FfiTestI64Pair pair = { left, right };
    return pair;
}

int64_t ffi_test_sum_i64_pair( FfiTestI64Pair pair ) {
    return pair.left + pair.right;
}

int64_t ffi_test_register_pressure( int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, FfiTestI64Pair pair, int64_t f ) {
    return a + b + c + d + e + pair.left + pair.right + f;
}

typedef struct FfiTestDoubles {
    double left;
    double right;
} FfiTestDoubles;

double ffi_test_sse_pressure( double a, double b, double c, double d, double e, double f, double g, FfiTestDoubles pair, double h ) {
    return a + b + c + d + e + f + g + pair.left + pair.right + h;
}

typedef struct FfiTestMixed {
    int32_t code;
    double weight;
} FfiTestMixed;

FfiTestMixed ffi_test_make_mixed( int32_t code, double weight ) {
    FfiTestMixed value = { code, weight };
    return value;
}

double ffi_test_mixed_weight( FfiTestMixed value ) {
    return value.weight;
}

typedef struct FfiTestFloats {
    float a;
    float b;
    float c;
    float d;
} FfiTestFloats;

FfiTestFloats ffi_test_make_floats( float a, float b, float c, float d ) {
    FfiTestFloats value = { a, b, c, d };
    return value;
}

float ffi_test_sum_floats( FfiTestFloats value ) {
    return value.a + value.b + value.c + value.d;
}

int32_t ffi_test_check_i64_pair( FfiTestI64Pair pair ) {
    return ( pair.left == 11 && pair.right == 31 ) ? 1 : 0;
}

int32_t ffi_test_check_mixed( FfiTestMixed value ) {
    return ( value.code == 7 && value.weight == 2.5 ) ? 1 : 0;
}

int32_t ffi_test_check_floats( FfiTestFloats value ) {
    return ( value.a == 1.0f && value.b == 2.0f && value.c == 3.0f && value.d == 4.0f ) ? 1 : 0;
}

typedef struct FfiTestTriple {
    int32_t a;
    int32_t b;
    int32_t c;
} FfiTestTriple;

FfiTestTriple ffi_test_make_i32_triple( int32_t a, int32_t b, int32_t c ) {
    FfiTestTriple value = { a, b, c };
    return value;
}

int32_t ffi_test_sum_i32_triple( FfiTestTriple value ) {
    return value.a + value.b + value.c;
}

typedef struct FfiTestFloatTriple {
    float a;
    float b;
    float c;
} FfiTestFloatTriple;

FfiTestFloatTriple ffi_test_make_float_triple( float a, float b, float c ) {
    FfiTestFloatTriple value = { a, b, c };
    return value;
}

float ffi_test_sum_float_triple( FfiTestFloatTriple value ) {
    return value.a + value.b + value.c;
}

typedef struct FfiTestLarge {
    int32_t code;
    int64_t count;
    double weight;
    const char* label;
    int32_t tail;
} FfiTestLarge;

FfiTestLarge ffi_test_make_large( int32_t code, int64_t count, double weight, const char* label, int32_t tail ) {
    FfiTestLarge value = { code, count, weight, label, tail };
    return value;
}

int32_t ffi_test_mutate_large( FfiTestLarge value ) {
    int32_t originalCode = value.code;
    value.code = 999;
    value.count = -1;
    value.weight = -2.5;
    return originalCode;
}

FfiTestLarge ffi_test_roundtrip_large( FfiTestLarge value ) {
    FfiTestLarge result = value;
    result.code = value.code + 1;
    result.count = value.count + 2;
    return result;
}

typedef struct FfiTestFiveI32 {
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
    int32_t e;
} FfiTestFiveI32;

FfiTestFiveI32 ffi_test_make_five_i32( int32_t a, int32_t b, int32_t c, int32_t d, int32_t e ) {
    FfiTestFiveI32 value = { a, b, c, d, e };
    return value;
}

int32_t ffi_test_sum_five_i32( FfiTestFiveI32 value ) {
    return value.a + value.b + value.c + value.d + value.e;
}

typedef struct FfiTestNestedInner {
    int32_t code;
    double weight;
} FfiTestNestedInner;

typedef struct FfiTestNestedOuter {
    FfiTestNestedInner* inner;
    int64_t count;
} FfiTestNestedOuter;

FfiTestNestedOuter ffi_test_make_nested( int32_t code, double weight, int64_t count ) {
    static FfiTestNestedInner inner;
    inner.code = code;
    inner.weight = weight;
    FfiTestNestedOuter value;
    value.inner = &inner;
    value.count = count;
    return value;
}

int32_t ffi_test_check_nested( FfiTestNestedOuter value ) {
    return ( value.inner->code == 5 && value.inner->weight == 1.5 && value.count == 9 ) ? 1 : 0;
}

typedef struct FfiTestSpillResult {
    int64_t total;
    int64_t tail;
    int64_t extra;
} FfiTestSpillResult;

FfiTestSpillResult ffi_test_sret_gp_spill( int64_t a, int64_t b, int64_t c, int64_t d, FfiTestI64Pair pair, int64_t e ) {
    FfiTestSpillResult result = { a + b + c + d + pair.left + pair.right + e, e, pair.left };
    return result;
}


typedef struct FfiTestEmbeddedInner {
    float x;
    float y;
} FfiTestEmbeddedInner;

typedef struct FfiTestEmbeddedOuter {
    FfiTestEmbeddedInner pos;
    double scale;
} FfiTestEmbeddedOuter;

FfiTestEmbeddedOuter ffi_test_make_embedded( float x, float y, double scale ) {
    FfiTestEmbeddedOuter value;
    value.pos.x = x;
    value.pos.y = y;
    value.scale = scale;
    return value;
}

int32_t ffi_test_check_embedded( FfiTestEmbeddedOuter value ) {
    return ( value.pos.x == 1.5f && value.pos.y == -2.5f && value.scale == 3.25 ) ? 1 : 0;
}

FfiTestEmbeddedOuter ffi_test_roundtrip_embedded( FfiTestEmbeddedOuter value ) {
    FfiTestEmbeddedOuter result = value;
    result.scale = value.scale + 1.0;
    return result;
}

typedef struct FfiTestEmbeddedLargeInner {
    int32_t code;
    double weight;
} FfiTestEmbeddedLargeInner;

typedef struct FfiTestEmbeddedLargeOuter {
    FfiTestEmbeddedLargeInner inner;
    int64_t count;
} FfiTestEmbeddedLargeOuter;

FfiTestEmbeddedLargeOuter ffi_test_make_embedded_large( int32_t code, double weight, int64_t count ) {
    FfiTestEmbeddedLargeOuter value;
    value.inner.code = code;
    value.inner.weight = weight;
    value.count = count;
    return value;
}

int32_t ffi_test_check_embedded_large( FfiTestEmbeddedLargeOuter value ) {
    return ( value.inner.code == 7 && value.inner.weight == 2.5 && value.count == 42 ) ? 1 : 0;
}

FfiTestEmbeddedLargeOuter ffi_test_roundtrip_embedded_large( FfiTestEmbeddedLargeOuter value ) {
    FfiTestEmbeddedLargeOuter result = value;
    result.count = value.count + 1;
    return result;
}

typedef struct FfiTestInlineArray {
    int32_t tag;
    int64_t values[3];
} FfiTestInlineArray;

FfiTestInlineArray ffi_test_make_inline_array( int32_t tag, int64_t first, int64_t second, int64_t third ) {
    FfiTestInlineArray value;
    value.tag = tag;
    value.values[0] = first;
    value.values[1] = second;
    value.values[2] = third;
    return value;
}

int32_t ffi_test_check_inline_array( FfiTestInlineArray value ) {
    return ( value.tag == 9 && value.values[0] == 11 && value.values[1] == 22 && value.values[2] == 33 ) ? 1 : 0;
}

FfiTestInlineArray ffi_test_roundtrip_inline_array( FfiTestInlineArray value ) {
    FfiTestInlineArray result = value;
    result.values[1] = value.values[1] + 1;
    return result;
}

typedef struct FfiTestTaggedUnion {
    int32_t kind;
    union {
        int64_t as_i64;
        double as_f64;
    } data;
} FfiTestTaggedUnion;

FfiTestTaggedUnion ffi_test_make_tagged_i64( int32_t kind, int64_t data ) {
    FfiTestTaggedUnion value;
    value.kind = kind;
    value.data.as_i64 = data;
    return value;
}

FfiTestTaggedUnion ffi_test_make_tagged_f64( int32_t kind, double data ) {
    FfiTestTaggedUnion value;
    value.kind = kind;
    value.data.as_f64 = data;
    return value;
}

int32_t ffi_test_check_tagged_i64( FfiTestTaggedUnion value ) {
    return ( value.kind == 1 && value.data.as_i64 == 123456789 ) ? 1 : 0;
}

int32_t ffi_test_check_tagged_f64( FfiTestTaggedUnion value ) {
    return ( value.kind == 2 && value.data.as_f64 == 2.5 ) ? 1 : 0;
}

FfiTestTaggedUnion ffi_test_roundtrip_tagged( FfiTestTaggedUnion value ) {
    return value;
}

int32_t ffi_test_set_errno_and_fail( void ) {
    errno = ENOENT;
    return -1;
}

int64_t ffi_test_variadic_mix( int32_t intCount, ... ) {
    va_list arguments;
    va_start( arguments, intCount );
    int64_t total = 0;
    for( int32_t index = 0; index < intCount; index++ ) {
        total += va_arg( arguments, int );
    }
    for( int32_t index = 0; index < intCount; index++ ) {
        total += ( int64_t )va_arg( arguments, double );
    }
    for( int32_t index = 0; index < intCount; index++ ) {
        const char* text = va_arg( arguments, const char* );
        total += ( int64_t )strlen( text );
    }
    va_end( arguments );
    return total;
}
