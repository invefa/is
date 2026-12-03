#include "elaborator.hpp"
#include "compiler/parser/parser.hpp"
#include "kinds_source.hpp"
#include <algorithm>
#include "compiler/semantic/eval/eval.hpp"
#include "compiler/semantic/captures.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<EntRef> Elaborator::use(parser::ParsentRef ref, const semantic::Scope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    const auto span = parsent[ref].span;
    if (inferring_fns.contains(*id))
        return Diag{DiagId::invalid_operation, span, "recursive fn requires an explicit result type"};
    auto pending = pending_fns.find(*id);
    if (pending != pending_fns.end() && pending->second.infer_result) {
        if (auto status = complete_fn(*id); !status)
            return status.error();
    }
    return EntRef{*id, span};
}

Result<CompentRef> Elaborator::elaborate_literal(const parser::Literal& literal, Span span,
                                                 std::optional<CompentRef> expected) {
    if (auto truth = std::get_if<bool>(&literal.value))
        return Compctx::boolean(*truth);

    auto inferred = expected ? ctx.value_type_of(*expected) : ValueType::unavailable;
    auto type = literal.suffix.value_or(is_number(inferred) ? inferred :
                                        literal.real ? ValueType::f64 : ValueType::i32);
    auto text = std::get<std::string>(literal.value);
    std::erase(text, '_');
    if (auto value = parse_number(text, type))
        return ctx.intern_literal(*value);
    return Diag{DiagId::invalid_literal, span, "invalid " + std::string(number_name(type)) + " literal"};
}

EntRef Elaborator::as_value(EntRef use) {
    // Binding preserves the region identity. Only a value use requests a read.
    if (auto region = ctx.region_of(use.id))
        use.id = ctx.add(Expr{region->type, Read{use.id}});
    return use;
}

Diag Elaborator::type_mismatch(Span span, std::string message, CompentRef expected,
                               CompentRef actual, DiagId code) const {
    message += ": expected " + ctx.describe_type(expected) + ", found " + ctx.describe_type(actual);
    return {code, span, std::move(message)};
}

Result<CompentRef> Elaborator::elaborate_type(parser::ParsentRef ref, const semantic::Scope& env) {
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

void Elaborator::record(Span range, CompentRef compent, OccurrenceRole role,
                         std::optional<Span> declaration) const {
    if (trace) {
        const auto instantiated = std::any_of(form_definitions.begin(), form_definitions.end(),
            [&](Span definition) { return definition.begin <= range.begin && range.end <= definition.end; });
        trace->occurrences.push_back({range, compent, role, declaration, instantiated});
    }
}

Result<CompentRef> Elaborator::eval_constant(EntRef value) {
    auto result = evaluate_value(value);
    if (!result)
        return evaluation_diagnostic(result.error());
    return *result;
}

EvaluationResult<CompentRef> Elaborator::evaluate_value(EntRef value) {
    auto result = evaluate(value, ctx, trace ? &trace->evaluations : nullptr);
    if (trace && result && *result != Compctx::unit)
        trace->materialized_values.insert(*result);
    return result;
}

Result<CompentRef> Elaborator::elaborate_compent(parser::ParsentRef ref, const semantic::Scope& env,
                                                Access access, bool* constructed_region) {
    auto result = elaborate_node(ref, env, access, constructed_region);
    if (trace && result) {
        const auto& node = parsent[ref];
        if (std::holds_alternative<parser::Name>(node.as))
            return result;
        if (const auto* let = std::get_if<parser::Let>(&node.as); let && !let->type)
            if (const auto* region = ctx.region_of(*result))
                record_type_path(node.span, region->type, env);
        if (std::holds_alternative<parser::Struct>(node.as) ||
                   std::holds_alternative<parser::Union>(node.as) ||
                   std::holds_alternative<parser::Enum>(node.as) ||
                   std::holds_alternative<parser::Tuple>(node.as) ||
                   ((std::holds_alternative<parser::Subscript>(node.as) ||
                     std::holds_alternative<parser::Slice>(node.as) ||
                     std::holds_alternative<parser::Pointer>(node.as)) && ctx.is_type(*result)) ||
                   std::holds_alternative<parser::Type>(node.as) ||
                   std::holds_alternative<parser::Space>(node.as) ||
                   std::holds_alternative<parser::Scope>(node.as) ||
                   std::holds_alternative<parser::Let>(node.as) ||
                   std::holds_alternative<parser::Form>(node.as)) {
            record(node.span, *result, OccurrenceRole::definition);
        } else
            record(node.span, *result, OccurrenceRole::expression);
    }
    return result;
}

Result<CompentRef> Elaborator::elaborate_node(parser::ParsentRef ref, const semantic::Scope& env,
                                             Access access, bool* constructed_region) {
    const auto& node = parsent[ref];
    if (auto literal = std::get_if<parser::Literal>(&node.as))
        return elaborate_literal(*literal, node.span);
    if (auto literal = std::get_if<parser::StringLiteral>(&node.as)) {
        std::string text;
        for (std::size_t i = 1; i + 1 < literal->spelling.size(); ++i) {
            auto c = literal->spelling[i];
            if (c == '\\') {
                switch (literal->spelling[++i]) {
                    case 'n':
                        c = '\n';
                        break;
                    case 'r':
                        c = '\r';
                        break;
                    case 't':
                        c = '\t';
                        break;
                    case '"':
                        c = '"';
                        break;
                    case '\\':
                        c = '\\';
                        break;
                    default:
                        return Diag{DiagId::invalid_literal,
                                    {node.span.begin + i - 1, node.span.begin + i + 1},
                                    "unknown string escape"};
                }
            }
            text.push_back(c);
        }
        return ctx.intern_literal(std::move(text));
    }
    if (auto keyword = std::get_if<parser::KindKeyword>(&node.as))
        return builtin_kind(ctx, builtins, keyword->kind);
    if (auto name = std::get_if<parser::Name>(&node.as)) {
        auto target = (name->builtin ? builtins : env).resolve(name->text);
        if (!target)
            return Diag{DiagId::unknown_name, name->span, "unknown name '" + name->text + "'"};
        return interpret(access == Access::direct ? target->target
                                                    : target->retained_name.value_or(target->target),
                         node.span, access, OccurrenceRole::reference,
                         target->declaration);
    }
    if (auto form = std::get_if<parser::Path>(&node.as)) {
        auto target = elaborate_path(*form, env, {}, access == Access::direct);
        if (!target)
            return target.error();
        return interpret(*target, node.span, access);
    }
    if (auto selection = std::get_if<parser::SpaceSelection>(&node.as))
        return select_space(*selection, env);
    if (auto init = std::get_if<parser::StructInit>(&node.as))
        return elaborate_struct_init(*init, env);
    if (auto dot = std::get_if<parser::Dot>(&node.as))
        return elaborate_dot(*dot, env);
    if (auto retain = std::get_if<parser::Retain>(&node.as)) {
        auto inner = retain->operand;
        while (auto group = std::get_if<parser::Group>(&parsent[inner].as)) {
            if (!group->inner)
                break;
            inner = *group->inner;
        }
        auto name = std::get_if<parser::Name>(&parsent[inner].as);
        if (!retain->resolve && name) {
            const auto& spelling = name->text;
            auto binding = env.resolve(spelling);
            std::optional<CompentRef> target;
            if (binding) {
                target = binding->target;
                if (auto failed = failed_bindings.find(*target); failed != failed_bindings.end())
                    return failed->second;
                if (auto retained = binding->retained_name;
                    retained && std::get<Name>(ctx[*retained]).spelling == spelling) {
                    record(name->span, *retained, OccurrenceRole::reference, binding->declaration);
                    return *retained;
                }
                const auto* slot = std::get_if<Name>(&ctx[*target]);
                if (!slot || slot->target)
                    record(name->span, slot ? *slot->target : *target, OccurrenceRole::reference,
                           binding->declaration);
            }
            auto id = ctx.intern_name(spelling, target);
            record(node.span, id, OccurrenceRole::definition);
            return id;
        }
        if (retain->resolve && !name && !std::holds_alternative<parser::Path>(parsent[inner].as))
            return Diag{DiagId::invalid_operation, node.span, "expected a name after @:"};
        return elaborate_compent(inner, env, retain->resolve ? Access::direct : Access::raw);
    }
    if (auto group = std::get_if<parser::Group>(&node.as)) {
        if (group->inner)
            return elaborate_compent(*group->inner, env, access, constructed_region);
        return Compctx::unit;
    }
    if (auto fn = std::get_if<parser::Fn>(&node.as))
        return elaborate_fn(*fn, env, node.span);
    if (std::holds_alternative<parser::Mod>(node.as))
        return elaborate_mod(ref, node.span);
    if (auto constructor = std::get_if<parser::FnFromProto>(&node.as)) {
        auto prototype = use(constructor->prototype, env);
        if (!prototype)
            return prototype.error();
        auto proto = std::get_if<FnProto>(&ctx[prototype->id]);
        if (!proto)
            return Diag{DiagId::invalid_operation, prototype->span, "expected fnproto before '=>'"};
        return fn_from_proto(*proto, constructor->body, env, node.span);
    }
    if (auto invocation = std::get_if<parser::Call>(&node.as))
        return call_fn(*invocation, env, node.span);
    if (auto pattern = std::get_if<parser::PatternExpression>(&node.as)) {
        auto result = elaborate_pattern(pattern->term, env);
        if (!result)
            return result.error();
        if (auto status = validate_pattern(*result, node.span); !status)
            return status.error();
        return *result;
    }
    if (std::holds_alternative<parser::Concept>(node.as))
        return ctx.add(Concept{ref, env.capture()});
    if (auto application = std::get_if<parser::FormApplication>(&node.as))
        return apply_form(*application, env, node.span, constructed_region);
    if (std::holds_alternative<parser::Form>(node.as))
        return elaborate_form(ref, env);
    if (auto tuple = std::get_if<parser::Tuple>(&node.as))
        return elaborate_tuple(*tuple, env);
    if (auto sum = std::get_if<parser::SumType>(&node.as)) {
        std::vector<CompentRef> types;
        types.reserve(sum->alternatives.size());
        for (auto alternative : sum->alternatives) {
            auto type = elaborate_type(alternative, env);
            if (!type)
                return type.error();
            types.push_back(*type);
        }
        return ctx.intern_sum(types);
    }
    if (auto nominal = std::get_if<parser::Type>(&node.as)) {
        auto id = elaborate_type(nominal->type, env);
        if (!id)
            return id.error();
        return ctx.add(Type{*id});
    }
    if (auto pointer = std::get_if<parser::Pointer>(&node.as)) {
        auto target = elaborate_type(pointer->operand, env);
        if (!target)
            return target.error();
        return ctx.intern_type(Pointer{*target});
    }
    if (auto indirect = std::get_if<parser::Indirect>(&node.as))
        return elaborate_indirect(*indirect, env, node.span);
    if (auto slice = std::get_if<parser::Slice>(&node.as))
        return elaborate_slice(*slice, env, node.span);
    if (auto suffix = std::get_if<parser::Subscript>(&node.as))
        return elaborate_array(*suffix, env);
    if (auto init = std::get_if<parser::ArrayInit>(&node.as))
        return elaborate_array_init(*init, env, node.span);
    if (auto match = std::get_if<parser::Match>(&node.as))
        return elaborate_match(*match, env, node.span);
    if (auto branch = std::get_if<parser::Conditional>(&node.as))
        return conditional(*branch, env, node.span);
    if (auto exit = std::get_if<parser::Exit>(&node.as))
        return elaborate_exit(*exit, env, node.span);
    if (auto loop = std::get_if<parser::While>(&node.as))
        return elaborate_while(*loop, env, node.span);
    if (auto unary = std::get_if<parser::Unary>(&node.as))
        return unary_expression(*unary, env, node.span);
    if (auto change = std::get_if<parser::Update>(&node.as))
        return elaborate_update(*change, env, node.span);
    if (auto binary = std::get_if<parser::Binary>(&node.as))
        return binary_expression(*binary, env);
    if (auto let = std::get_if<parser::Let>(&node.as))
        return region(*let, env, node.span, constructed_region);
    if (auto assign = std::get_if<parser::Assignment>(&node.as))
        return assignment_value(*assign, env, true);
    if (auto op = std::get_if<parser::LogicalNot>(&node.as))
        return logical_not(*op, env, node.span);
    if (auto constant = std::get_if<parser::ConstExpr>(&node.as))
        return elaborate_constexpr(constant->operand, env);
    if (auto solve = std::get_if<parser::Solve>(&node.as)) {
        auto target = elaborate_compent(solve->operand, env, Access::raw);
        if (!target)
            return target.error();
        // Solving a name ends at the denoted compent, even if it is a constscope.
        if (std::holds_alternative<Name>(ctx[*target]))
            return resolve_name(*target, node.span);
        if (std::holds_alternative<ConstScope>(ctx[*target]))
            return evaluate_constscope(*target, node.span);
        if (std::holds_alternative<Concept>(ctx[*target]))
            return evaluate_concept(*target, node.span);
        return eval_constant({*target, node.span});
    }
    semantic::Scope local{&env};
    if (auto def = std::get_if<parser::Space>(&node.as))
        return space(def->body, local, node.span);
    if (std::holds_alternative<parser::ConstScope>(node.as)) {
        auto id = ctx.add(ConstScope{source, ref, env.capture(), {}, false});
        record(node.span, id, OccurrenceRole::definition);
        return access == Access::raw ? Result<CompentRef>{id} : evaluate_constscope(id, node.span);
    }
    if (auto block = std::get_if<parser::Scope>(&node.as)) {
        if (block->comptime_bindings) {
            auto result = construct(*block, local, node.span, Construction::constscope);
            if (!result)
                return result.error();
            if (result->exit)
                return Diag{DiagId::runtime_dependency, node.span,
                            "compile-time scoped binding cannot exit a runtime scope"};
            if (trace && block->in_bindings)
                trace->scoped_compents.emplace(node.span.begin, node.span.end);
            return result->compent;
        }
        std::optional<Compctx::RegionCreations> created;
        if (constructed_region && block->in_bindings)
            created.emplace(ctx);
        std::optional<CompentRef> scoped_compent;
        auto scope = body(*block, local, nullptr, {}, block->in_bindings ? &scoped_compent : nullptr);
        if (!scope)
            return scope.error();
        if (scoped_compent) {
            if (trace)
                trace->scoped_compents.emplace(node.span.begin, node.span.end);
            if (created && created->contains(*scoped_compent))
                *constructed_region = true;
            return *scoped_compent;
        }
        return ctx.add(Scope{std::move(scope).value()});
    }
    if (auto form = std::get_if<parser::Enum>(&node.as))
        return elaborate_enum(*form, env, node.span);
    if (auto form = std::get_if<parser::Union>(&node.as)) {
        auto regions = elaborate_regions(form->body, local, node.span, nullptr);
        if (!regions)
            return regions.error();
        return ctx.intern_union(Union{std::move(regions).value(), std::move(local.bindings)});
    }
    const auto& form = std::get<parser::Struct>(node.as);
    Struct      structure;
    auto        fields = elaborate_regions(form.body, local, node.span, &structure.static_regions);
    if (!fields)
        return fields.error();
    structure.fields  = std::move(fields).value();
    structure.members = std::move(local.bindings);
    return ctx.intern_struct(std::move(structure));
}

Result<CompentRef> Elaborator::elaborate_mod(parser::ParsentRef ref, Span span) {
    const auto* imported = sources ? sources->imported_file(ref) : nullptr;
    if (!imported)
        return Diag{DiagId::invalid_module, span, "mod requires a source file path"};
    if (!*imported)
        return imported->error();
    auto [id, segments] = **imported;
    auto known = modules.find(id);
    if (known == modules.end()) {
        const auto& file = sources->file(id);
        if (file.error)
            return *file.error;
        semantic::Scope local{&builtins};
        const auto extent = Span{file.origin, file.origin + file.text.size()};
        if (!file.is_module())
            return Diag{DiagId::invalid_module, span, "mod requires a module, not a script"};
        auto result = space(file.root, local, extent, true);
        if (result)
            record(extent, *result, OccurrenceRole::definition);
        known = modules.emplace(id, std::move(result)).first;
    }
    if (!known->second)
        return known->second.error();

    const auto& syntax = std::get<parser::Mod>(parsent[ref].as);
    const auto& file = sources->file(id);
    const auto declaration = Span{file.origin, file.origin};
    if (segments)
        record(syntax.path[segments - 1].span, *known->second, OccurrenceRole::reference, declaration);
    if (syntax.string_span)
        record(*syntax.string_span, *known->second, OccurrenceRole::reference, declaration);
    return select_members(*known->second, std::span{syntax.path}.subspan(segments));
}

Status Elaborator::elaborate_assignment(const parser::Assignment& assign,
    const semantic::Scope& env, SemTree& scope, bool temporary, bool yields_value) {
    auto lhs = use(assign.lhs, env);
    if (!lhs)
        return lhs.error();
    auto target = ctx.place_of(lhs->id);
    if (!target)
        return Diag{DiagId::invalid_operation, lhs->span, "assignment requires a region"};
    const auto expected_type = ctx.type_of_value(lhs->id);
    if (!expected_type)
        return Diag{DiagId::invalid_operation, lhs->span, "cannot assign to a region without storage"};
    const auto root = target->root;
    auto receiver = env.construction_subject();
    // A region produced during compile-time construction can be used by an
    // escaping assignment without admitting it into the caller's scope.
    bool local_region = temporary && root != receiver &&
                        std::holds_alternative<Region>(ctx[root]) &&
                        !ctx.region_of(root)->is_static && !owned.contains(root);
    SemTree local{{}, {}, {}, Compctx::unit};
    auto& program = local_region ? local : scope;
    if (local_region) {
        auto initial = ctx.region_of(root)->initial;
        declare_region(program, EntRef{root, lhs->span}, initial);
    }
    if (assign.field_initializer && (!receiver || root != receiver))
        return Diag{DiagId::invalid_initializer, lhs->span,
                    "initializer requires a field of the current instance"};
    auto op = binary_op(assign.compound);
    auto rhs = runtime_value(assign.rhs, env,
                             op && shifting(*op) ? std::nullopt : expected_type);
    if (!rhs)
        return rhs.error();
    auto initializing = receiver && root == receiver &&
        std::holds_alternative<Struct>(ctx[*ctx.type_of_value(*receiver)]);
    const Span span{lhs->span.begin, rhs->span.end};
    if (op) {
        if (initializing)
            return Diag{DiagId::invalid_operation, lhs->span,
                        "compound update requires a writable, initialized region"};
        auto change = update(*lhs, *rhs, *op, false, assign.location);
        if (!change)
            return change.error();
        record(span, *change, OccurrenceRole::expression);
        if (yields_value)
            program.tail = EntRef{*change, span};
        else
            program.statements.emplace_back(DoStmt{{*change, span}});
    } else {
        const auto source_type = ctx.type_of_value(rhs->id);
        if (!source_type)
            return Diag{DiagId::expected_type, rhs->span, "assignment source has no value type"};
        if (expected_type != source_type)
            return type_mismatch(rhs->span, "assignment type mismatch", *expected_type, *source_type);
        Assign write{*lhs, *rhs, initializing};
        if (yields_value)
            program.tail = EntRef{ctx.add(Expr{*expected_type, write}), span};
        else
            program.statements.emplace_back(write);
    }
    if (yields_value)
        program.result = *expected_type;

    if (local_region) {
        if (yields_value) {
            scope.result = local.result;
            auto value = ctx.add(Expr{scope.result, AssignmentExpr{std::move(local)}});
            scope.tail = EntRef{value, span};
        } else {
            auto value = ctx.add(Scope{std::move(local)});
            scope.statements.emplace_back(DoStmt{{value, span}});
        }
    }
    return std::monostate{};
}

Result<CompentRef> Elaborator::assignment_value(const parser::Assignment& assign,
    const semantic::Scope& env, bool temporary) {
    SemTree steps{{}, {}, {}, Compctx::unit};
    if (auto status = elaborate_assignment(assign, env, steps, temporary, true); !status)
        return status.error();
    return steps.tail->id;
}

Result<SemTree> Elaborator::body(const parser::Scope& block, semantic::Scope& enclosing,
                                 std::vector<Diag>* diagnostics,
                                 std::optional<CompentRef> expected,
                                 std::optional<CompentRef>* scoped_compent,
                                 const std::function<Status(parser::ParsentRef, const semantic::Scope&, SemTree&)>& expand) {
    semantic::ExitTarget target{ExitKind::done, ExitId{next_exit++}, {}};
    target.expected = expected;
    if (auto status = bind_exit_label(target, block.label, enclosing); !status)
        return status.error();
    semantic::Scope      env{enclosing.parent, std::move(enclosing.bindings),
                             block.introduces_done ? &target : enclosing.exit_target,
                             enclosing.construction};
    SemTree              scope;
    bool                 falls_through = true;
    std::vector<std::pair<EntRef, const parser::Declaration*>> deferred;
    auto elaborate_statement = [&](const parser::Statement& item, bool in_prefix) -> Status {
        if (auto decl = std::get_if<parser::Declaration>(&item)) {
            auto effect = declaration(*decl, env, in_prefix && !block.demand_regions
                ? Admission::constructed_here : Admission::unowned);
            if (!effect)
                return effect.error();
            if (*effect && falls_through) {
                if (in_prefix && block.demand_regions)
                    deferred.emplace_back(**effect, decl);
                else
                    declare_region(scope, **effect, ctx.region_of((**effect).id)->initial);
            }
        } else if (auto include = std::get_if<parser::Import>(&item)) {
            std::optional<EntRef> effect;
            if (auto status = import(*include, env, nullptr, &effect); !status)
                return status.error();
            if (effect && falls_through)
                declare_region(scope, *effect, ctx.region_of(effect->id)->initial);
        } else if (auto control = std::get_if<parser::Export>(&item)) {
            auto exported = elaborate_export(*control, env);
            if (!exported)
                return exported.error();
            native_exports.push_back(std::move(*exported));
        } else if (auto destructuring = std::get_if<parser::Destructure>(&item)) {
            SemTree discarded{};
            return destructure(*destructuring, env, falls_through ? &scope : &discarded);
        } else if (auto assign = std::get_if<parser::Assignment>(&item)) {
            SemTree discarded;
            return elaborate_assignment(*assign, env, falls_through ? scope : discarded, true);
        } else {
            const auto& expression = std::get<parser::DoStmt>(item);
            const auto ref = expression.value;
            if (expression.expand_fields && expand) {
                SemTree discarded;
                return expand(ref, env, falls_through ? scope : discarded);
            }
            const auto* scoped = std::get_if<parser::Scope>(&parsent[ref].as);
            auto operand = scoped && scoped->in_bindings ? use(ref, env) : runtime_value(ref, env);
            if (!operand)
                return operand.error();
            if (scoped && scoped->in_bindings && !ctx.type_of_value(operand->id))
                return std::monostate{};
            if (falls_through)
                scope.statements.emplace_back(DoStmt{as_value(*operand)});
            falls_through &= ctx.type_of_value(operand->id) != Compctx::never_type;
        }
        return std::monostate{};
    };
    auto elaborate_tail = [&]() -> Status {
        auto hint = target.type ? target.type : expected;
        auto tail = hint ? runtime_value(*block.tail, env, hint) : use(*block.tail, env);
        if (!tail)
            return tail.error();
        const auto type = ctx.type_of_value(tail->id);
        if (scoped_compent && falls_through && scope.statements.empty() && type != Compctx::never_type) {
            *scoped_compent = tail->id;
            if (!type)
                return std::monostate{};
        }
        if (!type) {
            if (scoped_compent)
                return Diag{DiagId::invalid_operation, tail->span,
                            "scoped comptime result cannot carry runtime statements"};
            return Diag{DiagId::invalid_operation, tail->span,
                        "ordinary scope must produce a runtime value; use const { ... } for an entity result"};
        }
        if (falls_through)
            scope.tail = as_value(*tail);
        return std::monostate{};
    };
    for (std::size_t i = 0; i < block.statements.size(); ++i) {
        const auto& item = block.statements[i];
        env.unreachable = !falls_through;
        const auto before = target;
        auto status = elaborate_statement(item, block.in_bindings && i < *block.in_bindings);
        if (!status) {
            if (!diagnostics)
                return status.error();
            target = before;
            if (const auto* decl = std::get_if<parser::Declaration>(&item);
                decl && decl->label && decl->label->text != "_") {
                const auto& label = *decl->label;
                auto failed = ctx.add(Name{label.text, {}});
                failed_bindings.emplace(failed, status.error());
                auto local = std::ranges::find(env.bindings, label.text, &Binding::name);
                Binding binding{label.text, failed, label.span};
                if (local == env.bindings.end())
                    env.bindings.push_back(std::move(binding));
                else
                    *local = std::move(binding);
            }
            diagnostics->push_back(status.error());
        }
    }
    if (block.tail) {
        env.unreachable = !falls_through;
        auto status = elaborate_tail();
        if (!status) {
            if (!diagnostics)
                return status.error();
            diagnostics->push_back(status.error());
        }
    }
    if (!deferred.empty()) {
        auto needed = referenced_regions(scope, ctx);
        std::vector<EntRef> live;
        for (auto entry = deferred.rbegin(); entry != deferred.rend(); ++entry) {
            const auto& [region, syntax] = *entry;
            const auto span = parsent[syntax->target].span;
            if (needed.contains(region.id)) {
                if (trace)
                    trace->used_scoped_regions.emplace(span.begin, span.end);
                live.push_back(region);
                SemTree initializer;
                initializer.tail = ctx.region_of(region.id)->initial;
                auto dependencies = referenced_regions(initializer, ctx);
                needed.merge(dependencies);
            } else {
                owned.erase(region.id);
                if (trace)
                    trace->unused_scoped_regions.emplace(span.begin, span.end);
                if (warnings && syntax->label && syntax->label->text != "_")
                    warnings->push_back({DiagId::invalid_operation, syntax->label->span,
                        "scoped region '" + syntax->label->text + "' has no runtime use" +
                        (ctx.region_of(region.id)->initial ? "; its initializer will not execute" : ""),
                        Severity::warning});
            }
        }
        if (!live.empty()) {
            SemTree declarations;
            for (auto region = live.rbegin(); region != live.rend(); ++region)
                declare_region(declarations, *region, ctx.region_of(region->id)->initial);
            scope.statements.insert(scope.statements.begin(), declarations.statements.begin(),
                                    declarations.statements.end());
            if (scoped_compent && *scoped_compent) {
                if (!scope.tail)
                    return Diag{DiagId::invalid_operation, parsent[*block.tail].span,
                                "scoped comptime result cannot carry runtime statements"};
                scoped_compent->reset();
            }
        }
    }
    auto result = falls_through ? Compctx::unit : Compctx::never_type;
    if (scope.tail)
        result = *ctx.type_of_value(scope.tail->id);
    if (target.type && result != Compctx::never_type && result != *target.type) {
        auto error = Diag{DiagId::invalid_operation,
                          scope.tail ? scope.tail->span : target.first_result.value_or(Span{}),
                          "done result type differs from the scope result"};
        if (!diagnostics)
            return error;
        diagnostics->push_back(std::move(error));
    }
    scope.result = target.type.value_or(result);
    if (target.used)
        scope.done_target = target.id;
    if (diagnostics)
        std::erase_if(env.bindings, [&](const Binding& binding) {
            return failed_bindings.contains(binding.target);
        });
    enclosing.bindings = std::move(env.bindings);
    return scope;
}

Result<EntRef> Elaborator::runtime_value(parser::ParsentRef ref, const semantic::Scope& env,
                                         std::optional<CompentRef> expected) {
    const auto& node = parsent[ref];
    const bool sum = expected && std::holds_alternative<Sum>(ctx[*expected]);
    const auto* group = std::get_if<parser::Group>(&node.as);
    const auto* block = std::get_if<parser::Scope>(&node.as);
    if (sum && !(group && group->inner) && !(block && !block->comptime_bindings) &&
        !std::holds_alternative<parser::Conditional>(node.as) &&
        !std::holds_alternative<parser::Match>(node.as))
        return runtime_sum_value(ref, env, *expected);
    if (auto literal = std::get_if<parser::Literal>(&node.as)) {
        auto result = elaborate_literal(*literal, node.span, expected);
        if (!result)
            return result.error();
        record(node.span, *result, OccurrenceRole::expression);
        return EntRef{*result, node.span};
    }
    if (auto init = std::get_if<parser::ArrayInit>(&node.as)) {
        auto result = elaborate_array_init(*init, env, node.span, expected);
        if (!result)
            return result.error();
        record(node.span, *result, OccurrenceRole::expression);
        return EntRef{*result, node.span};
    }
    auto compound = [&]() -> std::optional<Result<CompentRef>> {
        if (expected) {
            if (auto block = std::get_if<parser::Scope>(&node.as); block && !block->comptime_bindings) {
                semantic::Scope local{&env};
                std::optional<CompentRef> scoped_compent;
                auto scope = body(*block, local, nullptr, expected,
                                  block->in_bindings ? &scoped_compent : nullptr);
                if (!scope)
                    return scope.error();
                if (scoped_compent) {
                    if (trace)
                        trace->scoped_compents.emplace(node.span.begin, node.span.end);
                    return *scoped_compent;
                }
                auto id = ctx.add(Scope{std::move(scope).value()});
                record(node.span, id, OccurrenceRole::definition);
                return id;
            }
            if (auto branch = std::get_if<parser::Conditional>(&node.as))
                return conditional(*branch, env, node.span, expected);
        }
        if (auto match = std::get_if<parser::Match>(&node.as))
            return elaborate_match(*match, env, node.span, expected);
        if (auto tuple = std::get_if<parser::Tuple>(&node.as))
            return elaborate_tuple(*tuple, env, expected);
        if (auto structure = std::get_if<parser::StructInit>(&node.as))
            return elaborate_struct_init(*structure, env, expected);
        return {};
    }();
    if (compound) {
        if (!*compound)
            return compound->error();
        auto id = **compound;
        if (ctx.value_type(id) == ValueType::unavailable)
            return Diag{DiagId::invalid_operation, node.span,
                        "expected runtime value, found " + ctx.describe_compent(id)};
        record(node.span, id, OccurrenceRole::expression);
        EntRef value{id, node.span};
        return sum ? inject_sum(value, *expected) : Result<EntRef>{value};
    }
    if (group && group->inner) {
        auto result = runtime_value(*group->inner, env, expected);
        if (result)
            record(node.span, result->id, OccurrenceRole::expression);
        return result;
    }

    auto value = use(ref, env);
    if (!value)
        return value.error();
    if (ctx.value_type((*value).id) == ValueType::unavailable)
        return Diag{DiagId::invalid_operation, parsent[ref].span,
                    "expected runtime value, found " + ctx.describe_compent(value->id)};
    return as_value(*value);
}

Result<Module> elaborate(const parser::Parsent& parsent, SemanticTrace* trace,
                         const Sources* sources, std::vector<Diag>* diagnostics,
                         std::vector<Diag>* warnings) {
    Module          module;
    semantic::Scope builtins{nullptr, {{"bool", Compctx::bool_type}, {"str", Compctx::str_type}}};
    for (auto type : numeric_types)
        builtins.bindings.emplace_back(std::string(number_name(type)), module.ctx.basetype(type));
    static const auto prelude = []() -> Result<std::shared_ptr<const parser::Parsent>> {
        auto parsed = parse(kinds_source);
        if (!parsed)
            return parsed.error();
        return std::make_shared<const parser::Parsent>(std::move(*parsed));
    }();
    if (!prelude)
        return prelude.error();
    bind_primitive_patterns(module.ctx, builtins);
    semantic::Scope prelude_scope{&builtins};
    Elaborator prelude_elab(*prelude, module.ctx, nullptr, nullptr, builtins, nullptr,
                            module.native_exports);
    auto categories = prelude_elab.space((*prelude)->root, prelude_scope, {});
    if (!categories)
        return categories.error();
    if (auto status = bind_kinds(module.ctx, builtins, *categories); !status)
        return status.error();
    auto            signature = module.ctx.intern_type(FnType{{Compctx::bool_type}, Compctx::unit});
    auto            assert_fn = module.ctx.add(Fn{signature, {}, {}, BuiltinFn::assert_});
    auto            assert_form = module.ctx.add(Form{{builtin_kind(module.ctx, builtins, Kind::expr)},
                                                      builtin_kind(module.ctx, builtins, Kind::literal),
                                                      BuiltinForm::assert_});
    builtins.bindings.emplace_back("assert", assert_fn);
    builtins.bindings.emplace_back("assert_const", assert_form);

    semantic::Scope root{&builtins};
    auto            source = std::make_shared<const parser::Parsent>(parsent);
    Elaborator elaborator(source, module.ctx, trace, sources, builtins, warnings,
                          module.native_exports);
    if (sources && sources->entry().is_module()) {
        const auto end = sources->entry().text.size();
        auto exports = elaborator.space(source->root, root, {0, end}, true, diagnostics);
        if (!exports)
            return exports.error();

        for (auto binding : root.bindings) {
            if (auto name = std::get_if<Name>(&module.ctx[binding.target])) {
                if (!name->target)
                    continue;
                binding.target = *name->target;
            }
            module.bindings.push_back(std::move(binding));
        }

        module.entry.result = Compctx::unit;
        auto entry = find_binding(module.bindings, "main");
        auto fn = entry ? std::get_if<Fn>(&module.ctx[entry->target]) : nullptr;
        if (!fn || !fn->body || !fn->parameters.empty()) {
            module.entry_error = Diag{DiagId::invalid_module,
                entry ? entry->declaration.value_or(Span{end, end}) : Span{end, end},
                "running a module requires a parameterless fn main"};
        } else {
            auto span = entry->declaration.value_or(Span{end, end});
            auto result = std::get<FnType>(module.ctx[fn->signature]).result;
            auto call = module.ctx.add(Expr{result, FnCall{EntRef{entry->target, span}, {}}});
            module.entry.tail = EntRef{call, span};
            module.entry.result = result;
        }
    } else {
        auto entry = elaborator.body(source->root, root, diagnostics);
        if (!entry)
            return entry.error();
        module.entry = std::move(entry).value();
        module.bindings = std::move(root.bindings);
    }
    if (auto status = validate_exports(module.native_exports, module.ctx, diagnostics); !status)
        return status.error();
    return module;
}
} // namespace islang
