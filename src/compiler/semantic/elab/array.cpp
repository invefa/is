#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>
#include <limits>
#include <ranges>

namespace islang {
Result<CompentRef> Elaborator::elaborate_array(const parser::Subscript& syntax,
                                               const semantic::LexicalScope& env) {
    std::vector<parser::ParsentRef> indices{syntax.index};
    auto root = syntax.base;
    while (auto inner = std::get_if<parser::Subscript>(&parsent[root].as)) {
        indices.push_back(inner->index);
        root = inner->base;
    }
    auto base = resolve_compent(root, env);
    if (!base)
        return base.error();
    auto candidate = base->id;
    if (auto proto = std::get_if<FnProto>(&ctx[candidate]))
        candidate = proto->signature;
    if (ctx.is_type(candidate)) {
        std::vector<std::int64_t> bounds;
        for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
            auto extent = resolve_compent(*it, env);
            if (!extent)
                return extent.error();
            auto value = eval_constant(*extent);
            if (!value)
                return value.error();
            auto bound = ctx.integer_value(*value);
            if (!bound || *bound < 0)
                return Diag{DiagId::invalid_operation, extent->span, "expected nonnegative array extent"};
            bounds.push_back(*bound);
        }
        for (auto it = bounds.rbegin(); it != bounds.rend(); ++it)
            candidate = ctx.intern_type(Array{candidate, *it});
        return candidate;
    }

    auto current = *base;
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        auto type = ctx.type_of_value(current.id);
        auto array = type ? std::get_if<Array>(&ctx[*type]) : nullptr;
        auto slice = type ? std::get_if<Slice>(&ctx[*type]) : nullptr;
        if (!array && !slice)
            return Diag{DiagId::invalid_operation, current.span, "subscript requires a type or array value"};
        const auto element = array ? array->element : slice->element;
        auto index = runtime_value(*it, env);
        if (!index)
            return index.error();
        if (!is_integer(ctx.value_basetype(index->id)))
            return Diag{DiagId::invalid_operation, index->span, "array index requires an integer"};
        current.id = ctx.add(ArrayIndex{element, current, *index});
        current.span.end = std::max(current.span.end, index->span.end);
    }
    return current.id;
}

Result<CompentRef> Elaborator::elaborate_array_init(const parser::ArrayInit& syntax,
    const semantic::LexicalScope& env, Span span, std::optional<CompentRef> expected) {
    std::optional<CompentRef> element;
    if (expected) {
        auto array = std::get_if<Array>(&ctx[*expected]);
        if (!array)
            return Diag{DiagId::invalid_initializer, span, "array initializer requires an array type"};
        if (static_cast<std::uint64_t>(array->extent) != syntax.elements.size())
            return Diag{DiagId::invalid_initializer, span, "array initializer length mismatch"};
        element = array->element;
    }
    if (!element && syntax.elements.empty())
        return Diag{DiagId::expected_type, span, "empty array initializer requires an array type"};

    std::vector<EntRef> values;
    values.reserve(syntax.elements.size());
    for (auto ref : syntax.elements) {
        auto value = runtime_value(ref, env, element);
        if (!value)
            return value.error();
        auto type = ctx.type_of_value(value->id);
        if (!type || !is_stored_value(isvm::type_representation(*type, ctx)) || (element && element != type))
            return Diag{DiagId::invalid_initializer, value->span, "array element type mismatch"};
        element = *type;
        values.push_back(*value);
    }
    if (!is_stored_value(isvm::type_representation(*element, ctx)))
        return Diag{DiagId::invalid_initializer, span, "array element type has no runtime storage"};
    auto type = ctx.intern_type(Array{*element, static_cast<std::int64_t>(values.size())});
    return ctx.add(ArrayInit{type, std::move(values)});
}
} // namespace islang
