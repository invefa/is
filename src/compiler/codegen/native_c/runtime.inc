R"IS_NATIVE(
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define ISC_STRING_INNER(x) #x
#define ISC_STRING(x) ISC_STRING_INNER(x)

typedef struct { unsigned char empty; } IscUnit;
typedef struct { const unsigned char *data; uint64_t length; } IscStr;
typedef struct IscOwner IscOwner;
typedef struct IscFlag IscFlag;
struct IscFlag {
    IscFlag *next;
    bool initialized;
};
struct IscOwner {
    size_t refs;
    void (*destroy)(IscOwner *);
    size_t weak_refs;
    IscFlag *flags;
};

typedef union IscAllocation IscAllocation;
union IscAllocation {
    max_align_t alignment;
    struct { IscAllocation *next, *previous; } links;
};
static IscAllocation *isc_allocations;

static _Noreturn void isc_trap(const char *message) {
    fprintf(stderr, "islang: %s\n", message);
    exit(EXIT_FAILURE);
}

static void isc_cleanup(void) {
    while (isc_allocations) {
        IscAllocation *next = isc_allocations->links.next;
        free(isc_allocations);
        isc_allocations = next;
    }
}

static inline void *isc_allocate(size_t size) {
    static bool registered;
    if (!registered) {
        if (atexit(isc_cleanup))
            isc_trap("cannot register runtime cleanup");
        registered = true;
    }
    if (size > SIZE_MAX - sizeof(IscAllocation))
        isc_trap("allocation size overflow");
    IscAllocation *block = calloc(1, sizeof(IscAllocation) + size);
    if (!block)
        isc_trap("out of memory");
    block->links.next = isc_allocations;
    if (isc_allocations)
        isc_allocations->links.previous = block;
    isc_allocations = block;
    return block + 1;
}

static inline void isc_retain(IscOwner *owner) {
    if (owner)
        ++owner->refs;
}

static inline void isc_deallocate(void *data) {
    IscAllocation *block = (IscAllocation *)data - 1;
    if (block->links.previous)
        block->links.previous->links.next = block->links.next;
    else
        isc_allocations = block->links.next;
    if (block->links.next)
        block->links.next->links.previous = block->links.previous;
    free(block);
}

static inline void isc_weak_retain(IscOwner *owner) {
    if (owner)
        ++owner->weak_refs;
}

static inline void isc_weak_release(IscOwner *owner) {
    if (owner && --owner->weak_refs == 0 && owner->refs == 0) {
        while (owner->flags) {
            IscFlag *flag = owner->flags;
            owner->flags = flag->next;
            isc_deallocate(flag);
        }
        isc_deallocate(owner);
    }
}

static inline void isc_release(IscOwner *owner) {
    if (owner && --owner->refs == 0) {
        // Destruction can release weak references to this cell from its own contents.
        isc_weak_retain(owner);
        if (owner->destroy)
            owner->destroy(owner);
        isc_weak_release(owner);
    }
}

static inline bool *isc_new_flag(IscOwner *owner) {
    IscFlag *flag = isc_allocate(sizeof *flag);
    flag->next = owner->flags;
    owner->flags = flag;
    return &flag->initialized;
}

static inline void isc_live(const IscOwner *owner) {
    if (owner && !owner->refs)
        isc_trap("pointer refers to a region outside its lifetime");
}

static inline void isc_initialized(const bool *initialized, bool write) {
    if (initialized && !*initialized)
        isc_trap(write ? "write through pointer requires an initialized place" :
                        "read of uninitialized region through pointer");
}

static inline uint64_t isc_index(uint64_t index, uint64_t length) {
    if (index >= length)
        isc_trap("array index out of bounds");
    return index;
}

static inline void isc_check_slice(uint64_t lower, uint64_t upper, uint64_t length) {
    if (lower > upper || upper > length)
        isc_trap("slice bounds out of range");
}

static inline void isc_union_read(void *out, const void *member, size_t size,
                                 const uint8_t *initialized) {
    if (*initialized < size)
        isc_trap("read of uninitialized union bytes");
    memcpy(out, member, size);
}

static inline bool isc_union_bool(const void *member, const uint8_t *initialized) {
    uint8_t bits = 0;
    isc_union_read(&bits, member, sizeof bits, initialized);
    return bits != 0;
}

static inline void isc_union_write(void *member, const void *value, size_t size,
                                  uint8_t *initialized) {
    memcpy(member, value, size);
    if (*initialized < size)
        *initialized = (uint8_t)size;
}

static inline void isc_assert(bool condition) {
    if (!condition)
        isc_trap("assertion failed");
}

static inline bool isc_same_string(IscStr a, IscStr b) {
    return a.length == b.length && (!a.length || memcmp(a.data, b.data, a.length) == 0);
}

static inline void isc_print_str(IscStr text, bool nested) {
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

static inline void isc_print_char(uint32_t code) {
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

static inline void isc_print_real(double value, bool single) {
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
#define ISC_CHECKED(T, NAME, OP, BUILTIN) \
    static inline T isc_##NAME##_##OP(T a, T b) { \
        T result; \
        if (BUILTIN(a, b, &result)) isc_trap(#NAME " overflow"); \
        return result; \
    }

#define ISC_INTEGER(T, U, NAME, MINIMUM, SIGNED) \
    ISC_CHECKED(T, NAME, add, __builtin_add_overflow) \
    ISC_CHECKED(T, NAME, sub, __builtin_sub_overflow) \
    ISC_CHECKED(T, NAME, mul, __builtin_mul_overflow) \
    static inline T isc_##NAME##_div(T a, T b) { \
        if (!b) isc_trap("division by zero"); \
        if (SIGNED && a == (T)(MINIMUM) && b == (T)-1) isc_trap(#NAME " overflow"); \
        return (T)(a / b); \
    } \
    static inline T isc_##NAME##_rem(T a, T b) { \
        if (!b) isc_trap("remainder by zero"); \
        return SIGNED && b == (T)-1 ? 0 : (T)(a % b); \
    } \
    static inline T isc_##NAME##_shl(T a, uint64_t count) { \
        if (count >= 8 * sizeof(T)) isc_trap("shift count out of range"); \
        U bits = (U)((uint64_t)(U)a << count); \
        T result; memcpy(&result, &bits, sizeof result); return result; \
    } \
    static inline T isc_##NAME##_shr(T a, uint64_t count) { \
        if (count >= 8 * sizeof(T)) isc_trap("shift count out of range"); \
        uint64_t mask = UINT64_MAX >> (64 - 8 * sizeof(T)); \
        uint64_t extended = (uint64_t)(U)a >> count; \
        if (SIGNED && ((uint64_t)(U)a >> (8 * sizeof(T) - 1))) extended |= mask ^ (mask >> count); \
        U bits = (U)extended; \
        T result; memcpy(&result, &bits, sizeof result); return result; \
    }

ISC_INTEGER(int8_t, uint8_t, i8, INT8_MIN, 1)
ISC_INTEGER(int16_t, uint16_t, i16, INT16_MIN, 1)
ISC_INTEGER(int32_t, uint32_t, i32, INT32_MIN, 1)
ISC_INTEGER(int64_t, uint64_t, i64, INT64_MIN, 1)
ISC_INTEGER(int64_t, uint64_t, isize, INT64_MIN, 1)
ISC_INTEGER(uint8_t, uint8_t, u8, 0, 0)
ISC_INTEGER(uint16_t, uint16_t, u16, 0, 0)
ISC_INTEGER(uint32_t, uint32_t, u32, 0, 0)
ISC_INTEGER(uint64_t, uint64_t, u64, 0, 0)
ISC_INTEGER(uint64_t, uint64_t, usize, 0, 0)
#undef ISC_INTEGER
#undef ISC_CHECKED

)IS_NATIVE"
