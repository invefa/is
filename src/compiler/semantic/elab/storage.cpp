#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_slice(const parser::Slice& form,
                                                const semantic::Scope& env, Span span) {
    auto base = use(form.base, env);
    if (!base)
        return base.error();
    if (!form.range) {
        if (!ctx.is_type(base->id))
            return Diag{DiagId::expected_type, base->span, "empty brackets require an element type"};
        return ctx.intern_type(Slice{base->id});
    }

    auto type = ctx.type_of_value(base->id);
    auto array = type ? std::get_if<Array>(&ctx[*type]) : nullptr;
    auto slice = type ? std::get_if<Slice>(&ctx[*type]) : nullptr;
    if (!array && !slice)
        return Diag{DiagId::invalid_operation, span, "slice requires an array or slice value"};
    auto element = array ? array->element : slice->element;
    SliceRange range{as_value(*base), {}, {}};
    for (auto [ref, bound] : {std::pair{form.lower, &range.lower},
                              std::pair{form.upper, &range.upper}}) {
        if (!ref)
            continue;
        auto value = runtime_value(*ref, env);
        if (!value)
            return value.error();
        if (!is_integer(ctx.value_type(value->id)))
            return Diag{DiagId::invalid_operation, value->span, "slice bound requires an integer"};
        *bound = *value;
    }
    auto result = ctx.intern_type(Slice{element});
    return ctx.add(Expr{result, std::move(range)});
}

Result<CompentRef> Elaborator::elaborate_indirect(const parser::Indirect& form,
                                                   const semantic::Scope& env, Span span) {
    if (form.address) {
        auto operand = use(form.operand, env);
        if (!operand)
            return operand.error();
        auto type = ctx.type_of_value(operand->id);
        auto place = ctx.place_of(operand->id);
        if (auto receiver = env.construction_subject();
            receiver && place && place->root == receiver)
            return Diag{DiagId::invalid_operation, operand->span,
                        "cannot take the address of a region under construction"};
        if (std::holds_alternative<UnionMember>(ctx[operand->id]))
            return Diag{DiagId::invalid_operation, span, "address requires an independent region"};
        if (!place || !type || !is_stored_value(ctx.value_type_of(*type)))
            return Diag{DiagId::invalid_operation, span, "address requires a stored region"};
        auto pointer = ctx.intern_type(Pointer{*type});
        return ctx.add(Expr{pointer, Address{*operand}});
    }
    auto operand = runtime_value(form.operand, env);
    if (!operand)
        return operand.error();
    auto type = ctx.type_of_value(operand->id);
    auto pointer = type ? std::get_if<Pointer>(&ctx[*type]) : nullptr;
    if (!pointer)
        return Diag{DiagId::invalid_operation, span, "dereference requires a pointer"};
    return ctx.add(Dereference{pointer->target, *operand});
}
} // namespace islang
