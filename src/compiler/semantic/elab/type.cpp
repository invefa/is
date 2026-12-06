#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_type(parser::ParsentRef ref, const semantic::LexicalScope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*id]))
        return proto->signature;
    if (!ctx.is_type(*id))
        return Diag{DiagId::expected_type, parsent[ref].span,
                    "expected type, found " + ctx.describe_compent(*id)};
    return id;
}

Result<CompentRef> Elaborator::elaborate_type_expression(const parser::Type& syntax, const semantic::LexicalScope& env) {
    auto operand = resolve_compent(syntax.type, env);
    if (!operand)
        return operand.error();
    if (auto proto = std::get_if<FnProto>(&ctx[operand->id]))
        return ctx.add(Nominal{proto->signature});
    if (ctx.is_type(operand->id)) {
        auto underlying = operand->id;
        while (const auto* nominal = type_if<Nominal>(&ctx[underlying]))
            underlying = nominal->underlying;
        return ctx.add(Nominal{underlying});
    }
    if (auto type = ctx.type_of_value(operand->id))
        return *type;
    return Diag{DiagId::expected_type, operand->span, "type requires a type or typed value"};
}

} // namespace islang
