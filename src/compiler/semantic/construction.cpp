#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {
Result<CompentRef> Elaborator::evaluate_constscope(CompentRef id, Span span) {
    const auto& scope = ctx.constscope(id);
    if (scope.result)
        return *scope.result;
    if (scope.active)
        return Diag{DiagId::invalid_operation, span, "cyclic constscope evaluation"};
    semantic::Scope captured{nullptr, scope.captures};
    semantic::Scope local{&captured};
    const auto&     block     = std::get<parser::ConstScope>((*scope.source)[scope.definition].as);
    ctx.constscope(id).active = true;
    auto result               = construct(block.body, local, span);
    // Construction can grow the entity table and invalidate the original reference.
    auto& completed  = ctx.constscope(id);
    completed.active = false;
    if (result)
        completed.result = *result;
    return result;
}

Result<CompentRef> Elaborator::construct(const parser::Scope& block, semantic::Scope& local,
                                         Span span) {
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        if (auto expr = std::get_if<parser::DoStmt>(&item)) {
            if (auto exit = std::get_if<parser::Exit>(&parsent[expr->value].as);
                exit && exit->kind == ExitKind::done)
            {
                if (exit->value)
                    return elaborate_compent(*exit->value, local);
                return Compctx::unit;
            }
            auto value = use(expr->value, local);
            if (!value)
                return value.error();
            auto result = evaluate(*value, ctx);
            if (!result)
                return result.error();
            continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return Diag{DiagId::invalid_operation, span, "unsupported compile-time statement"};
        auto binding = use(decl->target, local);
        if (!binding)
            return binding.error();
        if (decl->label) {
            if (lookup(local.bindings, decl->label->text))
                return Diag{DiagId::duplicate_binding, decl->label->span, "duplicate binding"};
            local.bindings.emplace_back(decl->label->text, (*binding).id);
            record(decl->label->span, binding->id, OccurrenceRole::binding);
        }
    }
    if (block.tail) {
        if (auto exit = std::get_if<parser::Exit>(&parsent[*block.tail].as);
            exit && exit->kind == ExitKind::done)
        {
            if (exit->value)
                return elaborate_compent(*exit->value, local);
            return Compctx::unit;
        }
        return elaborate_compent(*block.tail, local);
    }
    return Compctx::unit;
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& decl,
                                                      semantic::Scope& env, Admission admission) {
    if (decl.label && lookup(env.bindings, decl.label->text))
        return Diag{DiagId::duplicate_binding, decl.label->span,
                    "duplicate binding '" + decl.label->text + "'"};
    bool constructed_region = false;
    auto target = elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (!target)
        return target.error();
    auto id = *target;
    if (decl.label) {
        env.bindings.emplace_back(decl.label->text, id);
        record(decl.label->span, id, OccurrenceRole::binding);
    }
    std::optional<EntRef> effect;
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if ((constructed_region || admission == Admission::unowned) &&
        std::holds_alternative<Region>(ctx[id]) && owned.insert(id).second)
        effect = EntRef{id, parsent[decl.target].span};
    return effect;
}

void Elaborator::declare_region(SemTree& scope, EntRef place, std::optional<EntRef> initial) {
    const auto* region = ctx.region_of(place.id);
    if (auto structure = std::get_if<Struct>(&ctx[region->type])) {
        // Copy references out before emitting field places, which can grow Compctx.
        auto                fields = structure->fields;
        std::vector<EntRef> arguments;
        if (initial)
            arguments = std::get<StructInit>(ctx[initial->id]).arguments;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            auto field = fields[i];
            auto value = i < arguments.size() ? std::optional{arguments[i]}
                                              : std::get<Region>(ctx[field]).initial;
            declare_region(scope, {ctx.field_place(place.id, field), place.span}, value);
        }
        return;
    }
    scope.statements.emplace_back(Declare{place, initial});
}

Result<CompentRef> Elaborator::elaborate_struct_init(const parser::StructInit& form,
                                                     const semantic::Scope&    env,
                                                     std::optional<CompentRef> expected) {
    auto type = [&]() -> Result<CompentRef> {
        auto name = std::get_if<parser::Name>(&parsent[form.type].as);
        if (name && name->text == "_") {
            if (!expected)
                return Diag{DiagId::expected_type, name->span, "cannot infer struct type for '_'"};
            return *expected;
        }
        return elaborate_type(form.type, env);
    }();
    if (!type)
        return type.error();
    const auto* structure = std::get_if<Struct>(&ctx[*type]);
    if (!structure)
        return Diag{DiagId::expected_type, parsent[form.type].span, "expected struct type"};
    if (form.arguments.size() > structure->fields.size())
        return Diag{DiagId::invalid_initializer,
                    parsent[form.arguments[structure->fields.size()]].span,
                    "too many struct initializer arguments"};

    StructInit init{*type, {}};
    auto       fields = structure->fields;
    for (std::size_t i = 0; i < form.arguments.size(); ++i) {
        auto                      arg        = form.arguments[i];
        auto                      field_type = std::get<Region>(ctx[fields[i]]).type;
        EntRef                    value;
        std::optional<CompentRef> value_type;
        if (auto nested = std::get_if<parser::StructInit>(&parsent[arg].as)) {
            auto id = elaborate_struct_init(*nested, env, field_type);
            if (!id)
                return id.error();
            value      = {*id, parsent[arg].span};
            value_type = std::get<StructInit>(ctx[*id]).type;
        } else {
            auto operand = runtime_value(arg, env, field_type);
            if (!operand)
                return operand.error();
            value      = *operand;
            value_type = ctx.type_of_value(value.id);
        }
        if (value_type != field_type)
            return Diag{DiagId::invalid_initializer, value.span,
                        "struct field initializer type mismatch"};
        init.arguments.push_back(value);
    }
    return ctx.add(std::move(init));
}

Result<CompentRef> Elaborator::region(const parser::Let& form, const semantic::Scope& env,
                                      Span span, bool* constructed_region) {
    std::optional<CompentRef> type;
    if (form.type) {
        auto declared = elaborate_type(*form.type, env);
        if (!declared)
            return declared.error();
        type = *declared;
    }
    std::optional<EntRef> initializer;
    if (form.initial) {
        auto initial = [&]() -> Result<EntRef> {
            if (auto init = std::get_if<parser::StructInit>(&parsent[*form.initial].as)) {
                auto id = elaborate_struct_init(*init, env, type);
                if (!id)
                    return id.error();
                return EntRef{*id, parsent[*form.initial].span};
            }
            if (auto literal = std::get_if<parser::Literal>(&parsent[*form.initial].as)) {
                auto id = elaborate_literal(*literal, parsent[*form.initial].span, type);
                if (!id)
                    return id.error();
                return EntRef{*id, parsent[*form.initial].span};
            }
            return use(*form.initial, env);
        }();
        if (!initial)
            return initial.error();

        if (auto init = std::get_if<StructInit>(&ctx[initial->id])) {
            if (type && *type != init->type)
                return Diag{DiagId::invalid_initializer, initial->span,
                            "incompatible struct initializer"};
            type        = init->type;
            initializer = *initial;
        } else {
            auto kind = ctx.value_type(initial->id);
            if (!is_scalar(kind) || (type && ctx.value_type_of(*type) != kind))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "incompatible region initializer"};
            type        = ctx.type_of_value(initial->id);
            initializer = as_value(*initial);
        }
    }
    if (!type)
        return Diag{DiagId::expected_type, span, "region requires a type or initializer"};
    if (constructed_region)
        *constructed_region = true;
    auto access = form.mut ? RegionAccess::writable : RegionAccess::immutable;
    return ctx.add(Region{*type, access, initializer});
}
} // namespace islang
