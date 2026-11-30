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
            if (syntax.kind == Syntax::variant && !variant)
                return Diag{DiagId::invalid_operation, node.span, "expected an enum variant pattern"};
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
            pattern.op = PatternOp::capture;
            pattern.capture = syntax.name;
            break;
        case Syntax::either: pattern.op = PatternOp::either; break;
        case Syntax::tuple:  pattern.op = PatternOp::tuple; break;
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

    for (auto part : syntax.parts) {
        auto child = elaborate_pattern(part, env, syntax.kind == Syntax::either ||
            syntax.kind == Syntax::capture || syntax.kind == Syntax::constraint ? enumeration :
            std::nullopt);
        if (!child)
            return child.error();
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
            if (pattern.writable && !ctx.writable(subject.id))
                return unmatched;
            if (pattern.parts.empty())
                return PatternMatch{};
            return match_pattern(pattern.parts.front(), {ctx.region_of(subject.id)->type, span});
        }
        case PatternOp::tuple: {
            std::vector<EntRef> parts;
            if (subject.id != Compctx::unit) {
                if (auto tuple = std::get_if<Tuple>(&ctx[subject.id])) {
                    for (auto part : tuple->parts)
                        parts.push_back({part, span});
                } else if (auto init = std::get_if<TupleInit>(&ctx[subject.id])) {
                    parts = init->parts;
                } else if (runtime) {
                    auto type = ctx.type_of_value(subject.id);
                    if (!type)
                        return unmatched;
                    if (*type != Compctx::unit) {
                        auto tuple = std::get_if<Tuple>(&ctx[*type]);
                        if (!tuple)
                            return unmatched;
                        const auto types = tuple->parts;
                        for (std::size_t i = 0; i < types.size(); ++i) {
                            auto index = ctx.intern_literal(Number{ValueType::usize, i});
                            auto id = ctx.add(ArrayIndex{types[i], subject, {index, span}});
                            parts.push_back({id, span});
                        }
                    }
                } else {
                    return unmatched;
                }
            }
            if (parts.size() < pattern.parts.size() || (!pattern.rest && parts.size() != pattern.parts.size()))
                return unmatched;
            PatternMatch result;
            for (std::size_t i = 0; i < pattern.parts.size() && result.possible; ++i) {
                auto next = match_pattern(pattern.parts[i], parts[i], runtime);
                if (!next)
                    return next.error();
                merge(result, std::move(next).value());
            }
            return result;
        }
        case PatternOp::variant: {
            const auto variant = std::get<EnumVariant>(ctx[*pattern.operand]);
            if (auto init = std::get_if<EnumInit>(&ctx[subject.id])) {
                if (init->variant != *pattern.operand)
                    return unmatched;
                if (pattern.parts.empty())
                    return PatternMatch{};
                return match_pattern(pattern.parts.front(), *init->payload, runtime);
            }
            if (!runtime || ctx.type_of_value(subject.id) != variant.owner ||
                (assumed_variant && *assumed_variant != *pattern.operand))
                return unmatched;
            PatternMatch result;
            if (!assumed_variant) {
                auto usize = ctx.basetype(ValueType::usize);
                auto tag = ctx.add(Expr{usize, EnumComponent{subject, true}});
                auto ordinal = ctx.intern_literal(Number{ValueType::usize, variant.index});
                result.condition = compare({tag, span}, {ordinal, span});
            }
            if (!pattern.parts.empty()) {
                auto payload = ctx.add(Expr{variant.payload, EnumComponent{subject, false}});
                auto next = match_pattern(pattern.parts.front(), {payload, span}, true);
                if (!next)
                    return next.error();
                merge(result, std::move(next).value());
            }
            return result;
        }
    }
    return unmatched;
}

Result<CompentRef> Elaborator::elaborate_concept(const parser::Concept& concept_,
                                                 const semantic::Scope& env) {
    for (const auto& requirement : concept_.requirements) {
        auto right = [&]() -> Result<CompentRef> {
            if (!requirement.exact)
                return elaborate_constraint(requirement.constraint, env);
            return elaborate_compent(requirement.constraint, env);
        }();
        if (!right)
            return right.error();
        auto subject = use(requirement.subject, env);
        if (!subject) {
            if (subject.error().code == DiagId::unknown_member)
                return Compctx::boolean(false);
            return subject.error();
        }
        if (!requirement.exact || std::holds_alternative<Pattern>(ctx[*right])) {
            auto result = matches_constraint(*subject, *right);
            if (!result)
                return result.error();
            if (!*result)
                return Compctx::boolean(false);
        } else if (ctx.is_type(*right) && !ctx.is_type(subject->id)) {
            if (ctx.storage_root(subject->id) || ctx.type_of_value(subject->id) != *right)
                return Compctx::boolean(false);
        } else if (subject->id != *right) {
            return Compctx::boolean(false);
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
