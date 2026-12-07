#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_indirect(const parser::Indirect& syntax,
                                                   const semantic::LexicalScope& env, Span span) {
    if (syntax.address) {
        auto operand = resolve_compent(syntax.operand, env);
        if (!operand)
            return operand.error();
        auto type = ctx.type_of_value(operand->id);
        auto place = ctx.place_of(operand->id);
        if (!place)
            return Diag{DiagId::invalid_operation, operand->span, "address requires a place"};
        if (!type || !is_stored_value(isvm::type_representation(*type, ctx)))
            return Diag{DiagId::invalid_operation, operand->span, "place has no addressable storage"};
        if (std::holds_alternative<UnionMember>(ctx[operand->id]))
            return Diag{DiagId::invalid_operation, operand->span,
                        "cannot take an ordinary pointer to a union member"};
        if (syntax.writable && !place->may_write())
            return Diag{DiagId::invalid_operation, operand->span, "mutable address requires a writable place"};
        auto pointer = ctx.intern_type(Pointer{*type, syntax.writable});
        return ctx.add(Expr{pointer, Address{*operand, syntax.writable}});
    }
    auto operand = runtime_value(syntax.operand, env);
    if (!operand)
        return operand.error();
    auto type = ctx.type_of_value(operand->id);
    auto pointer = type ? type_if<Pointer>(&ctx[*type]) : nullptr;
    if (!pointer)
        return Diag{DiagId::invalid_operation, span, "dereference requires a pointer"};
    return ctx.add(Dereference{pointer->target, *operand});
}

Result<CompentRef> Elaborator::elaborate_pointer(const parser::Pointer& syntax, const semantic::LexicalScope& env) {
    auto target = elaborate_type(syntax.operand, env);
    if (!target)
        return target.error();
    return ctx.intern_type(Pointer{*target, syntax.writable});
}

} // namespace islang
