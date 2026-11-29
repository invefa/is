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
    const auto& definition = (*scope.source)[scope.definition];
    const auto& block = std::get<parser::ConstScope>(definition.as);
    ctx.constscope(id).active = true;
    auto result = construct(block.body, local, definition.span, Construction::constscope);
    // Construction can grow the entity table and invalidate the original reference.
    auto& completed  = ctx.constscope(id);
    completed.active = false;
    if (!result)
        return result.error();
    completed.result = result->entity;
    return result->entity;
}

Result<Elaborator::Constructed> Elaborator::construct_expression(
    parser::ParsentRef ref, const semantic::Scope& env, Construction mode, ConstructUse position) {
    const auto& node = parsent[ref];
    if (auto exit = std::get_if<parser::Exit>(&node.as); exit && exit->kind == ExitKind::done) {
        if (!exit->value)
            return Constructed{Compctx::unit, true};
        auto result = construct_expression(*exit->value, env, mode, ConstructUse::entity);
        if (!result)
            return result.error();
        return Constructed{result->entity, true};
    }

    if (mode == Construction::form) {
        auto entity = use(ref, env);
        if (!entity)
            return entity.error();
        if (position == ConstructUse::statement) {
            auto result = eval_constant(*entity);
            if (!result)
                return result.error();
        }
        return Constructed{entity->id};
    }

    if (auto group = std::get_if<parser::Group>(&node.as); group && group->inner)
        return construct_expression(*group->inner, env, mode, position);

    if (auto branch = std::get_if<parser::Conditional>(&node.as)) {
        auto condition = construct_expression(branch->condition, env, mode, ConstructUse::condition);
        if (!condition || condition->done)
            return condition;
        if (condition->entity != Compctx::boolean(true) &&
            condition->entity != Compctx::boolean(false))
            return Diag{DiagId::invalid_operation, parsent[branch->condition].span,
                        "expected bool condition"};

        auto selected = condition->entity == Compctx::boolean(true)
            ? std::optional{branch->consequent} : branch->alternative;
        if (!selected)
            return Constructed{Compctx::unit};

        const auto& body = parsent[*selected];
        auto result = [&]() -> Result<Constructed> {
            if (auto block = std::get_if<parser::Scope>(&body.as)) {
                semantic::Scope local{&env};
                return construct(*block, local, body.span, mode, position);
            }
            return construct_expression(*selected, env, mode, position);
        }();
        if (result && !result->done)
            record(node.span, result->entity, OccurrenceRole::expression);
        return result;
    }

    auto entity = [&]() -> Result<CompentRef> {
        if (auto binary = std::get_if<parser::Binary>(&node.as);
            binary && (binary->op == "==" || binary->op == "!="))
        {
            auto comparison = constexpr_comparison(*binary, env);
            if (comparison)
                record(node.span, *comparison, OccurrenceRole::expression);
            return comparison;
        }
        return elaborate_compent(ref, env);
    }();
    if (!entity)
        return entity.error();

    const auto& compent = ctx[*entity];
    if (std::holds_alternative<Scope>(compent)) {
        if (position == ConstructUse::condition)
            return Diag{DiagId::runtime_dependency, node.span,
                        "ordinary scope requires explicit const in a compile-time condition"};
        return Constructed{*entity};
    }
    const bool expression = std::holds_alternative<Expr>(compent) ||
                            std::holds_alternative<ArrayInit>(compent) ||
                            (std::holds_alternative<ArrayIndex>(compent) && !ctx.storage_root(*entity));
    if (position == ConstructUse::entity && !expression)
        return Constructed{*entity};

    auto constant = eval_constant(as_value({*entity, node.span}));
    if (constant)
        return Constructed{*constant};

    const bool can_defer = position == ConstructUse::entity &&
                           !std::holds_alternative<parser::While>(node.as);
    if (!can_defer || constant.error().code != DiagId::runtime_dependency)
        return constant.error();
    if (warnings && deferred_expressions.insert(*entity).second) {
        auto warning = constant.error();
        warning.severity = Severity::warning;
        warning.message += "; expression will execute at runtime when used";
        warnings->push_back(std::move(warning));
    }
    return Constructed{*entity};
}

Result<Elaborator::Constructed> Elaborator::construct(const parser::Scope& block,
    semantic::Scope& local, Span span, Construction mode, ConstructUse tail_use) {
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }
        if (auto expr = std::get_if<parser::DoStmt>(&item)) {
            auto value = construct_expression(expr->value, local, mode, ConstructUse::statement);
            if (!value || value->done)
                return value;
            continue;
        }
        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return Diag{DiagId::invalid_operation, span, "unsupported compile-time statement"};
        if (decl->label && lookup(local.bindings, decl->label->text))
            return Diag{DiagId::duplicate_binding, decl->label->span, "duplicate binding"};
        auto binding = construct_expression(decl->target, local, mode, ConstructUse::entity);
        if (!binding || binding->done)
            return binding;
        if (decl->label) {
            local.bindings.emplace_back(decl->label->text, binding->entity, decl->label->span);
            record(decl->label->span, binding->entity, OccurrenceRole::binding);
        }
    }
    if (block.tail)
        return construct_expression(*block.tail, local, mode, tail_use);
    return Constructed{Compctx::unit};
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
        env.bindings.emplace_back(decl.label->text, id, decl.label->span);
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
            record(value.span, value.id, OccurrenceRole::expression);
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
            const auto& syntax = parsent[*form.initial];
            const auto* term = &syntax;
            while (auto group = std::get_if<parser::Group>(&term->as)) {
                if (!group->inner)
                    break;
                term = &parsent[*group->inner];
            }
            if (auto init = std::get_if<parser::StructInit>(&syntax.as)) {
                auto id = elaborate_struct_init(*init, env, type);
                if (!id)
                    return id.error();
                record(syntax.span, *id, OccurrenceRole::expression);
                return EntRef{*id, syntax.span};
            }
            if (std::holds_alternative<parser::Literal>(term->as) ||
                std::holds_alternative<parser::ArrayInit>(term->as))
                return runtime_value(*form.initial, env, type);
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
            auto initial_type = ctx.type_of_value(initial->id);
            if (!is_stored_value(ctx.value_type(initial->id)) || (type && type != initial_type))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "incompatible region initializer"};
            type        = initial_type;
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
