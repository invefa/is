#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_slice(const parser::Slice& syntax,
                                                const semantic::LexicalScope& env, Span span) {
    auto base = resolve_compent(syntax.base, env);
    if (!base)
        return base.error();
    if (!syntax.range) {
        if (!ctx.is_type(base->id))
            return Diag{DiagId::expected_type, base->span, "empty brackets require an element type"};
        if (std::get<Type>(ctx[base->id]).stub)
            return Diag{DiagId::expected_type, base->span, "type stub has no implementation"};
        return ctx.intern_type(Slice{base->id});
    }

    auto type = ctx.type_of_value(base->id);
    auto array = type ? type_if<Array>(&ctx[*type]) : nullptr;
    auto slice = type ? type_if<Slice>(&ctx[*type]) : nullptr;
    if (!array && !slice)
        return Diag{DiagId::invalid_operation, span, "slice requires an array or slice value"};
    auto element = array ? array->element : slice->element;
    SliceRange range{read_value(*base), {}, {}};
    for (auto [ref, bound] : {std::pair{syntax.lower, &range.lower},
                              std::pair{syntax.upper, &range.upper}}) {
        if (!ref)
            continue;
        auto value = runtime_value(*ref, env);
        if (!value)
            return value.error();
        if (!is_integer(ctx.value_basetype(value->id)))
            return Diag{DiagId::invalid_operation, value->span, "slice bound requires an integer"};
        *bound = *value;
    }
    auto result = ctx.intern_type(Slice{element});
    return ctx.add(Expr{result, std::move(range)});
}
} // namespace islang
