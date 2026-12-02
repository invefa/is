#pragma once
#include "compent_ref.hpp"
#include "kind.hpp"
#include "compiler/syntax/astnode.hpp"
#include <cstdint>

namespace islang {
enum class PatternOp { any, exact, constraint, capture, either, tuple, array, structure,
                       variant, sum_variant, shape, bindings };

struct Pattern {
    struct Field {
        std::string name;
        std::size_t position{};
        Span span{};
    };

    PatternOp op;
    std::vector<CompentRef> parts{};
    std::optional<CompentRef> operand{};
    std::optional<parser::Name> capture{};
    std::uint64_t shapes{};
    bool rest{};
    bool writable{};
    std::optional<Kind> category{};
    // Each field selects the subject for the corresponding entry in parts.
    std::vector<Field> fields{};
    std::optional<Kind> binding_kind{};
};

class Compctx;
std::uint64_t compent_shape(CompentRef id, const Compctx& ctx);
std::uint64_t scope_shape(bool comptime);
std::uint64_t region_shape();
std::uint64_t literal_shape();
void bind_primitive_patterns(Compctx& ctx, semantic::Scope& builtins);
} // namespace islang
