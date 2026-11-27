#pragma once
#include "diagnostics/diagnostic.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace islang {
using Id = std::size_t;
using Bindings = std::vector<std::pair<std::string, Id>>;
enum class Kind { i32, integer, region, structure, binary };
enum class BinaryOp { add, subtract, multiply, divide };
struct ValueUse {
    Id id;
    SourceSpan span;
};
struct BinaryExpr {
    BinaryOp op;
    SourceSpan location;
    ValueUse lhs, rhs;
};
struct Entity {
    Kind kind;
    std::int32_t value{};
    Id type{};
    bool writable{};
    std::optional<Id> initial;
    std::vector<Id> fields;
    Bindings members;
    std::optional<BinaryExpr> binary;
};
}
