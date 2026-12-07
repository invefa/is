#include "types.hpp"

#include <ostream>

namespace islang::native_c {
namespace {
std::string_view checked_suffix(BinaryOp op) {
    switch (op) {
    case BinaryOp::add: return "add";
    case BinaryOp::subtract: return "sub";
    case BinaryOp::multiply: return "mul";
    case BinaryOp::divide: return "div";
    case BinaryOp::remainder: return "rem";
    case BinaryOp::shift_left: return "shl";
    case BinaryOp::shift_right: return "shr";
    default: return {};
    }
}

std::string checked_name(ValueType type, BinaryOp op) {
    return "isc_" + std::string(number_name(type)) + "_" + std::string(checked_suffix(op));
}

std::string_view signed_minimum(ValueType type) {
    switch (type) {
    case ValueType::i8: return "INT8_MIN";
    case ValueType::i16: return "INT16_MIN";
    case ValueType::i32: return "INT32_MIN";
    case ValueType::i64:
    case ValueType::isize: return "INT64_MIN";
    default: return {};
    }
}

void write_checked(std::ostream& out, ValueType type, BinaryOp op) {
    const auto ctype = scalar_type(type);
    const auto minimum = signed_minimum(type);
    const bool shift = op == BinaryOp::shift_left || op == BinaryOp::shift_right;
    out << "\nstatic inline " << ctype << ' ' << checked_name(type, op) << '(' << ctype << " a, ";
    if (shift) {
        out << "uint64_t count) {\n"
            << "    if (count >= 8 * sizeof(a)) isc_trap(\"shift count out of range\");\n";
        const auto unsigned_type = minimum.empty() ? ctype : 'u' + ctype;
        if (op == BinaryOp::shift_left) {
            out << "    uint64_t shifted = (uint64_t)(" << unsigned_type << ")a << count;\n";
        } else {
            out << "    uint64_t shifted = (uint64_t)(" << unsigned_type << ")a >> count;\n";
            if (!minimum.empty())
                out << "    uint64_t mask = UINT64_MAX >> (64 - 8 * sizeof(a));\n"
                    << "    if (a < 0) shifted |= mask ^ (mask >> count);\n";
        }
        out << "    " << unsigned_type << " bits = (" << unsigned_type << ")shifted;\n"
            << "    " << ctype << " result;\n"
            << "    memcpy(&result, &bits, sizeof result);\n    return result;\n";
    } else {
        out << ctype << " b) {\n";
        if (op == BinaryOp::divide) {
            out << "    if (!b) isc_trap(\"division by zero\");\n";
            if (!minimum.empty())
                out << "    if (a == " << minimum << " && b == -1) isc_trap(\""
                    << number_name(type) << " overflow\");\n";
            out << "    return (" << ctype << ")(a / b);\n";
        } else if (op == BinaryOp::remainder) {
            out << "    if (!b) isc_trap(\"remainder by zero\");\n";
            if (!minimum.empty())
                out << "    if (b == -1) return 0;\n";
            out << "    return (" << ctype << ")(a % b);\n";
        } else {
            out << "    " << ctype << " result;\n"
                << "    if (__builtin_" << checked_suffix(op) << "_overflow(a, b, &result)) isc_trap(\""
                << number_name(type) << " overflow\");\n    return result;\n";
        }
    }
    out << "}\n";
}
} // namespace

void Runtime::require(Support support) {
    if (!used.insert(support).second)
        return;
    switch (support) {
    case Support::allocation:
        require(Support::owner);
        require(Support::trap);
        break;
    case Support::field_flag:
        require(Support::allocation);
        break;
    case Support::live_check:
        require(Support::allocation);
        break;
    case Support::init_check:
    case Support::index:
    case Support::slice_bounds:
    case Support::assertion:
        require(Support::trap);
        break;
    case Support::union_bool:
        require(Support::union_read);
        break;
    case Support::union_read:
        require(Support::trap);
        [[fallthrough]];
    case Support::union_write:
        require(Support::memory);
        break;
    case Support::trap:
        require(Support::stdio);
        break;
    case Support::compare_string:
        require(Support::string);
        require(Support::memory);
        break;
    case Support::print_string:
        require(Support::string);
        require(Support::stdio);
        break;
    case Support::print_char:
        require(Support::inttypes);
        require(Support::stdio);
        break;
    case Support::print_real:
        require(Support::math);
        require(Support::memory);
        require(Support::stdio);
        break;
    default:
        break;
    }
}

std::string Runtime::checked(ValueType type, BinaryOp op) {
    integers.emplace(type, op);
    require(Support::trap);
    if (op == BinaryOp::shift_left || op == BinaryOp::shift_right)
        require(Support::memory);
    return checked_name(type, op);
}

void Runtime::write(std::ostream& out) const {
    out << "#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n";
    if (used.contains(Support::inttypes)) out << "#include <inttypes.h>\n";
    if (used.contains(Support::stdio)) out << "#include <stdio.h>\n";
    if (used.contains(Support::trap) || used.contains(Support::print_real)) out << "#include <stdlib.h>\n";
    if (used.contains(Support::memory)) out << "#include <string.h>\n";
    if (used.contains(Support::math)) out << "#include <math.h>\n";
    out << '\n';
#include "runtime.inc"
    for (const auto& [type, op] : integers)
        write_checked(out, type, op);
    out << '\n';
}
} // namespace islang::native_c
