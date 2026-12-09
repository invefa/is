#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include "compiler/semantic/captures.hpp"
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

std::optional<StructInit> compact_initializer(const Compctx& ctx, CompentRef type, CompentRef instance,
                                              std::span<const CompentRef> fields,
                                              const ExplicitInitializers& initializers) {
    if (initializers.writes.size() != initializers.extent || initializers.writes.size() > fields.size())
        return std::nullopt;

    StructInit result{type, {}};
    SemTree inputs;
    for (std::size_t i = 0; i < initializers.writes.size(); ++i) {
        const auto& write = initializers.writes[i];
        if (write.field != fields[i])
            return std::nullopt;
        result.arguments.push_back(write.source);
        inputs.statements.emplace_back(DoStmt{write.source});
    }
    if (referenced_regions(inputs, ctx).contains(instance))
        return std::nullopt;
    return result;
}
} // namespace

void Elaborator::finish_fields(SemTree& program, EntRef place, std::optional<EntRef> initial) {
    auto type = ctx.region_of(place.id)->type;
    if (auto structure = type_if<Struct>(&ctx[type])) {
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
                                                   const semantic::LexicalScope& env, CompentRef type) {
    auto span = parsent[syntax.type].span;
    const auto is_struct = has_type<Struct>(ctx[type]);
    if (!is_struct && isvm::type_representation(type, ctx) != ValueType::union_)
        return Diag{DiagId::expected_type, span, "expected a struct or storable union type"};
    auto fields = is_struct ? type_as<Struct>(ctx[type]).fields : std::vector<CompentRef>{};
    if (syntax.arguments.size() > fields.size())
        return Diag{DiagId::invalid_initializer, parsent[syntax.arguments[fields.size()]].span,
                    "too many positional initializers"};

    auto access = is_struct ? RegionAccess::immutable : RegionAccess::writable;
    EntRef instance{ctx.add(Region{type, access, {}}), span};
    semantic::LexicalScope local{&env, {Binding{"_", instance.id}}, nullptr, instance.id};
    // The constructor already declares its receiver. An alias made while
    // elaborating the body must keep that instance rather than declare it again.
    adopt_region(instance.id);
    struct ReleaseReceiver {
        Elaborator& elaborator;
        CompentRef instance;
        ~ReleaseReceiver() { elaborator.release_region(instance); }
    } release{*this, instance.id};
    SemTree program{{}, {}, {}, type};
    declare_region(program, instance, {}, !is_struct);
    ExplicitInitializers initializers;
    for (std::size_t i = 0; i < syntax.arguments.size(); ++i) {
        auto field = fields[i];
        if (!field_visible(type_as<Struct>(ctx[type]).members, field, parsent[syntax.arguments[i]].span))
            return Diag{DiagId::invalid_initializer, parsent[syntax.arguments[i]].span,
                        "positional initializer cannot access private struct field"};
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

    struct FieldSpread {
        parser::ParsentRef expansion;
        CompentRef snapshot;
        Span source;
        std::optional<std::size_t> insertion;
        std::string type_path;
    };
    std::optional<FieldSpread> first_spread;
    auto expand = [&](parser::ParsentRef ref, const semantic::LexicalScope& scope, SemTree& steps) -> Status {
        const auto expansion = ref;
        ref = std::get<parser::Solve>(parsent[ref].as).operand;
        const auto source_span = parsent[ref].span;
        if (!is_struct)
            return Diag{DiagId::invalid_initializer, source_span, "field expansion requires a struct constructor"};
        auto source = runtime_value(ref, scope, type);
        if (!source)
            return source.error();
        if (auto actual = ctx.type_of_value(source->id); actual != type)
            return type_mismatch(source->span, "field expansion requires the same struct type", type, *actual);

        std::string type_path;
        if (trace) {
            trace->expansions.try_emplace(expansion);
            if (form_definitions.empty()) {
                record_type_path(source_span, type, scope);
                if (auto name = trace->type_paths.find({source_span.begin, source_span.end});
                    name != trace->type_paths.end())
                    type_path = name->second;
            }
        }

        auto snapshot = ctx.add(Region{type, RegionAccess::immutable, *source});
        declare_region(steps, {snapshot, source->span}, *source);
        if (!first_spread) {
            const auto insertion = scope.unreachable ? std::nullopt : std::optional{steps.statements.size()};
            first_spread = FieldSpread{expansion, snapshot, source_span, insertion, std::move(type_path)};
        } else {
            if (warnings)
                warnings->push_back({DiagId::invalid_initializer, source->span,
                                     "redundant struct expansion supplies fields already covered",
                                     Severity::warning});
            if (!type_path.empty())
                trace->expansions.insert_or_assign(expansion,
                    SemanticTrace::FieldExpansion{std::move(type_path), {}});
        }
        return std::monostate{};
    };
    auto elaborated = body(*syntax.body, local, nullptr, {}, nullptr, expand);
    if (!elaborated)
        return elaborated.error();
    auto steps = std::move(elaborated).value();

    if (first_spread) {
        // Resolve assignments in their own lexical environment before deciding what to copy.
        ExplicitInitializers explicit_initializers;
        record_initializers(ctx, steps, instance.id, explicit_initializers);
        std::set<CompentRef> explicit_fields(fields.begin(), fields.begin() + syntax.arguments.size());
        for (const auto& write : explicit_initializers.writes)
            explicit_fields.insert(write.field);

        const auto members = type_as<Struct>(ctx[type]).members;
        const auto& spread = *first_spread;
        SemanticTrace::FieldExpansion plan{spread.type_path, {}};
        bool spellable = !plan.type.empty();
        std::vector<SemNode> copies;
        for (auto field : fields) {
            if (explicit_fields.contains(field))
                continue;
            if (spread.insertion) {
                auto target = ctx.field_place(instance.id, field);
                auto selected = ctx.field_place(spread.snapshot, field);
                copies.emplace_back(Assign{{target, spread.source}, read_value({selected, spread.source}), true});
            }
            if (spellable) {
                auto binding = std::ranges::find_if(members, [&](const Binding& member) {
                    return member.target == field && !member.name.empty();
                });
                if (binding != members.end())
                    plan.fields.push_back(binding->name);
                else
                    spellable = false;
            }
        }
        if (spread.insertion)
            steps.statements.insert(steps.statements.begin() + *spread.insertion, copies.begin(), copies.end());
        if (spellable)
            trace->expansions.insert_or_assign(spread.expansion, std::move(plan));
    }
    bool completes = steps.result != Compctx::never_type;
    if (is_struct) {
        record_initializers(ctx, steps, instance.id, initializers);
        // A leading sequence of field writes describes the same partial value as positional initialization.
        if (completes && !steps.tail && std::ranges::all_of(syntax.body->statements, [](const auto& step) {
                return std::holds_alternative<parser::Assignment>(step);
            }))
            if (auto compact = compact_initializer(ctx, type, instance.id, fields, initializers))
                return ctx.add(std::move(*compact));
    }
    program.statements.emplace_back(DoStmt{{ctx.add(Scope{std::move(steps)}), span}});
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
                                                     const semantic::LexicalScope&    env,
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
    if (std::get<Type>(ctx[*type]).stub)
        return Diag{DiagId::expected_type, parsent[syntax.type].span, "type stub has no implementation"};
    if (has_type<Enum>(ctx[*type]))
        return elaborate_enum_init(syntax, env, *type);
    if (trace && !syntax.arguments.empty() && has_type<Struct>(ctx[*type])) {
        const auto span = parsent[syntax.type].span;
        auto stable = is_form_instantiation(span) ? std::nullopt : std::optional{*type};
        trace->positional_structs.try_emplace(syntax.type, stable);
        record_type_path(span, *type, env);
    }
    if (syntax.body)
        return elaborate_instance(syntax, env, *type);
    if (has_type<Union>(ctx[*type]))
        return elaborate_union_init(syntax, *type);
    return elaborate_struct_init(syntax, env, *type);
}
} // namespace islang
