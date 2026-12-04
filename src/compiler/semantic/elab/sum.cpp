#include "elaborator.hpp"

namespace islang {

EntRef Elaborator::variant_test(EntRef subject, const EnumVariant& variant) {
    auto usize = ctx.basetype(ValueType::usize);
    auto tag = ctx.add(Expr{usize, EnumComponent{subject, true}});
    auto index = ctx.intern_literal(Number{ValueType::usize, variant.index});
    return {ctx.add(Expr{Compctx::bool_type,
                        Comparison{Relation::equal, {tag, subject.span}, {index, subject.span}}}),
            subject.span};
}

EntRef Elaborator::variant_payload(EntRef subject, const EnumVariant& variant) {
    if (variant.payload == Compctx::unit)
        return {Compctx::unit, subject.span};
    return {ctx.add(Expr{variant.payload, EnumComponent{subject, false}}), subject.span};
}

Result<EntRef> Elaborator::inject_sum(EntRef value, CompentRef sum) {
    const auto type = ctx.type_of_value(value.id);
    if (type == sum || type == Compctx::never_type)
        return value;
    if (type) {
        if (auto variant = ctx.sum_variant(sum, *type))
            return EntRef{ctx.add(EnumInit{*variant, value}), value.span};
    }

    const auto* source = type ? std::get_if<Sum>(&ctx[*type]) : nullptr;
    const Diag mismatch{DiagId::invalid_operation, value.span,
                        "value type is not an alternative of the sum"};
    if (!source)
        return mismatch;

    std::vector<std::pair<EnumVariant, CompentRef>> alternatives;
    for (auto ref : source->variants) {
        const auto variant = std::get<EnumVariant>(ctx[ref]);
        auto destination = ctx.sum_variant(sum, variant.payload);
        if (!destination)
            return mismatch;
        alternatives.emplace_back(variant, *destination);
    }

    // Widening remaps the discriminant and shares a single evaluation of the source.
    auto saved = ctx.add(Region{*type, RegionAccess::immutable, value});
    auto subject = read_value({saved, value.span});
    SemTree program{};
    program.statements.emplace_back(Declare{{saved, value.span}, value});
    program.result = sum;
    for (auto it = alternatives.rbegin(); it != alternatives.rend(); ++it) {
        const auto& [variant, destination] = *it;
        auto payload = variant_payload(subject, variant);
        EntRef injected{ctx.add(EnumInit{destination, payload}), value.span};
        if (program.tail) {
            auto test = variant_test(subject, variant);
            injected.id = ctx.add(Expr{sum, Conditional{test, injected, *program.tail}});
        }
        program.tail = injected;
    }
    return EntRef{ctx.add(Scope{std::move(program)}), value.span};
}

Result<EntRef> Elaborator::runtime_sum_value(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                             CompentRef sum) {
    const auto& syntax = parsent[ref];
    const auto* literal = std::get_if<parser::Literal>(&syntax.as);
    const auto* array = std::get_if<parser::ArrayInit>(&syntax.as);
    const auto* tuple = std::get_if<parser::Tuple>(&syntax.as);
    const auto* init = std::get_if<parser::BracedInit>(&syntax.as);
    const bool number = literal && !literal->suffix &&
                        std::holds_alternative<std::string>(literal->value);
    const auto* name = init ? std::get_if<parser::Name>(&parsent[init->type].as) : nullptr;
    const bool implicit_init = name && name->text == "_";
    std::optional<CompentRef> expected;
    if (number || array || tuple || implicit_init) {
        auto provides_context = [&](CompentRef payload) {
            if (number) {
                const auto type = ctx.value_type_of(payload);
                return is_number(type) && (!literal->real || is_float(type));
            }
            if (array) {
                const auto* shape = std::get_if<Array>(&ctx[payload]);
                return shape && static_cast<std::uint64_t>(shape->extent) == array->elements.size();
            }
            if (tuple) {
                const auto* shape = std::get_if<Tuple>(&ctx[payload]);
                return shape && shape->parts.size() == tuple->parts.size();
            }
            return std::holds_alternative<Struct>(ctx[payload]) ||
                   std::holds_alternative<Union>(ctx[payload]);
        };
        for (auto variant : std::get<Sum>(ctx[sum]).variants) {
            const auto payload = std::get<EnumVariant>(ctx[variant]).payload;
            if (!provides_context(payload))
                continue;
            if (expected) {
                if (number)
                    return Diag{DiagId::invalid_literal, syntax.span,
                                "ambiguous numeric literal in sum; specify a type suffix"};
                // A value that already determines its own type can still be injected.
                expected.reset();
                break;
            }
            expected = payload;
        }
    }
    auto value = runtime_value(ref, env, expected);
    if (!value)
        return value.error();
    return inject_sum(*value, sum);
}

Result<CompentRef> Elaborator::elaborate_sum(const parser::SumType& syntax, const semantic::LexicalScope& env) {
    std::vector<CompentRef> types;
    types.reserve(syntax.alternatives.size());
    for (auto alternative : syntax.alternatives) {
        auto type = elaborate_type(alternative, env);
        if (!type)
            return type.error();
        types.push_back(*type);
    }
    return ctx.intern_sum(types);
}

} // namespace islang
