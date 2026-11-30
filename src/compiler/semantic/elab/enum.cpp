#include "elaborator.hpp"
#include <set>

namespace islang {
Result<CompentRef> Elaborator::construct_variant(CompentRef id, const parser::Call& call,
                                                  const semantic::Scope& env, Span span) {
    const auto variant = std::get<EnumVariant>(ctx[id]);
    if (variant.payload == Compctx::unit) {
        if (!call.arguments.empty())
            return Diag{DiagId::invalid_initializer, span, "enum variant has no payload"};
        return ctx.add(EnumInit{id, {}});
    }
    if (!is_stored_value(ctx.value_type_of(variant.payload)))
        return Diag{DiagId::invalid_initializer, span, "enum payload has no runtime storage"};

    if (call.arguments.size() == 1) {
        auto value = runtime_value(call.arguments.front(), env, variant.payload);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) == variant.payload)
            return ctx.add(EnumInit{id, *value});
    }

    // A positional constructor can supply the fields of a compound payload directly.
    std::vector<CompentRef> parts;
    const auto& payload = ctx[variant.payload];
    const auto* tuple = std::get_if<Tuple>(&payload);
    if (tuple) {
        parts = tuple->parts;
    } else if (auto structure = std::get_if<Struct>(&payload)) {
        for (auto field : structure->fields)
            parts.push_back(ctx.region_of(field)->type);
    } else {
        return Diag{DiagId::invalid_initializer, span, "enum payload type mismatch"};
    }
    if (parts.size() != call.arguments.size())
        return Diag{DiagId::invalid_initializer, span, "wrong enum payload argument count"};

    bool tuple_payload = tuple != nullptr;
    std::vector<EntRef> arguments;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        auto value = runtime_value(call.arguments[i], env, parts[i]);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != parts[i])
            return Diag{DiagId::invalid_initializer, value->span, "enum payload component type mismatch"};
        arguments.push_back(*value);
    }
    auto packed = tuple_payload ? ctx.add(TupleInit{variant.payload, std::move(arguments)})
                                : ctx.add(StructInit{variant.payload, std::move(arguments)});
    return ctx.add(EnumInit{id, EntRef{packed, span}});
}

Result<CompentRef> Elaborator::elaborate_match(const parser::Match& form, const semantic::Scope& env,
                                                Span span, std::optional<CompentRef> expected) {
    auto subject = runtime_value(form.subject, env);
    if (!subject)
        return subject.error();
    auto type = ctx.type_of_value(subject->id);
    auto enumeration = type ? std::get_if<Enum>(&ctx[*type]) : nullptr;
    if (!enumeration || enumeration->variants.empty())
        return Diag{DiagId::invalid_operation, subject->span, "match requires a nonempty enum type"};

    const auto variant_count = enumeration->variants.size();
    std::set<std::size_t> covered;
    std::optional<CompentRef> result;
    bool fallback = false;
    Match match{*subject, {}};
    for (const auto& arm : form.arms) {
        auto arm_span = parsent[arm.value].span;
        if (fallback || covered.size() == variant_count)
            return Diag{DiagId::invalid_operation, arm_span, "unreachable match arm"};

        semantic::Scope local{&env};
        std::optional<std::size_t> ordinal;
        std::optional<CompentRef> binding;
        if (arm.variant) {
            const auto& pattern = parsent[*arm.variant];
            auto target = [&]() -> Result<CompentRef> {
                if (auto name = std::get_if<parser::Name>(&pattern.as)) {
                    if (auto member = lookup_member(*type, name->text)) {
                        record(name->span, member->target, OccurrenceRole::reference, member->declaration);
                        return member->target;
                    }
                }
                return elaborate_compent(*arm.variant, env);
            }();
            if (!target)
                return target.error();
            auto variant = std::get_if<EnumVariant>(&ctx[*target]);
            if (!variant || variant->owner != *type)
                return Diag{DiagId::invalid_operation, pattern.span, "pattern belongs to a different enum"};
            ordinal = variant->index;
            if (!covered.insert(*ordinal).second)
                return Diag{DiagId::invalid_operation, pattern.span, "duplicate match variant"};
            if (arm.payload) {
                if (variant->payload == Compctx::unit)
                    return Diag{DiagId::invalid_operation, arm.payload->span, "variant has no payload"};
                if (arm.payload->text != "_") {
                    binding = ctx.add(Region{variant->payload, RegionAccess::immutable, {}});
                    local.bindings.emplace_back(arm.payload->text, *binding, arm.payload->span);
                    record(arm.payload->span, *binding, OccurrenceRole::binding);
                }
            }
        } else {
            fallback = true;
        }

        auto value = runtime_value(arm.value, local, expected ? expected : result);
        if (!value)
            return value.error();
        auto arm_type = ctx.type_of_value(value->id);
        if (arm_type != Compctx::never_type) {
            if (!arm_type || (result && result != arm_type) || (expected && expected != arm_type))
                return Diag{DiagId::invalid_operation, arm_span, "match arm result type mismatch"};
            result = arm_type;
        }
        match.arms.push_back({ordinal, binding, *value});
    }
    if (!fallback && covered.size() != variant_count)
        return Diag{DiagId::invalid_operation, span, "non-exhaustive match"};
    return ctx.add(Expr{result.value_or(Compctx::never_type), std::move(match)});
}
} // namespace islang
