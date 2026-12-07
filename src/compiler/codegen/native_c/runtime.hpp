#pragma once

#include "base/arithmetic.hpp"

#include <iosfwd>
#include <set>

namespace islang::native_c {
enum class Support {
    export_name, unit, string, owner, allocation, field_flag, live_check, init_check,
    trap, index, slice_bounds, union_read, union_bool, union_write, assertion,
    compare_string, print_string, print_char, print_real, stdio, inttypes, math, memory
};

class Runtime {
    std::set<Support> used;
    std::set<std::pair<ValueType, BinaryOp>> integers;

public:
    void require(Support support);
    std::string checked(ValueType type, BinaryOp op);
    void write(std::ostream& out) const;
};
} // namespace islang::native_c
