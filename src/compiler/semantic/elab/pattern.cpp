#include "elaborator.hpp"
#include <algorithm>

namespace islang {
Result<CompentRef> Elaborator::elaborate_pattern(parser::ParsentRef ref, const semantic::Scope& env,
                                                 std::optional<CompentRef> enumeration) {
    const auto& node = parsent[ref];
    if (auto group = std::get_if<parser::Group>(&node.as))
        return elaborate_pattern(*group->inner, env, enumeration);
    const auto& syntax = std::get<parser::PatternTerm>(node.as);
    using Syntax = parser::PatternSyntax;
    Pattern pattern{PatternOp::any};
    pattern.rest = syntax.rest;
    pattern.writable = syntax.writable;
    switch (syntax.kind) {
        case Syntax::any: break;
        case Syntax::exact:
        case Syntax::variant: {
            auto value = [&]() -> Result<CompentRef> {
                if (enumeration) {
                    const auto* name = std::get_if<parser::Name>(&parsent[*syntax.operand].as);
                    if (name && !name->builtin)
                        if (auto member = lookup_member(*enumeration, name->text)) {
                            record(name->span, member->target, OccurrenceRole::reference,
                                   member->declaration);
                            return member->target;
                        }
                }
                return elaborate_compent(*syntax.operand, env);
            }();
            if (!value)
                return value.error();
            if (syntax.kind == Syntax::exact && std::holds_alternative<Pattern>(ctx[*value]))
                return *value;
            auto variant = std::get_if<EnumVariant>(&ctx[*value]);
            if (syntax.kind == Syntax::variant && ctx.is_type(*value)) {
                if (*value == Compctx::unit && !syntax.parts.empty())
                    return Diag{DiagId::invalid_operation, node.span, "unit alternative has no payload"};
                pattern.op = PatternOp::sum_variant;
                pattern.operand = *value;
                break;
            }
            if (syntax.kind == Syntax::variant && !variant)
                return Diag{DiagId::invalid_operation, node.span,
                            "expected an enum variant or sum alternative type"};
            if (variant && enumeration && variant->owner != *enumeration)
                return Diag{DiagId::invalid_operation, node.span, "pattern belongs to a different enum"};
            if (variant && variant->payload == Compctx::unit && !syntax.parts.empty())
                return Diag{DiagId::invalid_operation, node.span, "variant has no payload"};
            pattern.op = variant ? PatternOp::variant : PatternOp::exact;
            pattern.operand = *value;
            break;
        }
        case Syntax::constraint: {
            auto constraint = elaborate_constraint(*syntax.operand, env);
            if (!constraint)
                return constraint.error();
            pattern.op = PatternOp::constraint;
            pattern.operand = *constraint;
            break;
        }
        case Syntax::capture:
            if (syntax.name->text == "_")
                return Diag{DiagId::expected_name, syntax.name->span, "expected a capture name"};
            if (syntax.legacy_capture && warnings && warned_legacy_captures.insert(ref).second)
                warnings->push_back({DiagId::invalid_operation, syntax.name->span,
                    "bare variant payload capture is deprecated; write 'as " + syntax.name->text + "'",
                    Severity::warning});
            pattern.op = PatternOp::capture;
            pattern.capture = syntax.name;
            break;
        case Syntax::either: pattern.op = PatternOp::either; break;
        case Syntax::tuple:  pattern.op = PatternOp::tuple; break;
        case Syntax::array:  pattern.op = PatternOp::array; break;
        case Syntax::structure: {
            pattern.op = PatternOp::structure;
            if (syntax.operand) {
                auto type = elaborate_compent(*syntax.operand, env);
                if (!type)
                    return type.error();
                if (!std::holds_alternative<Struct>(ctx[*type]))
                    return Diag{DiagId::expected_type, parsent[*syntax.operand].span,
                                "expected a struct type in value pattern"};
                pattern.operand = *type;
            }
            std::set<std::string_view> names;
            std::set<std::size_t> positions;
            for (const auto& field : syntax.fields) {
                if (!names.insert(field.text).second)
                    return Diag{DiagId::duplicate_binding, field.span,
                                "duplicate struct pattern field '" + field.text + "'"};
                if (!pattern.operand) {
                    pattern.fields.push_back({field.text, 0, field.span});
                    continue;
                }
                const auto& fields = std::get<Struct>(ctx[*pattern.operand]).fields;
                const auto* member = lookup_member(*pattern.operand, field.text);
                auto found = member ? std::ranges::find(fields, member->target) : fields.end();
                if (found == fields.end())
                    return Diag{DiagId::unknown_member, field.span,
                                "unknown instance field '" + field.text + "'"};
                auto position = static_cast<std::size_t>(found - fields.begin());
                if (!positions.insert(position).second)
                    return Diag{DiagId::duplicate_binding, field.span,
                                "struct pattern names the same field twice"};
                pattern.fields.push_back({field.text, position, field.span});
                record(field.span, member->target, OccurrenceRole::reference, member->declaration);
            }
            break;
        }
        case Syntax::bindings: {
            pattern.op = PatternOp::bindings;
            pattern.binding_kind = syntax.binding_kind;
            std::set<std::string_view> names;
            for (const auto& member : syntax.fields) {
                if (!names.insert(member.text).second)
                    return Diag{DiagId::duplicate_binding, member.span,
                                "duplicate pattern binding '" + member.text + "'"};
                pattern.fields.push_back({member.text, 0, member.span});
            }
            break;
        }
        case Syntax::scope:
        case Syntax::constscope:
            pattern.op = PatternOp::shape;
            pattern.shapes = scope_shape(syntax.kind == Syntax::constscope);
            break;
        case Syntax::region:
            pattern.op = PatternOp::shape;
            pattern.shapes = region_shape();
            break;
        case Syntax::literal:
            pattern.op = PatternOp::shape;
            pattern.shapes = literal_shape();
            break;
    }

    for (std::size_t i = 0; i < syntax.parts.size(); ++i) {
        auto child = elaborate_pattern(syntax.parts[i], env, syntax.kind == Syntax::either ||
            syntax.kind == Syntax::capture || syntax.kind == Syntax::constraint ? enumeration :
            std::nullopt);
        if (!child)
            return child.error();
        if (syntax.kind == Syntax::bindings && syntax.binding_constraints[i]) {
            auto constraint = elaborate_constraint(*syntax.binding_constraints[i], env);
            if (!constraint)
                return constraint.error();
            child = ctx.add(Pattern{PatternOp::constraint, {*child}, *constraint});
        }
        pattern.parts.push_back(*child);
    }

    if (pattern.op == PatternOp::shape && !pattern.parts.empty() &&
        std::get<Pattern>(ctx[pattern.parts.front()]).op == PatternOp::any)
        pattern.parts.clear();

    if (pattern.op == PatternOp::either) {
        std::uint64_t mask = 0;
        for (auto part : pattern.parts) {
            const auto& child = std::get<Pattern>(ctx[part]);
            if (child.op != PatternOp::shape || child.writable || !child.parts.empty()) {
                mask = 0;
                break;
            }
            mask |= child.shapes;
        }
        if (mask)
            pattern = Pattern{PatternOp::shape, {}, {}, {}, mask};
    }
    return ctx.add(std::move(pattern));
}

Status Elaborator::validate_pattern(CompentRef id, Span span) const {
    using Names = std::set<std::string_view>;
    auto collect = [&](auto&& recurse, CompentRef ref) -> Result<Names> {
        const auto& pattern = std::get<Pattern>(ctx[ref]);
        Names names;
        if (pattern.capture)
            names.insert(pattern.capture->text);
        for (std::size_t i = 0; i < pattern.parts.size(); ++i) {
            auto inner = recurse(recurse, pattern.parts[i]);
            if (!inner)
                return inner.error();
            if (pattern.op == PatternOp::either) {
                if (i == 0)
                    names = std::move(*inner);
                else if (names != *inner)
                    return Diag{DiagId::invalid_operation, span,
                                "pattern alternatives must capture the same names"};
                continue;
            }
            for (auto name : *inner)
                if (!names.insert(name).second)
                    return Diag{DiagId::duplicate_binding, span,
                                "duplicate pattern capture '" + std::string(name) + "'"};
        }
        return names;
    };
    auto captures = collect(collect, id);
    if (!captures)
        return captures.error();
    return std::monostate{};
}

Result<Elaborator::PatternMatch> Elaborator::match_pattern(CompentRef id, EntRef subject,
    bool runtime, std::optional<CompentRef> assumed_variant) {
    const auto span = subject.span;
    const auto pattern = std::get<Pattern>(ctx[id]);
    const PatternMatch unmatched{false, {}, {}};
    auto boolean = [](bool value, Span span) { return EntRef{Compctx::boolean(value), span}; };
    auto select = [&](CompentRef type, EntRef condition, EntRef yes, EntRef no) {
        return EntRef{ctx.add(Expr{type, Conditional{condition, yes, no}}), span};
    };
    auto compare = [&](EntRef lhs, EntRef rhs) {
        return EntRef{ctx.add(Expr{Compctx::bool_type, Comparison{Relation::equal, lhs, rhs}}), span};
    };
    auto merge = [&](PatternMatch& current, PatternMatch next) {
        if (!next.possible) {
            current = unmatched;
            return;
        }
        if (current.condition && next.condition)
            current.condition = select(Compctx::bool_type, *current.condition,
                                       *next.condition, boolean(false, span));
        else if (next.condition)
            current.condition = next.condition;
        for (auto& item : next.captures)
            current.captures.push_back(std::move(item));
    };
    auto match_parts = [&](std::size_t extent, auto part_at) -> Result<PatternMatch> {
        if (extent < pattern.parts.size() || (!pattern.rest && extent != pattern.parts.size()))
            return unmatched;
        PatternMatch result;
        for (std::size_t i = 0; i < pattern.parts.size() && result.possible; ++i) {
            auto component = part_at(i);
            if (!component)
                return unmatched;
            auto next = match_pattern(pattern.parts[i], *component, runtime);
            if (!next)
                return next.error();
            merge(result, std::move(next).value());
        }
        return result;
    };
    auto project = [&](CompentRef type, std::size_t position) {
        auto index = ctx.intern_literal(Number{ValueType::usize, position});
        return EntRef{ctx.add(ArrayIndex{type, subject, {index, span}}), span};
    };

    switch (pattern.op) {
        case PatternOp::any:
            return PatternMatch{};
        case PatternOp::exact: {
            auto expected = *pattern.operand;
            if (subject.id == expected)
                return PatternMatch{};
            if (!runtime || ctx.is_literal(subject.id) || !ctx.is_literal(expected) ||
                ctx.type_of_value(subject.id) != ctx.type_of_value(expected))
                return unmatched;
            if (!is_scalar(ctx.value_type(expected)))
                return Diag{DiagId::invalid_operation, span, "runtime exact pattern requires a scalar value"};
            return PatternMatch{true, compare(subject, {expected, span}), {}};
        }
        case PatternOp::constraint: {
            const auto constraint = *pattern.operand;
            if (runtime && std::holds_alternative<Pattern>(ctx[constraint])) {
                auto result = match_pattern(constraint, subject, true, assumed_variant);
                if (!result || !result->possible)
                    return result;
                auto checked = std::move(result).value();
                checked.captures.clear();
                auto inner = match_pattern(pattern.parts.front(), subject, true, assumed_variant);
                if (!inner)
                    return inner.error();
                merge(checked, std::move(inner).value());
                return checked;
            }
            auto check = matches_constraint(subject, constraint);
            if (!check)
                return check.error();
            if (!*check)
                return unmatched;
            return match_pattern(pattern.parts.front(), subject, runtime, assumed_variant);
        }
        case PatternOp::capture: {
            auto result = match_pattern(pattern.parts.front(), subject, runtime, assumed_variant);
            if (!result || !result->possible)
                return result;
            auto matched = std::move(result).value();
            matched.captures.push_back({*pattern.capture, subject});
            return matched;
        }
        case PatternOp::either: {
            std::vector<PatternMatch> alternatives;
            for (auto part : pattern.parts) {
                auto candidate = match_pattern(part, subject, runtime, assumed_variant);
                if (!candidate)
                    return candidate.error();
                if (candidate->possible) {
                    alternatives.push_back(std::move(candidate).value());
                    if (!alternatives.back().condition)
                        break;
                }
            }
            if (alternatives.empty())
                return unmatched;
            auto result = std::move(alternatives.back());
            alternatives.pop_back();
            for (auto it = alternatives.rbegin(); it != alternatives.rend(); ++it) {
                auto test = *it->condition;
                if (result.condition)
                    result.condition = select(Compctx::bool_type, test, boolean(true, span),
                                              *result.condition);
                for (auto& capture : result.captures) {
                    auto other = std::ranges::find_if(it->captures, [&](const auto& item) {
                        return item.name.text == capture.name.text;
                    });
                    auto type = ctx.type_of_value(capture.value.id);
                    if (other == it->captures.end() || !type ||
                        type != ctx.type_of_value(other->value.id))
                        return Diag{DiagId::invalid_operation, span,
                                    "pattern alternatives have incompatible capture types"};
                    capture.value = select(*type, test, other->value, capture.value);
                }
            }
            return result;
        }
        case PatternOp::shape: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            "compent shape pattern requires a compile-time subject"};
            if (!(compent_shape(subject.id, ctx) & pattern.shapes))
                return unmatched;
            auto region = subject.id;
            if (const auto* variant = std::get_if<EnumVariant>(&ctx[region]); variant && variant->region)
                region = *variant->region;
            if (pattern.writable && !ctx.writable(region))
                return unmatched;
            if (pattern.parts.empty())
                return PatternMatch{};
            return match_pattern(pattern.parts.front(), {ctx.region_of(region)->type, span});
        }
        case PatternOp::tuple: {
            if (subject.id == Compctx::unit ||
                (runtime && ctx.type_of_value(subject.id) == Compctx::unit))
                return match_parts(0, [](std::size_t) { return std::optional<EntRef>{}; });
            if (auto tuple = std::get_if<Tuple>(&ctx[subject.id])) {
                return match_parts(tuple->parts.size(), [&](std::size_t i) {
                    return std::optional{EntRef{std::get<Tuple>(ctx[subject.id]).parts[i], span}};
                });
            }
            if (auto init = std::get_if<TupleInit>(&ctx[subject.id])) {
                return match_parts(init->parts.size(), [&](std::size_t i) {
                    return std::optional{std::get<TupleInit>(ctx[subject.id]).parts[i]};
                });
            }
            auto type = ctx.type_of_value(subject.id);
            auto tuple = runtime && type ? std::get_if<Tuple>(&ctx[*type]) : nullptr;
            if (!tuple)
                return unmatched;
            return match_parts(tuple->parts.size(), [&](std::size_t i) {
                return std::optional{project(std::get<Tuple>(ctx[*type]).parts[i], i)};
            });
        }
        case PatternOp::array: {
            if (auto init = std::get_if<ArrayInit>(&ctx[subject.id])) {
                return match_parts(init->elements.size(), [&](std::size_t i) {
                    return std::optional{std::get<ArrayInit>(ctx[subject.id]).elements[i]};
                });
            }
            auto type = ctx.type_of_value(subject.id);
            auto array = runtime && type ? std::get_if<Array>(&ctx[*type]) : nullptr;
            if (!array)
                return unmatched;
            const auto element = array->element;
            return match_parts(static_cast<std::size_t>(array->extent), [&](std::size_t i) {
                return std::optional{project(element, i)};
            });
        }
        case PatternOp::structure: {
            if (!pattern.operand) {
                const auto* structure = std::get_if<Struct>(&ctx[subject.id]);
                if (!structure)
                    return unmatched;
                if (trace) {
                    // Field lookup is independent of arity and of earlier subpattern failures.
                    for (const auto& field : pattern.fields) {
                        const auto* member = lookup_member(subject.id, field.name);
                        if (member && std::ranges::find(structure->fields, member->target) !=
                                          structure->fields.end())
                            trace->pattern_fields.push_back({field.span, member->target,
                                OccurrenceRole::reference, member->declaration});
                        else
                            trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_field;
                    }
                }
                std::set<CompentRef> seen;
                return match_parts(structure->fields.size(), [&](std::size_t i) -> std::optional<EntRef> {
                    const auto& fields = std::get<Struct>(ctx[subject.id]).fields;
                    auto member = lookup_member(subject.id, pattern.fields[i].name);
                    if (!member || std::ranges::find(fields, member->target) == fields.end() ||
                        !seen.insert(member->target).second)
                        return {};
                    return EntRef{member->target, span};
                });
            }
            auto type = *pattern.operand;
            if (ctx.type_of_value(subject.id) != type)
                return unmatched;
            const bool construct = std::holds_alternative<StructInit>(ctx[subject.id]);
            if (!construct && !runtime)
                return unmatched;
            return match_parts(std::get<Struct>(ctx[type]).fields.size(),
                [&](std::size_t i) -> std::optional<EntRef> {
                    const auto position = pattern.fields[i].position;
                    auto field = std::get<Struct>(ctx[type]).fields[position];
                    if (!construct)
                        return project(ctx.region_of(field)->type, position);
                    const auto& args = std::get<StructInit>(ctx[subject.id]).arguments;
                    if (position < args.size())
                        return args[position];
                    return ctx.region_of(field)->initial;
                });
        }
        case PatternOp::bindings: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            "binding pattern requires a compile-time type"};
            auto extent = [&]() -> std::optional<std::size_t> {
                const auto& type = ctx[subject.id];
                switch (*pattern.binding_kind) {
                    case Kind::structure:
                        if (const auto* item = std::get_if<Struct>(&type)) return item->members.size();
                        break;
                    case Kind::enumeration:
                        if (const auto* item = std::get_if<Enum>(&type)) return item->members.size();
                        break;
                    case Kind::union_:
                        if (const auto* item = std::get_if<Union>(&type)) return item->members.size();
                        break;
                    case Kind::tuple:
                        if (const auto* item = std::get_if<Tuple>(&type)) return item->members.size();
                        break;
                    default: break;
                }
                return std::nullopt;
            }();
            if (!extent)
                return unmatched;
            if (trace) {
                for (const auto& field : pattern.fields) {
                    if (const auto* member = lookup_member(subject.id, field.name))
                        trace->pattern_fields.push_back({field.span, member->target,
                            OccurrenceRole::reference, member->declaration});
                    else
                        trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_member;
                }
            }
            return match_parts(*extent, [&](std::size_t i) -> std::optional<EntRef> {
                if (const auto* member = lookup_member(subject.id, pattern.fields[i].name))
                    return EntRef{member->target, span};
                return std::nullopt;
            });
        }
        case PatternOp::variant:
        case PatternOp::sum_variant: {
            const auto type = ctx.type_of_value(subject.id);
            auto selected = pattern.operand;
            if (pattern.op == PatternOp::sum_variant)
                selected = type ? ctx.sum_variant(*type, *pattern.operand) : std::nullopt;
            if (!selected || (assumed_variant && assumed_variant != selected))
                return unmatched;
            const auto variant = std::get<EnumVariant>(ctx[*selected]);
            if (auto init = std::get_if<EnumInit>(&ctx[subject.id])) {
                if (init->variant != *selected)
                    return unmatched;
                if (pattern.parts.empty())
                    return PatternMatch{};
                return match_pattern(pattern.parts.front(), *init->payload, runtime);
            }
            if (!runtime || type != variant.owner)
                return unmatched;
            PatternMatch result;
            if (!assumed_variant)
                result.condition = variant_test(subject, variant);
            if (!pattern.parts.empty()) {
                auto next = match_pattern(pattern.parts.front(), variant_payload(subject, variant), true);
                if (!next)
                    return next.error();
                merge(result, std::move(next).value());
            }
            return result;
        }
    }
    return unmatched;
}

Result<CompentRef> Elaborator::evaluate_concept(CompentRef id, Span span, ConceptMembers* evidence) {
    constexpr std::size_t max_concept_depth = 64;
    if (active_concepts.size() >= max_concept_depth)
        return Diag{DiagId::invalid_operation, span, "concept evaluation depth limit exceeded"};
    if (!active_concepts.insert(id).second)
        return Diag{DiagId::invalid_operation, span, "cyclic concept evaluation"};
    const auto definition = std::get<Concept>(ctx[id]);
    const auto& syntax = std::get<parser::Concept>(parsent[definition.definition].as);
    semantic::Scope captured{nullptr, definition.captures};
    ConceptMembers members;
    auto* previous = std::exchange(probing_members, evidence ? &members : nullptr);
    const auto previous_subject = std::exchange(probing_subject, false);
    auto result = elaborate_concept(syntax, captured);
    probing_subject = previous_subject;
    probing_members = previous;
    active_concepts.erase(id);
    if (evidence && result && *result == Compctx::boolean(true))
        evidence->merge(members);
    return result;
}

Result<CompentRef> Elaborator::elaborate_concept(const parser::Concept& concept_,
                                                 const semantic::Scope& env) {
    const auto observe = [&](Span span, ProbeState state) {
        if (trace)
            trace->probes[{span.begin, span.end}] |= state;
    };
    auto fail = [&](std::size_t next) {
        for (; next < concept_.requirements.size(); ++next) {
            observe(parsent[concept_.requirements[next].subject].span, ProbeState::skipped);
            observe(parsent[concept_.requirements[next].constraint].span, ProbeState::skipped);
        }
        return Compctx::boolean(false);
    };
    for (std::size_t i = 0; i < concept_.requirements.size(); ++i) {
        const auto& requirement = concept_.requirements[i];
        observe(parsent[requirement.subject].span, ProbeState::checked);
        const auto previous_probe = std::exchange(probing_subject, true);
        auto subject = use(requirement.subject, env);
        probing_subject = previous_probe;
        if (!subject) {
            if (subject.error().code == DiagId::unknown_member) {
                observe(subject.error().span, ProbeState::missing_member);
                observe(parsent[requirement.constraint].span, ProbeState::skipped);
                return fail(i + 1);
            }
            return subject.error();
        }
        observe(parsent[requirement.constraint].span, ProbeState::checked);
        auto right = [&]() -> Result<CompentRef> {
            if (!requirement.exact)
                return elaborate_constraint(requirement.constraint, env);
            return elaborate_compent(requirement.constraint, env);
        }();
        if (!right)
            return right.error();
        if (!requirement.exact || std::holds_alternative<Pattern>(ctx[*right])) {
            auto result = matches_constraint(*subject, *right);
            if (!result)
                return result.error();
            if (!*result)
                return fail(i + 1);
        } else if (ctx.is_type(*right) && !ctx.is_type(subject->id)) {
            if (ctx.storage_root(subject->id) || ctx.type_of_value(subject->id) != *right)
                return fail(i + 1);
        } else if (subject->id != *right) {
            return fail(i + 1);
        }
    }
    return Compctx::boolean(true);
}

Status Elaborator::bind_captures(const std::vector<PatternCapture>& captures, semantic::Scope& env,
                                 SemTree* program, bool mut) {
    if (program)
        for (const auto& capture : captures)
            if (!ctx.type_of_value(capture.value.id))
                return Diag{DiagId::expected_type, capture.name.span, "capture has no value type"};

    for (const auto& capture : captures) {
        auto target = capture.value.id;
        if (program) {
            auto value = as_value(capture.value);
            target = ctx.add(Region{*ctx.type_of_value(value.id),
                mut ? RegionAccess::writable : RegionAccess::immutable, value});
            owned.insert(target);
            declare_region(*program, {target, capture.name.span}, value);
        }
        parser::Declaration decl{capture.name, {}, false, false, {},
                                 program ? std::optional{parser::BindingConstraint{}} : std::nullopt};
        if (auto status = establish_binding(decl, target, env); !status)
            return status;
    }
    return std::monostate{};
}

Status Elaborator::destructure(const parser::Destructure& form, semantic::Scope& env,
                               SemTree* program) {
    const auto span = parsent[form.pattern].span;
    if (form.region && !program)
        return Diag{DiagId::invalid_operation, span, "let destructuring requires a value scope"};
    auto pattern = elaborate_pattern(form.pattern, env);
    if (!pattern)
        return pattern.error();
    if (auto status = validate_pattern(*pattern, span); !status)
        return status;
    auto subject = form.region ? runtime_value(form.subject, env) : use(form.subject, env);
    if (!subject)
        return subject.error();
    if (form.region) {
        const auto initial = *subject;
        auto type = *ctx.type_of_value(subject->id);
        auto temporary = ctx.add(Region{type, RegionAccess::immutable, initial});
        auto saved = as_value({temporary, initial.span});
        auto result = match_pattern(*pattern, saved, true);
        if (!result)
            return result.error();
        if (!result->possible || result->condition)
            return Diag{DiagId::invalid_operation, span, "let pattern must match every value of the type"};
        owned.insert(temporary);
        program->statements.emplace_back(Declare{{temporary, initial.span}, initial});
        return bind_captures(result->captures, env, program, form.mut);
    }
    auto result = match_pattern(*pattern, *subject);
    if (!result)
        return result.error();
    if (!result->possible)
        return Diag{DiagId::invalid_operation, span, "use destructuring pattern did not match"};
    if (auto status = bind_captures(result->captures, env); !status)
        return status;
    if (program) {
        for (const auto& capture : result->captures) {
            auto* region = std::get_if<Region>(&ctx[capture.value.id]);
            if (region && !region->is_static && owned.insert(capture.value.id).second) {
                const auto initial = region->initial;
                declare_region(*program, {capture.value.id, capture.name.span}, initial);
            }
        }
    }
    return std::monostate{};
}
} // namespace islang
