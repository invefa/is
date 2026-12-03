#include "elaborator.hpp"
#include <algorithm>

namespace islang {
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
} // namespace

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
            auto value = ctx.field_initializer(field, parts, i, place.span);
            finish_fields(program, {ctx.field_place(place.id, field), place.span}, value);
        }
    } else if (initial) {
        program.statements.emplace_back(Default{place, *initial});
    }
}

Result<CompentRef> Elaborator::elaborate_instance(const parser::BracedInit& syntax,
                                                   const semantic::Scope& env, CompentRef type) {
    auto span = parsent[syntax.type].span;
    const auto is_struct = std::holds_alternative<Struct>(ctx[type]);
    if (!is_struct && ctx.value_type_of(type) != ValueType::union_)
        return Diag{DiagId::expected_type, span, "expected a struct or storable union type"};
    auto fields = is_struct ? std::get<Struct>(ctx[type]).fields : std::vector<CompentRef>{};
    if (syntax.arguments.size() > fields.size())
        return Diag{DiagId::invalid_initializer, parsent[syntax.arguments[fields.size()]].span,
                    "too many positional initializers"};

    auto access = is_struct ? RegionAccess::immutable : RegionAccess::writable;
    EntRef instance{ctx.add(Region{type, access, {}}), span};
    semantic::Scope local{&env, {}, nullptr, instance.id};
    SemTree program{{}, {}, {}, type};
    declare_region(program, instance, {}, !is_struct);
    ExplicitInitializers initializers;
    for (std::size_t i = 0; i < syntax.arguments.size(); ++i) {
        auto field = fields[i];
        auto field_type = ctx.region_of(field)->type;
        auto value = runtime_value(syntax.arguments[i], local, field_type);
        if (!value)
            return value.error();
        if (ctx.type_of_value(value->id) != field_type)
            return Diag{DiagId::invalid_initializer, value->span, "field initializer type mismatch"};
        auto place = ctx.field_place(instance.id, field);
        program.statements.emplace_back(Assign{{place, value->span}, *value, true});
        initializers.writes.push_back({field, *value, initializers.extent++});
    }

    std::set<CompentRef> explicit_fields(fields.begin(), fields.begin() + syntax.arguments.size());
    const bool has_expansion = std::ranges::any_of(syntax.body->statements, [](const auto& step) {
        const auto* expression = std::get_if<parser::DoStmt>(&step);
        return expression && expression->expand_fields;
    });
    if (has_expansion)
        for (const auto& step : syntax.body->statements) {
            const auto* assign = std::get_if<parser::Assignment>(&step);
            const auto* dot = assign ? std::get_if<parser::Dot>(&parsent[assign->lhs].as) : nullptr;
            const auto* subject = dot ? std::get_if<parser::Name>(&parsent[dot->lhs].as) : nullptr;
            if (!subject || subject->text != "_")
                continue;
            auto target = resolve_compent(assign->lhs, local);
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
                    read_value({selected, source->span}), true});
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
    auto steps = body(*syntax.body, local, nullptr, {}, nullptr, expand);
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

Result<CompentRef> Elaborator::elaborate_braced_init(const parser::BracedInit& syntax,
                                                     const semantic::Scope&    env,
                                                     std::optional<CompentRef> expected) {
    auto type = [&]() -> Result<CompentRef> {
        auto name = std::get_if<parser::Name>(&parsent[syntax.type].as);
        if (name && name->text == "_") {
            if (!expected)
                return Diag{DiagId::expected_type, name->span, "cannot infer struct type for '_'"};
            record_type_path(name->span, *expected, env);
            return *expected;
        }
        return elaborate_compent(syntax.type, env);
    }();
    if (!type)
        return type.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*type])) {
        const auto span = parsent[syntax.type].span;
        auto definition = syntax.body.value_or(parser::Scope{});
        definition.introduces_done = true;
        if (syntax.fn_tail) {
            definition.tail = syntax.fn_tail;
            definition.statements.pop_back();
        }
        if (!syntax.arguments.empty()) {
            if (syntax.body || syntax.arguments.size() != 1)
                return Diag{DiagId::invalid_initializer, span, "expected a fn body after the prototype"};
            definition.tail = syntax.arguments.front();
        }
        return fn_from_proto(*proto, std::move(definition), env, span);
    }
    if (!ctx.is_type(*type))
        return Diag{DiagId::expected_type, parsent[syntax.type].span, "expected type"};
    if (std::holds_alternative<Enum>(ctx[*type]))
        return elaborate_enum_init(syntax, env, *type);
    if (syntax.body)
        return elaborate_instance(syntax, env, *type);
    if (std::holds_alternative<Union>(ctx[*type]))
        return elaborate_union_init(syntax, *type);
    return elaborate_struct_init(syntax, env, *type);
}
} // namespace islang
