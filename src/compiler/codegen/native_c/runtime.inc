R"IS_NATIVE(
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define IS_STRING_INNER(x) #x
#define IS_STRING(x) IS_STRING_INNER(x)

typedef struct { unsigned char empty; } IsUnit;
typedef struct { const unsigned char *data; uint64_t length; } IsStr;
typedef struct IsOwner IsOwner;
typedef struct IsFlag IsFlag;
struct IsFlag {
    IsFlag *next;
    bool initialized;
};
struct IsOwner {
    size_t refs;
    void (*destroy)(IsOwner *);
    size_t weak_refs;
    IsFlag *flags;
};

typedef union IsAllocation IsAllocation;
union IsAllocation {
    max_align_t alignment;
    struct { IsAllocation *next, *previous; } links;
};
static IsAllocation *is_allocations;

static _Noreturn void is_trap(const char *message) {
    fprintf(stderr, "islang: %s\n", message);
    exit(EXIT_FAILURE);
}

static void is_cleanup(void) {
    while (is_allocations) {
        IsAllocation *next = is_allocations->links.next;
        free(is_allocations);
        is_allocations = next;
    }
}

static inline void *is_allocate(size_t size) {
    static bool registered;
    if (!registered) {
        if (atexit(is_cleanup))
            is_trap("cannot register runtime cleanup");
        registered = true;
    }
    if (size > SIZE_MAX - sizeof(IsAllocation))
        is_trap("allocation size overflow");
    IsAllocation *block = calloc(1, sizeof(IsAllocation) + size);
    if (!block)
        is_trap("out of memory");
    block->links.next = is_allocations;
    if (is_allocations)
        is_allocations->links.previous = block;
    is_allocations = block;
    return block + 1;
}

static inline void is_retain(IsOwner *owner) {
    if (owner)
        ++owner->refs;
}

static inline void is_deallocate(void *data) {
    IsAllocation *block = (IsAllocation *)data - 1;
    if (block->links.previous)
        block->links.previous->links.next = block->links.next;
    else
        is_allocations = block->links.next;
    if (block->links.next)
        block->links.next->links.previous = block->links.previous;
    free(block);
}

static inline void is_weak_retain(IsOwner *owner) {
    if (owner)
        ++owner->weak_refs;
}

static inline void is_weak_release(IsOwner *owner) {
    if (owner && --owner->weak_refs == 0 && owner->refs == 0) {
        while (owner->flags) {
            IsFlag *flag = owner->flags;
            owner->flags = flag->next;
            is_deallocate(flag);
        }
        is_deallocate(owner);
    }
}

static inline void is_release(IsOwner *owner) {
    if (owner && --owner->refs == 0) {
        // Destruction can release weak references to this cell from its own contents.
        is_weak_retain(owner);
        if (owner->destroy)
            owner->destroy(owner);
        is_weak_release(owner);
    }
}

static inline bool *is_new_flag(IsOwner *owner) {
    IsFlag *flag = is_allocate(sizeof *flag);
    flag->next = owner->flags;
    owner->flags = flag;
    return &flag->initialized;
}

static inline void is_live(const IsOwner *owner) {
    if (owner && !owner->refs)
        is_trap("pointer refers to a region outside its lifetime");
}

static inline void is_initialized(const bool *initialized, bool write) {
    if (initialized && !*initialized)
        is_trap(write ? "write through pointer requires an initialized place" :
                        "read of uninitialized region through pointer");
}

static inline uint64_t is_index(uint64_t index, uint64_t length) {
    if (index >= length)
        is_trap("array index out of bounds");
    return index;
}

static inline void is_check_slice(uint64_t lower, uint64_t upper, uint64_t length) {
    if (lower > upper || upper > length)
        is_trap("slice bounds out of range");
}

static inline void is_union_read(void *out, const void *member, size_t size,
                                 const uint8_t *initialized) {
    if (*initialized < size)
        is_trap("read of uninitialized union bytes");
    memcpy(out, member, size);
}

static inline bool is_union_bool(const void *member, const uint8_t *initialized) {
    uint8_t bits = 0;
    is_union_read(&bits, member, sizeof bits, initialized);
    return bits != 0;
}

static inline void is_union_write(void *member, const void *value, size_t size,
                                  uint8_t *initialized) {
    memcpy(member, value, size);
    if (*initialized < size)
        *initialized = (uint8_t)size;
}

static inline void is_assert(bool condition) {
    if (!condition)
        is_trap("assertion failed");
}

static inline bool is_same_string(IsStr a, IsStr b) {
    return a.length == b.length && (!a.length || memcmp(a.data, b.data, a.length) == 0);
}

static inline void is_print_str(IsStr text, bool nested) {
    if (!nested) {
        if (text.length)
            fwrite(text.data, 1, (size_t)text.length, stdout);
        return;
    }
    putchar('"');
    for (uint64_t i = 0; i < text.length; ++i) {
        switch (text.data[i]) {
            case '\n': fputs("\\n", stdout); break;
            case '\r': fputs("\\r", stdout); break;
            case '\t': fputs("\\t", stdout); break;
            case '"': case '\\': putchar('\\'); /* fall through */
            default: putchar(text.data[i]); break;
        }
    }
    putchar('"');
}

static inline void is_print_char(uint32_t code) {
    switch (code) {
        case '\0': fputs("'\\0'", stdout); return;
        case '\n': fputs("'\\n'", stdout); return;
        case '\r': fputs("'\\r'", stdout); return;
        case '\t': fputs("'\\t'", stdout); return;
        case '\\': fputs("'\\\\'", stdout); return;
        case '\'': fputs("'\\''", stdout); return;
    }
    if (code >= 32 && code < 127)
        printf("'%c'", (int)code);
    else
        printf("'\\u{%" PRIx32 "}'", code);
}

static inline void is_print_real(double value, bool single) {
    if (!isfinite(value)) {
        /* to_chars prints lowercase infinity and NaN, including the sign bit. */
        if (signbit(value)) putchar('-');
        fputs(isnan(value) ? "nan" : "inf", stdout);
        return;
    }
    char scientific[32] = {0};
    for (int precision = 0; precision < (single ? 9 : 17); ++precision) {
        snprintf(scientific, sizeof scientific, "%.*e", precision, value);
        if (single ? strtof(scientific, NULL) == (float)value : strtod(scientific, NULL) == value)
            break;
    }
    const char *exponent = strchr(scientific, 'e');
    int point = atoi(exponent + 1) + 1;
    bool negative = scientific[0] == '-';
    char digits[18];
    int count = 0;
    for (const char *p = scientific + negative; p < exponent; ++p)
        if (*p != '.')
            digits[count++] = *p;

    int fixed_length = negative + (point <= 0 ? 2 - point + count :
                                  point < count ? count + 1 : point);
    if ((size_t)fixed_length > strlen(scientific)) {
        fputs(scientific, stdout);
        return;
    }
    if (point >= count && trunc(value) == value) {
        printf("%.0f", value);
        return;
    }
    if (negative)
        putchar('-');
    if (point <= 0) {
        fputs("0.", stdout);
        for (int i = point; i < 0; ++i)
            putchar('0');
        fwrite(digits, 1, (size_t)count, stdout);
    } else {
        for (int i = 0; i < point; ++i)
            putchar(i < count ? digits[i] : '0');
        if (point < count) {
            putchar('.');
            fwrite(digits + point, 1, (size_t)(count - point), stdout);
        }
    }
}

/* Checked scalar operations retain the source language's fixed-width semantics. */
#define IS_CHECKED(T, NAME, OP, BUILTIN) \
    static inline T is_##NAME##_##OP(T a, T b) { \
        T result; \
        if (BUILTIN(a, b, &result)) is_trap(#NAME " overflow"); \
        return result; \
    }

#define IS_INTEGER(T, U, NAME, MINIMUM, SIGNED) \
    IS_CHECKED(T, NAME, add, __builtin_add_overflow) \
    IS_CHECKED(T, NAME, sub, __builtin_sub_overflow) \
    IS_CHECKED(T, NAME, mul, __builtin_mul_overflow) \
    static inline T is_##NAME##_div(T a, T b) { \
        if (!b) is_trap("division by zero"); \
        if (SIGNED && a == (T)(MINIMUM) && b == (T)-1) is_trap(#NAME " overflow"); \
        return (T)(a / b); \
    } \
    static inline T is_##NAME##_rem(T a, T b) { \
        if (!b) is_trap("remainder by zero"); \
        return SIGNED && b == (T)-1 ? 0 : (T)(a % b); \
    } \
    static inline T is_##NAME##_shl(T a, uint64_t count) { \
        if (count >= 8 * sizeof(T)) is_trap("shift count out of range"); \
        U bits = (U)((uint64_t)(U)a << count); \
        T result; memcpy(&result, &bits, sizeof result); return result; \
    } \
    static inline T is_##NAME##_shr(T a, uint64_t count) { \
        if (count >= 8 * sizeof(T)) is_trap("shift count out of range"); \
        uint64_t mask = UINT64_MAX >> (64 - 8 * sizeof(T)); \
        uint64_t extended = (uint64_t)(U)a >> count; \
        if (SIGNED && ((uint64_t)(U)a >> (8 * sizeof(T) - 1))) extended |= mask ^ (mask >> count); \
        U bits = (U)extended; \
        T result; memcpy(&result, &bits, sizeof result); return result; \
    }

IS_INTEGER(int8_t, uint8_t, i8, INT8_MIN, 1)
IS_INTEGER(int16_t, uint16_t, i16, INT16_MIN, 1)
IS_INTEGER(int32_t, uint32_t, i32, INT32_MIN, 1)
IS_INTEGER(int64_t, uint64_t, i64, INT64_MIN, 1)
IS_INTEGER(int64_t, uint64_t, isize, INT64_MIN, 1)
IS_INTEGER(uint8_t, uint8_t, u8, 0, 0)
IS_INTEGER(uint16_t, uint16_t, u16, 0, 0)
IS_INTEGER(uint32_t, uint32_t, u32, 0, 0)
IS_INTEGER(uint64_t, uint64_t, u64, 0, 0)
IS_INTEGER(uint64_t, uint64_t, usize, 0, 0)
#undef IS_INTEGER
#undef IS_CHECKED

)IS_NATIVE"
