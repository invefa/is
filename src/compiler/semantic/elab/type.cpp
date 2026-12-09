#include "elaborator.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_type(parser::ParsentRef ref, const semantic::LexicalScope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*id]))
        return proto->signature;
    if (const auto* type = std::get_if<Type>(&ctx[*id]); type && type->stub)
        return Diag{DiagId::expected_type, parsent[ref].span, "type stub has no implementation"};
    if (!ctx.is_type(*id))
        return Diag{DiagId::expected_type, parsent[ref].span,
                    "expected type, found " + ctx.describe_compent(*id)};
    return id;
}

Result<CompentRef> Elaborator::elaborate_type_expression(const parser::Type& syntax, const semantic::LexicalScope& env,
                                                        Span span) {
    if (const auto* stub = std::get_if<parser::Stub>(&parsent[syntax.type].as)) {
        if (!stub->implementation) {
            if (warnings)
                warnings->push_back({DiagId::invalid_operation, span, "type stub has no implementation", Severity::note});
            return ctx.add(Type{BaseType{ValueType::unavailable}, true});
        }
        const auto& name = *stub->implementation;
        if (name.text == "bool") return Compctx::bool_type;
        if (name.text == "str") return Compctx::str_type;
        if (name.text == "char") return ctx.basetype(ValueType::character);
        for (auto number : numeric_types)
            if (name.text == number_name(number))
                return ctx.basetype(number);
        return Diag{DiagId::invalid_operation, name.span, "unknown compiler type implementation '" + name.text + "'"};
    }
    auto operand = resolve_compent(syntax.type, env);
    if (!operand)
        return operand.error();
    auto nominal_type = [&](CompentRef underlying) {
        const auto id = ctx.add(Nominal{underlying});
        ctx.define_type_in(id, sources ? sources->containing(span).origin : 0);
        return id;
    };
    if (auto proto = std::get_if<FnProto>(&ctx[operand->id]))
        return nominal_type(proto->signature);
    if (const auto* type = std::get_if<Type>(&ctx[operand->id]); type && type->stub)
        return Diag{DiagId::expected_type, operand->span, "type stub has no implementation"};
    if (ctx.is_type(operand->id)) {
        auto underlying = operand->id;
        while (const auto* nominal = type_if<Nominal>(&ctx[underlying]))
            underlying = nominal->underlying;
        return nominal_type(underlying);
    }
    if (auto type = ctx.type_of_value(operand->id))
        return *type;
    return Diag{DiagId::expected_type, operand->span, "type requires a type or typed value"};
}

} // namespace islang
