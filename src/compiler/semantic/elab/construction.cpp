#include "elaborator.hpp"
#include "compiler/semantic/captures.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <algorithm>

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
    completed.result = result->compent;
    return result->compent;
}

Result<Elaborator::Constructed> Elaborator::construct_expression(
    parser::ParsentRef ref, const semantic::Scope& env, Construction mode, ConstructUse position) {
    const auto& node = parsent[ref];
    if (auto exit = std::get_if<parser::Exit>(&node.as); exit && exit->kind == ExitKind::done) {
        std::optional<ExitId> destination;
        if (exit->label) {
            auto target = find_exit_label(*exit->label, env, true);
            if (!target)
                return target.error();
            destination = (*target)->id;
        }
        if (!exit->value)
            return Constructed{Compctx::unit, true, destination};
        auto result = construct_expression(*exit->value, env, mode, ConstructUse::compent);
        if (!result || result->done)
            return result;
        return Constructed{result->compent, true, destination};
    }

    if (auto block = std::get_if<parser::Scope>(&node.as); block && !block->introduces_done) {
        if (mode == Construction::form && block->demand_regions && !block->comptime_bindings) {
            const bool exits_form = std::ranges::any_of(parsent.nodes, [&](const parser::AstNode& term) {
                const auto* exit = std::get_if<parser::Exit>(&term.as);
                return exit && exit->kind == ExitKind::done &&
                    node.span.begin <= term.span.begin && term.span.end <= node.span.end;
            });
            if (!exits_form) {
                auto result = elaborate_compent(ref, env);
                if (!result)
                    return result.error();
                return Constructed{*result};
            }
        }
        semantic::Scope local{&env};
        return construct(*block, local, node.span, mode, position);
    }

    if (auto group = std::get_if<parser::Group>(&node.as); group && group->inner)
        return construct_expression(*group->inner, env, mode, position);

    // A binding takes the compent as written. Explicit const still asks elab to evaluate.
    if (position == ConstructUse::binding && !std::holds_alternative<parser::ConstScope>(node.as)) {
        auto compent = elaborate_compent(ref, env);
        if (!compent)
            return compent.error();
        return Constructed{*compent};
    }

    if (auto assign = std::get_if<parser::Assignment>(&node.as)) {
        const bool defer = position == ConstructUse::compent;
        auto value = assignment_value(*assign, env, defer);
        if (!value)
            return value.error();
        if (!defer) {
            auto result = eval_constant({*value, node.span});
            if (!result)
                return result.error();
        }
        record(node.span, *value, OccurrenceRole::expression);
        return Constructed{*value};
    }

    if (mode == Construction::form) {
        auto compent = use(ref, env);
        if (!compent)
            return compent.error();
        if (position == ConstructUse::statement) {
            auto result = eval_constant(*compent);
            if (!result)
                return result.error();
        }
        return Constructed{compent->id};
    }

    if (auto branch = std::get_if<parser::Conditional>(&node.as)) {
        auto condition = construct_expression(branch->condition, env, mode, ConstructUse::condition);
        if (!condition || condition->done)
            return condition;
        if (condition->compent != Compctx::boolean(true) &&
            condition->compent != Compctx::boolean(false))
            return Diag{DiagId::invalid_operation, parsent[branch->condition].span,
                        "expected bool condition"};

        auto selected = condition->compent == Compctx::boolean(true)
            ? std::optional{branch->consequent} : branch->alternative;
        if (!selected)
            return Constructed{Compctx::unit};

        const auto& body = parsent[*selected];
        const auto& block = std::get<parser::Scope>(body.as);
        semantic::Scope local{&env};
        auto result = construct(block, local, body.span, mode, position);
        if (result && (!result->done || (block.introduces_done && !result->destination))) {
            record(node.span, result->compent, OccurrenceRole::expression);
            return Constructed{result->compent};
        }
        return result;
    }

    std::optional<CompentRef> nested_result;
    if (auto nested = std::get_if<parser::ConstScope>(&node.as)) {
        // A directly evaluated constscope shares lexical access to compile-time labels.
        semantic::Scope local{&env};
        auto result = construct(nested->body, local, node.span, Construction::constscope);
        if (!result || result->destination)
            return result;
        nested_result = result->compent;
    }

    auto resolved = [&]() -> Result<CompentRef> {
        if (nested_result)
            return *nested_result;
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
    if (!resolved)
        return resolved.error();

    const auto* retained = std::get_if<parser::Retain>(&node.as);
    if (position == ConstructUse::binding ||
        (position == ConstructUse::compent && retained && retained->resolve))
        return Constructed{*resolved};

    const auto& compent = ctx[*resolved];
    if (std::holds_alternative<Scope>(compent)) {
        if (position == ConstructUse::condition)
            return Diag{DiagId::runtime_dependency, node.span,
                        "ordinary scope requires explicit const in a compile-time condition"};
        return Constructed{*resolved};
    }
    const bool expression = std::holds_alternative<Expr>(compent) ||
                            fits_kind(*resolved, Kind::construct, ctx) ||
                            (std::holds_alternative<UnionMember>(compent) && !ctx.storage_root(*resolved)) ||
                            (std::holds_alternative<ArrayIndex>(compent) && !ctx.storage_root(*resolved));
    if (position == ConstructUse::compent && (ctx.is_literal(*resolved) || !expression))
        return Constructed{*resolved};

    auto constant = eval_constant(as_value({*resolved, node.span}));
    if (constant)
        return Constructed{*constant};

    const bool can_defer = position == ConstructUse::compent &&
                           !std::holds_alternative<parser::While>(node.as);
    if (!can_defer || constant.error().code != DiagId::runtime_dependency)
        return constant.error();
    if (warnings && deferred_expressions.insert(*resolved).second) {
        auto warning = constant.error();
        warning.severity = Severity::warning;
        warning.message += "; expression will execute at runtime when used";
        warnings->push_back(std::move(warning));
    }
    return Constructed{*resolved};
}

Result<Elaborator::Constructed> Elaborator::construct(const parser::Scope& block,
    semantic::Scope& local, Span span, Construction mode, ConstructUse tail_use) {
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.comptime = true;
    if (auto status = bind_exit_label(target, block.label, local); !status)
        return status.error();
    auto previous = local.exit_target;
    if (block.label)
        local.exit_target = &target;
    std::vector<EntRef> regions;
    auto construct_body = [&]() -> Result<Constructed> {
        for (const auto& item : block.statements) {
            if (auto destructuring = std::get_if<parser::Destructure>(&item)) {
                if (auto status = destructure(*destructuring, local, nullptr); !status)
                    return status.error();
                continue;
            }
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
            if (auto assign = std::get_if<parser::Assignment>(&item)) {
                auto value = assignment_value(*assign, local, false);
                if (!value)
                    return value.error();
                auto result = eval_constant({*value, assign->location});
                if (!result)
                    return result.error();
                continue;
            }
            auto decl = std::get_if<parser::Declaration>(&item);
            if (!decl)
                return Diag{DiagId::invalid_operation, span, "unsupported compile-time statement"};
            const auto first_new = ctx.next_ref();
            auto binding = construct_expression(decl->target, local, mode, ConstructUse::binding);
            if (!binding || binding->done)
                return binding;
            if (auto status = establish_binding(*decl, binding->compent, local); !status)
                return status.error();
            if ((mode == Construction::constscope || block.demand_regions) &&
                binding->compent >= first_new &&
                std::holds_alternative<Region>(ctx[binding->compent]))
                regions.push_back({binding->compent, parsent[decl->target].span});
        }
        if (block.tail)
            return construct_expression(*block.tail, local, mode, tail_use);
        return Constructed{Compctx::unit};
    };
    auto result = construct_body();
    local.exit_target = previous;
    if (!result)
        return result;
    if (!regions.empty() && !std::holds_alternative<Region>(ctx[result->compent])) {
        if (auto type = ctx.type_of_value(result->compent)) {
            SemTree program{{}, as_value({result->compent, span}), {}, *type};
            auto needed = referenced_regions(program, ctx);
            std::vector<EntRef> live;
            for (auto region = regions.rbegin(); region != regions.rend(); ++region) {
                if (!needed.contains(region->id) || !adopt_region(*region))
                    continue;
                live.push_back(*region);
                SemTree initializer;
                initializer.tail = ctx.region_of(region->id)->initial;
                auto dependencies = referenced_regions(initializer, ctx);
                needed.merge(dependencies);
            }
            for (auto region = live.rbegin(); region != live.rend(); ++region)
                declare_region(program, *region, ctx.region_of(region->id)->initial);
            if (!live.empty())
                return Constructed{ctx.add(Scope{std::move(program)}),
                    result->done && result->destination != target.id,
                    result->destination == target.id ? std::nullopt : result->destination};
        }
    }
    if (result->destination == target.id)
        return Constructed{result->compent};
    return result;
}

Status Elaborator::check_constraint(const std::optional<parser::BindingConstraint>& constraint,
                                    CompentRef target, const semantic::Scope& env) {
    if (!constraint || !constraint->term)
        return std::monostate{};
    const auto term = *constraint->term;
    const auto& node = parsent[term];
    auto value = elaborate_constraint(term, env);
    if (!value)
        return value.error();
    auto matched = matches_constraint({target, node.span}, *value);
    if (!matched)
        return matched.error();
    if (!*matched) {
        if (auto kind = constraint_kind(*value, ctx))
            return Diag{DiagId::invalid_operation, node.span,
                        "binding requires an entity of kind '" + std::string(kind_spelling(*kind)) + "'"};
        if (std::holds_alternative<Pattern>(ctx[*value]))
            return Diag{DiagId::invalid_operation, node.span, "binding does not match its pattern"};
        if (std::holds_alternative<Form>(ctx[*value]))
            return Diag{DiagId::invalid_operation, node.span, "binding does not satisfy its concept"};
        return Diag{DiagId::invalid_operation, node.span, "binding does not fit its type"};
    }
    return std::monostate{};
}

Status Elaborator::establish_binding(const parser::Declaration& decl, CompentRef target,
                                     semantic::Scope& env, bool unbind) {
    if (auto status = check_constraint(decl.constraint, target, env); !status)
        return status.error();
    if (!decl.label)
        return std::monostate{};
    const auto& name = *decl.label;
    auto previous = std::ranges::find(env.bindings, name.text, &Binding::name);
    Binding binding{name.text, target, name.span, unbind ? std::optional{target} : std::nullopt};
    if (previous == env.bindings.end()) {
        env.bindings.push_back(std::move(binding));
    } else {
        if (!decl.constraint && !unbind && warnings)
            warnings->push_back({DiagId::duplicate_binding, name.span,
                                 "replacing binding '" + name.text + "' in this scope (use ':=' to acknowledge)",
                                 Severity::warning});
        *previous = std::move(binding);
    }
    record(name.span, target, OccurrenceRole::binding);
    return std::monostate{};
}

Result<std::optional<EntRef>> Elaborator::declaration(const parser::Declaration& decl,
                                                      semantic::Scope& env, Admission admission) {
    bool constructed_region = false;
    const auto* self = unbinding(decl);
    auto target = self ? Result<CompentRef>{ctx.intern_name(self->text, {})}
                       : elaborate_compent(decl.target, env, Access::normal, &constructed_region);
    if (self)
        record(self->span, *target, OccurrenceRole::reference, decl.label->span);
    if (!target)
        return target.error();
    auto id = *target;
    if (auto status = establish_binding(decl, id, env, self != nullptr); !status)
        return status.error();
    // A struct collects newly constructed fields. A runtime declaration may also adopt
    // an unowned region returned by a compile-time scope.
    if (constructed_region || admission == Admission::unowned)
        return adopt_region({id, parsent[decl.target].span});
    return std::optional<EntRef>{};
}

std::optional<EntRef> Elaborator::adopt_region(EntRef binding) {
    if (std::holds_alternative<Region>(ctx[binding.id]) && owned.insert(binding.id).second)
        return binding;
    return {};
}

namespace {
void record_initializers(const Compctx& ctx, const SemTree& body, CompentRef instance,
                         ExplicitInitializers& initializers) {
    auto record = [&](const Assign* assign) {
        const auto position = initializers.extent++;
        if (!assign || !assign->initializing)
            return;
        const auto* target = std::get_if<FieldPlace>(&ctx[assign->target.id]);
        if (target && target->base == instance)
            initializers.writes.push_back({target->field, assign->source, position});
    };
    for (const auto& statement : body.statements)
        record(std::get_if<Assign>(&statement));
    if (body.tail) {
        const auto* expression = std::get_if<Expr>(&ctx[body.tail->id]);
        record(expression ? std::get_if<Assign>(&expression->as) : nullptr);
    }
}

bool complete_struct(const Compctx& ctx, const Struct& type, const StructInit* initial) {
    const auto arguments = initial ? std::span<const EntRef>{initial->arguments} : std::span<const EntRef>{};
    for (std::size_t i = 0; i < type.fields.size(); ++i) {
        auto value = ctx.field_initializer(type.fields[i], arguments, i);
        if (!value)
            return false;
        if (auto nested = std::get_if<StructInit>(&ctx[value->id]);
            nested && !complete_struct(ctx, std::get<Struct>(ctx[nested->type]), nested))
            return false;
    }
    return true;
}
} // namespace

void Elaborator::declare_region(SemTree& scope, EntRef place, std::optional<EntRef> initial,
                                bool use_defaults) {
    if (initial) {
        auto init = std::get_if<InstanceInit>(&ctx[initial->id]);
        if (init && init->instance.id == place.id) {
            const auto& steps = init->program.statements;
            scope.statements.insert(scope.statements.end(), steps.begin(), steps.end());
            return;
        }
    }
    const auto* region = ctx.region_of(place.id);
    if (auto structure = std::get_if<Struct>(&ctx[region->type]);
        structure && (!initial || std::holds_alternative<StructInit>(ctx[initial->id]))) {
        const auto* init = initial ? std::get_if<StructInit>(&ctx[initial->id]) : nullptr;
        if (use_defaults && complete_struct(ctx, *structure, init)) {
            if (!initial)
                initial = EntRef{ctx.add(StructInit{region->type, {}}), place.span};
            scope.statements.emplace_back(Declare{place, initial});
            return;
        }
        scope.statements.emplace_back(Declare{place, {}, true});
        // Copy references out before emitting field places, which can grow Compctx.
        auto                fields = structure->fields;
        std::vector<EntRef> arguments;
        if (initial)
            arguments = std::get<StructInit>(ctx[initial->id]).arguments;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            auto field = fields[i];
            auto value = ctx.field_initializer(field, arguments, i, use_defaults);
            declare_region(scope, {ctx.field_place(place.id, field), place.span}, value, use_defaults);
        }
        return;
    }
    if (!initial && use_defaults && ctx.value_type_of(region->type) == ValueType::union_) {
        auto type = region->type;
        initial = EntRef{ctx.add(UnionInit{type, {}}), place.span};
    }
    scope.statements.emplace_back(Declare{place, initial});
}

void Elaborator::finish_fields(SemTree& program, EntRef place, std::optional<EntRef> initial) {
    auto type = ctx.region_of(place.id)->type;
    if (auto structure = std::get_if<Struct>(&ctx[type])) {
        auto fields = structure->fields;
        std::vector<EntRef> parts;
        if (initial) {
            if (auto init = std::get_if<StructInit>(&ctx[initial->id]))
                parts = init->arguments;
        }
        for (std::size_t i = 0; i < fields.size(); ++i) {
            auto field = fields[i];
            auto value = ctx.field_initializer(field, parts, i);
            finish_fields(program, {ctx.field_place(place.id, field), place.span}, value);
        }
    } else if (initial) {
        program.statements.emplace_back(Default{place, *initial});
    }
}

Result<CompentRef> Elaborator::elaborate_instance(const parser::StructInit& form,
                                                   const semantic::Scope& env, CompentRef type) {
    auto span = parsent[form.type].span;
    const auto is_struct = std::holds_alternative<Struct>(ctx[type]);
    if (!is_struct && ctx.value_type_of(type) != ValueType::union_)
        return Diag{DiagId::expected_type, span, "expected a struct or storable union type"};
    auto fields = is_struct ? std::get<Struct>(ctx[type]).fields : std::vector<CompentRef>{};
    if (form.arguments.size() > fields.size())
        return Diag{DiagId::invalid_initializer, parsent[form.arguments[fields.size()]].span,
                    "too many positional initializers"};

    auto access = is_struct ? RegionAccess::immutable : RegionAccess::writable;
    EntRef instance{ctx.add(Region{type, access, {}}), span};
    semantic::Scope local{&env, {}, nullptr, instance.id};
    SemTree program{{}, {}, {}, type};
    declare_region(program, instance, {}, !is_struct);
    ExplicitInitializers initializers;
    for (std::size_t i = 0; i < form.arguments.size(); ++i) {
        auto field = fields[i];
        auto field_type = ctx.region_of(field)->type;
        auto value = runtime_value(form.arguments[i], local, field_type);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != field_type)
            return Diag{DiagId::invalid_initializer, value->span, "field initializer type mismatch"};
        auto place = ctx.field_place(instance.id, field);
        program.statements.emplace_back(Assign{{place, value->span}, *value, true});
        initializers.writes.push_back({field, *value, initializers.extent++});
    }

    std::set<CompentRef> explicit_fields(fields.begin(), fields.begin() + form.arguments.size());
    const bool has_expansion = std::ranges::any_of(form.body->statements, [](const auto& step) {
        const auto* expression = std::get_if<parser::DoStmt>(&step);
        return expression && expression->expand_fields;
    });
    if (has_expansion)
        for (const auto& step : form.body->statements) {
            const auto* assign = std::get_if<parser::Assignment>(&step);
            const auto* dot = assign ? std::get_if<parser::Dot>(&parsent[assign->lhs].as) : nullptr;
            const auto* subject = dot ? std::get_if<parser::Name>(&parsent[dot->lhs].as) : nullptr;
            if (!subject || subject->text != "_")
                continue;
            auto target = use(assign->lhs, local);
            if (!target)
                continue;
            if (const auto* field = std::get_if<FieldPlace>(&ctx[target->id]); field && field->base == instance.id)
                explicit_fields.insert(field->field);
        }

    const auto members = is_struct ? std::get<Struct>(ctx[type]).members : Bindings{};
    bool already_expanded = false;
    auto expand = [&](parser::ParsentRef ref, const semantic::Scope& scope, SemTree& steps) -> Status {
        const auto expansion_span = parsent[ref].span;
        ref = std::get<parser::Solve>(parsent[ref].as).operand;
        if (!is_struct)
            return Diag{DiagId::invalid_initializer, parsent[ref].span, "field expansion requires a struct constructor"};
        auto source = runtime_value(ref, scope, type);
        if (!source)
            return source.error();
        if (ctx.type_of_value(source->id) != type)
            return type_mismatch(source->span, "field expansion requires the same struct type", type,
                                 *ctx.type_of_value(source->id));
        if (trace)
            trace->boundary_expansions.emplace(expansion_span.begin, expansion_span.end);
        if (already_expanded && warnings)
            warnings->push_back({DiagId::invalid_initializer, source->span,
                                 "redundant struct expansion supplies fields already covered",
                                 Severity::warning});
        auto snapshot = ctx.add(Region{type, RegionAccess::immutable, *source});
        declare_region(steps, {snapshot, source->span}, *source);
        SemanticTrace::FieldExpansion plan;
        bool spellable = true;
        if (!already_expanded)
            for (auto field : fields) {
                if (explicit_fields.contains(field))
                    continue;
                auto target = ctx.field_place(instance.id, field);
                auto selected = ctx.field_place(snapshot, field);
                steps.statements.emplace_back(Assign{{target, source->span},
                    as_value({selected, source->span}), true});
                auto binding = std::ranges::find(members, field, &Binding::target);
                spellable &= binding != members.end();
                if (binding != members.end())
                    plan.fields.push_back(binding->name);
            }
        already_expanded = true;
        if (trace && spellable && form_definitions.empty()) {
            record_type_path(parsent[ref].span, type, scope);
            auto name = trace->type_paths.find({parsent[ref].span.begin, parsent[ref].span.end});
            if (name != trace->type_paths.end()) {
                plan.type = name->second;
                trace->field_expansions.insert_or_assign(parsent[ref].span.begin, std::move(plan));
            }
        }
        return std::monostate{};
    };
    auto steps = body(*form.body, local, nullptr, {}, nullptr, expand);
    if (!steps)
        return steps.error();
    if (is_struct)
        record_initializers(ctx, *steps, instance.id, initializers);
    bool completes = steps->result != Compctx::never_type;
    program.statements.emplace_back(DoStmt{{ctx.add(Scope{std::move(steps).value()}), span}});
    if (completes) {
        if (access == RegionAccess::immutable) {
            finish_fields(program, instance, {});
            program.statements.emplace_back(Finish{instance});
        }
        program.tail = instance;
    } else {
        program.result = Compctx::never_type;
    }
    return ctx.add(InstanceInit{program.result, instance, std::move(program), std::move(initializers)});
}

Result<CompentRef> Elaborator::elaborate_struct_init(const parser::StructInit& form,
                                                     const semantic::Scope&    env,
                                                     std::optional<CompentRef> expected) {
    auto type = [&]() -> Result<CompentRef> {
        auto name = std::get_if<parser::Name>(&parsent[form.type].as);
        if (name && name->text == "_") {
            if (!expected)
                return Diag{DiagId::expected_type, name->span, "cannot infer struct type for '_'"};
            record_type_path(name->span, *expected, env);
            return *expected;
        }
        return elaborate_compent(form.type, env);
    }();
    if (!type)
        return type.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*type])) {
        const auto span = parsent[form.type].span;
        auto definition = form.body.value_or(parser::Scope{});
        definition.introduces_done = true;
        if (form.fn_tail) {
            definition.tail = form.fn_tail;
            definition.statements.pop_back();
        }
        if (!form.arguments.empty()) {
            if (form.body || form.arguments.size() != 1)
                return Diag{DiagId::invalid_initializer, span, "expected a fn body after the prototype"};
            definition.tail = form.arguments.front();
        }
        return fn_from_proto(*proto, std::move(definition), env, span);
    }
    if (!ctx.is_type(*type))
        return Diag{DiagId::expected_type, parsent[form.type].span, "expected type"};
    if (std::holds_alternative<Enum>(ctx[*type]))
        return elaborate_enum_init(form, env, *type);
    if (form.body)
        return elaborate_instance(form, env, *type);
    if (std::holds_alternative<Union>(ctx[*type])) {
        if (ctx.value_type_of(*type) != ValueType::union_)
            return Diag{DiagId::invalid_initializer, parsent[form.type].span,
                        "union storage requires numeric or bool members"};
        if (!form.arguments.empty())
            return Diag{DiagId::invalid_initializer, parsent[form.type].span,
                        "union initializer requires a field initializer or assignment"};
        return ctx.add(UnionInit{*type, {}});
    }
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
            value_type = ctx.type_of_value(*id);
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
    bool direct_construction = false;
    if (form.initial) {
        auto initial = [&]() -> Result<EntRef> {
            const auto& syntax = parsent[*form.initial];
            const auto* term = &syntax;
            while (auto group = std::get_if<parser::Group>(&term->as)) {
                if (!group->inner)
                    break;
                term = &parsent[*group->inner];
            }
            direct_construction = std::holds_alternative<parser::StructInit>(term->as);
            if (type && std::holds_alternative<Sum>(ctx[*type]))
                return runtime_value(*form.initial, env, type);
            if (auto init = std::get_if<parser::StructInit>(&syntax.as)) {
                auto id = elaborate_struct_init(*init, env, type);
                if (!id)
                    return id.error();
                record(syntax.span, *id, OccurrenceRole::expression);
                return EntRef{*id, syntax.span};
            }
            if (std::holds_alternative<parser::Literal>(term->as) ||
                std::holds_alternative<parser::ArrayInit>(term->as) ||
                std::holds_alternative<parser::Tuple>(term->as) ||
                std::holds_alternative<parser::StructInit>(term->as) ||
                std::holds_alternative<parser::Match>(term->as) ||
                (type && (std::holds_alternative<parser::Scope>(term->as) ||
                          std::holds_alternative<parser::Conditional>(term->as))))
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
    if (initializer && direct_construction) {
        if (auto init = std::get_if<InstanceInit>(&ctx[initializer->id]);
            init && std::holds_alternative<Struct>(ctx[init->type])) {
            auto instance = init->instance.id;
            ctx.set_region_access(instance, access);
            ctx.set_region_initial(instance, *initializer);
            return instance;
        }
    }
    return ctx.add(Region{*type, access, initializer});
}
} // namespace islang
