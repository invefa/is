R"IS_C(
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Value Value;
typedef struct Cell Cell;
struct Value {
    enum Type type;
    uint64_t bits;
    size_t length;
    const char *text;
    const Value *items;
    Cell *cell;
};
struct Cell {
    Cell *next;
    int live;
    Value value;
};
typedef struct { Value value; Cell *cell; } Slot;
static Cell *cells;

typedef struct Allocation Allocation;
struct Allocation {
    Allocation *next;
    Value items[];
};
static Allocation *allocations;

typedef struct {
    Value *items;
    size_t size, capacity;
} Stack;

static void release_allocations(void) {
    while (cells) {
        Cell *next = cells->next;
        free(cells);
        cells = next;
    }
    while (allocations) {
        Allocation *next = allocations->next;
        free(allocations);
        allocations = next;
    }
}

static _Noreturn void trap(const char *message) {
    fprintf(stderr, "islang: %s\n", message);
    exit(EXIT_FAILURE);
}

static inline Value number(enum Type type, uint64_t bits) {
    return (Value){.type = type, .bits = bits};
}

static inline Value string(const char *text, size_t length) {
    return (Value){.type = TY_str, .length = length, .text = text};
}

static inline Value checked(Value value) {
    if (value.type == TY_unavailable)
        trap("read of uninitialized region");
    return value;
}

static void push(Stack *stack, Value value) {
    if (stack->size == stack->capacity) {
        size_t capacity = stack->capacity ? stack->capacity * 2 : 16;
        if (capacity < stack->capacity || capacity > SIZE_MAX / sizeof(Value))
            trap("value stack is too large");
        Value *items = realloc(stack->items, capacity * sizeof(Value));
        if (!items)
            trap("out of memory");
        stack->items = items;
        stack->capacity = capacity;
    }
    stack->items[stack->size++] = value;
}

static inline Value pop(Stack *stack) {
    return stack->items[--stack->size];
}

static inline Value *take(Stack *stack, size_t count) {
    stack->size -= count;
    return stack->items ? stack->items + stack->size : NULL;
}

static inline int signed_type(enum Type type) {
    return type == TY_i8 || type == TY_i16 || type == TY_i32 || type == TY_i64 || type == TY_isize;
}

static inline unsigned width(enum Type type) {
    switch (type) {
        case TY_i8: case TY_u8: return 8;
        case TY_i16: case TY_u16: return 16;
        case TY_i32: case TY_u32: case TY_character: return 32;
        default: return 64;
    }
}

static inline int64_t signed_bits(uint64_t bits, enum Type type) {
    unsigned n = width(type);
    uint64_t mask = UINT64_MAX >> (64 - n);
    uint64_t magnitude = bits & mask;
    if (magnitude >> (n - 1))
        return -1 - (int64_t)(mask ^ magnitude);
    return (int64_t)magnitude;
}

static inline uint64_t extended_bits(uint64_t bits, enum Type type) {
    return signed_type(type) ? (uint64_t)signed_bits(bits, type) : bits;
}

static inline size_t index_at(Value value, size_t limit) {
    if (extended_bits(value.bits, value.type) >= limit)
        trap("array index out of bounds");
    return (size_t)value.bits;
}

static inline Value *allocate_items(size_t count) {
    if (count > (SIZE_MAX - sizeof(Allocation)) / sizeof(Value))
        trap("aggregate is too large");
    Allocation *block = malloc(sizeof(Allocation) + count * sizeof(Value));
    if (!block)
        trap("out of memory");
    block->next = allocations;
    allocations = block;
    return block->items;
}

static inline void aggregate(Stack *stack, enum Type type, size_t count, const enum Type *parts) {
    const Value *inputs = take(stack, count);
    Value *items = allocate_items(count);
    for (size_t i = 0; i < count; ++i)
        items[i] = parts && parts[i] == TY_unit ? number(TY_unit, 0) : inputs[i];
    push(stack, (Value){.type = type, .length = count, .items = items});
}

static inline void get_item(Stack *stack) {
    Value index = pop(stack);
    Value array = pop(stack);
    push(stack, checked(array.items[index_at(index, array.length)]));
}

static Value replace(Value array, const Value *indices, size_t depth, Value value) {
    if (!depth)
        return value;
    size_t index = index_at(indices[0], array.length);
    Value item = replace(array.items[index], indices + 1, depth - 1, value);
    Value *items = allocate_items(array.length);
    memcpy(items, array.items, array.length * sizeof(Value));
    items[index] = item;
    array.items = items;
    return array;
}

static inline void set_item(Stack *stack, size_t depth) {
    const Value *operands = take(stack, depth + 2);
    push(stack, replace(operands[depth + 1], operands + 1, depth, operands[0]));
}

static inline void slice(Stack *stack, int lower, int upper) {
    const Value *operands = take(stack, 1 + lower + upper);
    Value result = operands[0];
    uint64_t begin = lower ? extended_bits(operands[1].bits, operands[1].type) : 0;
    uint64_t end = upper ? extended_bits(operands[1 + lower].bits, operands[1 + lower].type) : result.length;
    if (begin > end || end > result.length)
        trap("slice bounds out of range");
    result.items += begin;
    result.length = (size_t)(end - begin);
    result.type = TY_slice;
    push(stack, result);
}

static inline int initialized(Value value) {
    if (value.type == TY_unavailable)
        return 0;
    for (size_t i = 0; value.type != TY_pointer && value.items && i < value.length; ++i)
        if (!initialized(value.items[i]))
            return 0;
    return 1;
}

static inline Value *slot_value(Slot *slot) {
    return slot->cell ? &slot->cell->value : &slot->value;
}

static inline void close_slot(Slot *slot) {
    if (slot->cell)
        slot->cell->live = 0;
    *slot = (Slot){.value = number(TY_unavailable, 0)};
}

static inline Cell *cell_for(Slot *slot) {
    if (!slot->cell) {
        Cell *cell = malloc(sizeof(Cell));
        if (!cell)
            trap("out of memory");
        *cell = (Cell){cells, 1, slot->value};
        cells = cell;
        slot->cell = cell;
    }
    return slot->cell;
}

static inline Value selected(Value value, const Value *indices, size_t depth) {
    for (size_t i = 0; i < depth; ++i) {
        size_t index = index_at(indices[i], value.length);
        if (!value.items || value.type == TY_pointer)
            trap("invalid pointer location");
        value = value.items[index];
    }
    return value;
}

static inline void extend_address(Stack *stack, Value pointer, const Value *indices, size_t depth) {
    if (!pointer.cell->live)
        trap("address refers to a region outside its lifetime");
    if (depth > SIZE_MAX - pointer.length)
        trap("address path is too large");
    (void)selected(selected(pointer.cell->value, pointer.items, pointer.length), indices, depth);
    if (depth) {
        Value *path = allocate_items(pointer.length + depth);
        if (pointer.length)
            memcpy(path, pointer.items, pointer.length * sizeof(Value));
        memcpy(path + pointer.length, indices, depth * sizeof(Value));
        pointer.items = path;
        pointer.length += depth;
    }
    push(stack, pointer);
}

static inline void address(Stack *stack, Slot *slot, size_t depth, int writable) {
    const Value *indices = take(stack, depth);
    Value pointer = {.type = TY_pointer, .bits = writable, .cell = cell_for(slot)};
    extend_address(stack, pointer, indices, depth);
}

static inline void offset_address(Stack *stack, size_t depth) {
    const Value *operands = take(stack, depth + 1);
    extend_address(stack, operands[0], operands + 1, depth);
}

static inline void indirect(Stack *stack, int write) {
    Value pointer = pop(stack);
    if (!pointer.cell->live)
        trap("pointer refers to a region outside its lifetime");
    Value value = selected(pointer.cell->value, pointer.items, pointer.length);
    if (!initialized(value))
        trap(write ? "write through pointer requires an initialized place" :
                     "read of uninitialized region through pointer");
    if (write) {
        if (!pointer.bits)
            trap("cannot modify immutable region through pointer");
        pointer.cell->value = replace(pointer.cell->value, pointer.items, pointer.length, pop(stack));
    } else {
        push(stack, value);
    }
}

static inline void check_initialized(Stack *stack, Value value, size_t depth) {
    const Value *indices = take(stack, depth);
    for (size_t i = 0; i < depth; ++i) {
        uint64_t index = extended_bits(indices[i].bits, indices[i].type);
        if (index >= value.length || !value.items) {
            value = number(TY_unavailable, 0);
            break;
        }
        value = value.items[index];
    }
    push(stack, number(TY_boolean, initialized(value)));
}

static inline float as_f32(uint64_t bits) {
    uint32_t low = (uint32_t)bits;
    float value;
    memcpy(&value, &low, sizeof(value));
    return value;
}

static inline double as_f64(uint64_t bits) {
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

#define FLOAT_OP(T, Bits, DECODE, MOD) do { \
    T a = DECODE(left.bits), b = DECODE(right.bits), result; \
    switch (op) { \
        case BIN_add: result = a + b; break; \
        case BIN_subtract: result = a - b; break; \
        case BIN_multiply: result = a * b; break; \
        case BIN_divide: result = a / b; break; \
        default: result = MOD(a, b); break; \
    } \
    Bits bits; \
    memcpy(&bits, &result, sizeof(bits)); \
    return bits; \
} while (0)

#define INT_OP(T, A, B, MIN, OVERFLOW) do { \
    T a = (T)(A), b = (T)(B), result; \
    switch (op) { \
        case BIN_add: if (__builtin_add_overflow(a, b, &result)) trap(OVERFLOW); break; \
        case BIN_subtract: if (__builtin_sub_overflow(a, b, &result)) trap(OVERFLOW); break; \
        case BIN_multiply: if (__builtin_mul_overflow(a, b, &result)) trap(OVERFLOW); break; \
        case BIN_divide: \
            if (!b) trap("division by zero"); \
            if (signed_type(type) && a == (T)(MIN) && b == (T)-1) trap(OVERFLOW); \
            result = (T)(a / b); break; \
        default: \
            if (!b) trap("remainder by zero"); \
            result = signed_type(type) && b == (T)-1 ? 0 : (T)(a % b); break; \
    } \
    return (uint64_t)result; \
} while (0)

static inline uint64_t arithmetic(enum Binary op, enum Type type, Value left, Value right) {
    if (type == TY_f32) FLOAT_OP(float, uint32_t, as_f32, fmodf);
    if (type == TY_f64) FLOAT_OP(double, uint64_t, as_f64, fmod);
    if (op >= BIN_bit_and) {
        unsigned n = width(type);
        uint64_t mask = UINT64_MAX >> (64 - n);
        uint64_t a = left.bits & mask, b = right.bits;
        switch (op) {
            case BIN_bit_and: return extended_bits(a & b, type);
            case BIN_bit_or: return extended_bits((a | b) & mask, type);
            case BIN_bit_xor: return extended_bits((a ^ b) & mask, type);
            default: break;
        }
        if (b >= n)
            trap("shift count out of range");
        if (op == BIN_shift_left)
            return extended_bits((a << b) & mask, type);
        uint64_t high = signed_type(type) && (a >> (n - 1)) ? mask ^ (mask >> b) : 0;
        return extended_bits((a >> b) | high, type);
    }
    switch (type) {
        case TY_i8: INT_OP(int8_t, signed_bits(left.bits, type), signed_bits(right.bits, type), INT8_MIN, "i8 overflow");
        case TY_i16: INT_OP(int16_t, signed_bits(left.bits, type), signed_bits(right.bits, type), INT16_MIN, "i16 overflow");
        case TY_i32: INT_OP(int32_t, signed_bits(left.bits, type), signed_bits(right.bits, type), INT32_MIN, "i32 overflow");
        case TY_i64: INT_OP(int64_t, signed_bits(left.bits, type), signed_bits(right.bits, type), INT64_MIN, "i64 overflow");
        case TY_isize: INT_OP(int64_t, signed_bits(left.bits, type), signed_bits(right.bits, type), INT64_MIN, "isize overflow");
        case TY_u8: INT_OP(uint8_t, left.bits, right.bits, 0, "u8 overflow");
        case TY_u16: INT_OP(uint16_t, left.bits, right.bits, 0, "u16 overflow");
        case TY_u32: INT_OP(uint32_t, left.bits, right.bits, 0, "u32 overflow");
        case TY_u64: INT_OP(uint64_t, left.bits, right.bits, 0, "u64 overflow");
        case TY_usize: INT_OP(uint64_t, left.bits, right.bits, 0, "usize overflow");
        default: trap("invalid arithmetic operands");
    }
}

#define REL(A, B) (op == REL_equal ? (A) == (B) : op == REL_unequal ? (A) != (B) : \
    op == REL_less ? (A) < (B) : op == REL_greater ? (A) > (B) : \
    op == REL_less_equal ? (A) <= (B) : (A) >= (B))

static inline int relation(enum Relation op, enum Type type, Value left, Value right) {
    if (type == TY_str) {
        int equal = left.length == right.length && !memcmp(left.text, right.text, left.length);
        return op == REL_equal ? equal : !equal;
    }
    if (type == TY_f32) {
        float a = as_f32(left.bits), b = as_f32(right.bits);
        return REL(a, b);
    }
    if (type == TY_f64) {
        double a = as_f64(left.bits), b = as_f64(right.bits);
        return REL(a, b);
    }
    if (signed_type(type)) {
        int64_t a = signed_bits(left.bits, type), b = signed_bits(right.bits, type);
        return REL(a, b);
    }
    return REL(left.bits, right.bits);
}

static inline void binop(Stack *stack, enum Binary op, enum Type type) {
    Value right = pop(stack), left = pop(stack);
    push(stack, number(type, arithmetic(op, type, left, right)));
}

static inline void compare(Stack *stack, enum Relation op, enum Type type) {
    Value right = pop(stack), left = pop(stack);
    push(stack, number(TY_boolean, relation(op, type, left, right)));
}

static inline void span_stride(Stack *stack, enum Type type) {
    uint64_t stride = pop(stack).bits;
    uint64_t low = extended_bits(pop(stack).bits, type);
    uint64_t high = extended_bits(pop(stack).bits, type);
    push(stack, number(TY_boolean, (high - low) % stride == 0));
}

static inline void unwind(Stack *stack, size_t size, int keep) {
    Value value = keep ? pop(stack) : number(TY_unit, 0);
    stack->size = size;
    if (keep)
        push(stack, value);
}

static void render(Value value, int nested) {
    if (value.type == TY_pointer) {
        fputs(!nested || value.cell->live ? "<pointer>" : "<expired pointer>", stdout);
        return;
    }
    if (value.items) {
        putchar(value.type == TY_product ? '(' : '[');
        for (size_t i = 0; i < value.length; ++i) {
            if (i)
                fputs(", ", stdout);
            render(value.items[i], 1);
        }
        putchar(value.type == TY_product ? ')' : ']');
        return;
    }
    switch (value.type) {
        case TY_unavailable: fputs("<uninitialized>", stdout); return;
        case TY_unit: fputs("()", stdout); return;
        case TY_boolean: fputs(value.bits ? "true" : "false", stdout); return;
        case TY_fn: printf("<fn %" PRIu64 ">", value.bits); return;
        case TY_str:
            if (!nested) {
                fwrite(value.text, 1, value.length, stdout);
                return;
            }
            putchar('"');
            for (size_t i = 0; i < value.length; ++i) {
                switch (value.text[i]) {
                    case '\n': fputs("\\n", stdout); break;
                    case '\r': fputs("\\r", stdout); break;
                    case '\t': fputs("\\t", stdout); break;
                    case '\\': case '"': putchar('\\'); /* fall through */
                    default: putchar((unsigned char)value.text[i]); break;
                }
            }
            putchar('"');
            return;
        case TY_character:
            switch (value.bits) {
                case 0: fputs("'\\0'", stdout); return;
                case '\n': fputs("'\\n'", stdout); return;
                case '\r': fputs("'\\r'", stdout); return;
                case '\t': fputs("'\\t'", stdout); return;
                case '\\': fputs("'\\\\'", stdout); return;
                case '\'': fputs("'\\''", stdout); return;
                default: break;
            }
            if (value.bits >= 0x20 && value.bits <= 0x7e)
                printf("'%c'", (int)value.bits);
            else
                printf("'\\u{%" PRIx64 "}'", value.bits);
            return;
        case TY_f32: printf("%.9g", (double)as_f32(value.bits)); return;
        case TY_f64: printf("%.17g", as_f64(value.bits)); return;
        default:
            if (signed_type(value.type))
                printf("%" PRId64, signed_bits(value.bits, value.type));
            else
                printf("%" PRIu64, value.bits);
    }
}
)IS_C"
