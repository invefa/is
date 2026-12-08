#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>
#include <set>

namespace islang {
Result<CompentRef> Elaborator::elaborate_enum(const parser::Enum&    syntax,
                                              const semantic::LexicalScope& env, Span span) {
    semantic::LexicalScope local{&env};
    local.references.definition_boundary = true;
    local.composite_module = sources ? sources->containing(span).origin : 0;
    const auto first_occurrence = trace ? trace->occurrences.size() : 0;
    std::vector<CompentRef> regions;
    auto add_variant = [&](CompentRef target, bool constructed, bool is_static, Span where) -> Status {
        const auto* region = std::get_if<Region>(&ctx[target]);
        if (!region || is_static || region->is_static || region->initial)
            return Diag{DiagId::invalid_initializer, where,
                        "enum variant requires an uninitialized, non-static region"};
        if (std::ranges::find(regions, target) == regions.end()) {
            if (!constructed)
                return Diag{DiagId::invalid_initializer, where, "enum variant must belong to this enum"};
            ctx.inherit_region_access(target);
            regions.push_back(target);
        }
        return std::monostate{};
    };
    for (const auto& statement : syntax.body.statements) {
        if (const auto* expr = std::get_if<parser::DoStmt>(&statement)) {
            if (auto form = expanding_statement(expr->value)) {
                auto expanded = expand_form_members(*form, local, false);
                if (!expanded)
                    return expanded.error();
                for (const auto& member : expanded->bindings)
                    if (auto status = add_variant(member.binding.target, member.constructed_region,
                                                  member.is_static, parsent[*form].span); !status)
                        return status.error();
                continue;
            }
        }
        const auto* declaration = std::get_if<parser::Declaration>(&statement);
        if (!declaration)
            return Diag{DiagId::invalid_operation, span, "enum requires named variant region declarations"};
        auto decl = resolve_binding(*declaration, local);
        if (!decl)
            return decl.error();
        if (!decl->label)
            return Diag{DiagId::invalid_operation, span, "enum requires named variant region declarations"};
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text))
            return Diag{DiagId::duplicate_binding, name.span, "duplicate enum variant '" + name.text + "'"};

        bool constructed = false;
        auto target = elaborate_compent(decl->target, local, Access::normal, &constructed);
        if (!target)
            return target.error();
        if (auto status = add_variant(*target, constructed, decl->is_static, name.span); !status)
            return status.error();
        if (auto status = check_constraint(decl->constraint, *target, local); !status)
            return status.error();
        auto private_module = decl->exported ? std::nullopt : local.composite_module;
        local.bindings.emplace_back(name.text, *target, name.span, std::nullopt, false, private_module);
    }
    if (syntax.body.tail)
        return Diag{DiagId::invalid_operation, parsent[*syntax.body.tail].span,
                    "enum requires named variant region declarations"};
    auto result = ctx.intern_enum(regions, local.bindings);
    ctx.define_type_in(result, *local.composite_module);
    if (trace) {
        const auto& enumeration = type_as<Enum>(ctx[result]);
        for (auto i = first_occurrence; i < trace->occurrences.size(); ++i) {
            auto& occurrence = trace->occurrences[i];
            if (occurrence.role != OccurrenceRole::reference)
                continue;
            auto region = std::ranges::find(regions, occurrence.compent);
            if (region != regions.end())
                occurrence.compent = enumeration.variants[region - regions.begin()].target;
        }
        for (const auto& member : local.bindings)
            if (member.declaration)
                record(*member.declaration, *lookup(enumeration.members, member.name), OccurrenceRole::member);
    }
    return result;
}

Result<CompentRef> Elaborator::elaborate_enum_init(const parser::BracedInit& syntax,
                                                   const semantic::LexicalScope& env, CompentRef type) {
    const auto span = parsent[syntax.type].span;
    if (!syntax.arguments.empty() || !syntax.body || syntax.body->statements.size() != 1)
        return Diag{DiagId::invalid_initializer, span, "enum constructor requires exactly one variant assignment"};
    const auto* assignment = std::get_if<parser::Assignment>(&syntax.body->statements.front());
    if (!assignment || !assignment->compound.empty())
        return Diag{DiagId::invalid_initializer, span, "enum constructor requires exactly one variant assignment"};

    const auto& lhs = parsent[assignment->lhs];
    const auto* selection = std::get_if<parser::Dot>(&lhs.as);
    const auto* subject = selection ? std::get_if<parser::Name>(&parsent[selection->lhs].as) : nullptr;
    const auto* member = selection ? std::get_if<parser::Name>(&parsent[selection->rhs].as) : nullptr;
    if (!subject || subject->text != "_" || !member)
        return Diag{DiagId::invalid_initializer, lhs.span, "expected an enum variant selector '_.name'"};

    const auto* binding = lookup_member(type, member->text, member->span, &env);
    if (!binding)
        return unavailable_member({DiagId::unknown_member, member->span, "unknown enum variant '" + member->text + "'"}, env);
    const auto variant = binding->target;
    record_dot_selection(assignment->lhs, {SemanticTrace::SelectorKind::enum_variant});
    record(member->span, variant, OccurrenceRole::reference, binding->declaration);
    return initialize_variant(variant, assignment->rhs, env);
}

Result<CompentRef> Elaborator::initialize_variant(CompentRef id, parser::ParsentRef payload,
                                                   const semantic::LexicalScope& env) {
    const auto type = std::get<EnumVariant>(ctx[id]).payload;
    const auto span = parsent[payload].span;
    if (type != Compctx::unit && !is_stored_value(isvm::type_representation(type, ctx)))
        return Diag{DiagId::invalid_initializer, span, "enum payload has no runtime storage"};
    auto value = runtime_value(payload, env, type);
    if (!value)
        return value.error();
    if (ctx.type_of_value(value->id) != type)
        return Diag{DiagId::invalid_initializer, span, "enum payload type mismatch"};
    return ctx.add(EnumInit{id, value->id == Compctx::unit ? std::nullopt : std::optional{*value}});
}

Result<CompentRef> Elaborator::construct_variant(CompentRef id, const parser::Call& call,
                                                  const semantic::LexicalScope& env, Span span) {
    const auto variant = std::get<EnumVariant>(ctx[id]);
    const auto lower = [&](EnumPayload payload, std::optional<EntRef> value) {
        if (trace) {
            auto& site = trace->enum_calls[{span.begin, span.end}];
            if (!site.saw_variant && !site.saw_function)
                site.selection = EnumCall{id, payload};
            else if (site.selection &&
                     (site.selection->variant != id || site.selection->payload != payload))
                site.selection.reset();
            site.saw_variant = true;
            record_type_path(parsent[call.callee].span, variant.owner, env);
            if (payload == EnumPayload::structure)
                record_type_path(span, variant.payload, env);
        }
        return ctx.add(EnumInit{id, value});
    };
    if (variant.payload == Compctx::unit) {
        if (!call.arguments.empty())
            return Diag{DiagId::invalid_initializer, span, "enum variant has no payload"};
        return lower(EnumPayload::unit, {});
    }
    if (!is_stored_value(isvm::type_representation(variant.payload, ctx)))
        return Diag{DiagId::invalid_initializer, span, "enum payload has no runtime storage"};

    if (call.arguments.size() == 1) {
        auto value = runtime_value(call.arguments.front(), env, variant.payload);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) == variant.payload)
            return lower(EnumPayload::single, *value);
    }

    // A positional constructor can supply the fields of a compound payload directly.
    std::vector<CompentRef> parts;
    const auto& payload = ctx[variant.payload];
    const auto* tuple = type_if<Tuple>(&payload);
    const auto* structure = type_if<Struct>(&payload);
    if (tuple) {
        parts = tuple->parts;
    } else if (structure) {
        for (auto field : structure->fields)
            parts.push_back(ctx.region_of(field)->type);
    } else {
        return Diag{DiagId::invalid_initializer, span, "enum payload type mismatch"};
    }
    if (call.arguments.size() > parts.size() || (tuple && parts.size() != call.arguments.size()))
        return Diag{DiagId::invalid_initializer, span, "wrong enum payload argument count"};
    if (structure)
        for (auto i = call.arguments.size(); i < parts.size(); ++i)
            if (!ctx.field_initializer(structure->fields[i], {}, i, span))
                return Diag{DiagId::invalid_initializer, span, "enum struct payload is missing a required field"};

    bool tuple_payload = tuple != nullptr;
    std::vector<EntRef> arguments;
    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
        auto value = runtime_value(call.arguments[i], env, parts[i]);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != parts[i])
            return Diag{DiagId::invalid_initializer, value->span, "enum payload component type mismatch"};
        arguments.push_back(*value);
    }
    auto packed = tuple_payload ? ctx.add(TupleInit{variant.payload, std::move(arguments)})
                                : ctx.add(StructInit{variant.payload, std::move(arguments)});
    return lower(tuple_payload ? EnumPayload::tuple : EnumPayload::structure, EntRef{packed, span});
}
} // namespace islang
