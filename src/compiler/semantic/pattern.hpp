#pragma once
#include "compent_ref.hpp"
#include "kind.hpp"
#include "compiler/syntax/astnode.hpp"
#include <cstdint>

namespace islang {
enum class PatternOp { any, exact, constraint, capture, either, tuple, variant, shape };

struct Pattern {
    PatternOp op;
    std::vector<CompentRef> parts{};
    std::optional<CompentRef> operand{};
    std::optional<parser::Name> capture{};
    std::uint64_t shapes{};
    bool rest{};
    bool writable{};
    std::optional<Kind> category{};
};

class Compctx;
std::uint64_t compent_shape(CompentRef id, const Compctx& ctx);
std::uint64_t scope_shape(bool comptime);
std::uint64_t region_shape();
std::uint64_t literal_shape();
void bind_primitive_patterns(Compctx& ctx, semantic::Scope& builtins);
} // namespace islang
