#include "elaborator.hpp"
#include "compiler/semantic/captures.hpp"
#include <algorithm>
#include <functional>

namespace islang {
namespace {
struct InitializerInput {
    std::size_t position;
    EntRef      source;
};

struct ScopedInitializers {
    std::size_t extent{};
    std::vector<std::optional<InitializerInput>> inputs;
};

std::optional<ScopedInitializers> select_initializers(const ExplicitInitializers& initial,
                                                      const Struct& type, const Pattern& pattern) {
    struct Target {
        CompentRef field;
        std::size_t input;
    };
    std::vector<Target> targets;
    targets.reserve(pattern.fields.size());
    for (std::size_t i = 0; i < pattern.fields.size(); ++i)
        targets.push_back({type.fields[*pattern.fields[i].position], i});
    std::ranges::sort(targets, {}, &Target::field);
    ScopedInitializers sequence{initial.extent, std::vector<std::optional<InitializerInput>>(targets.size())};
    for (const auto& write : initial.writes) {
        auto target = std::ranges::lower_bound(targets, write.field, {}, &Target::field);
        if (target == targets.end() || target->field != write.field)
            continue;
        auto& input = sequence.inputs[target->input];
        if (input)
            return {};
        input = InitializerInput{write.position, write.source};
    }
    if (std::ranges::any_of(sequence.inputs, [](const auto& input) { return !input; }))
        return {};
    return sequence;
}
} // namespace

Result<CompentRef> Elaborator::elaborate_pattern(parser::ParsentRef ref, const semantic::Scope& env,
                                                 std::optional<CompentRef> enumeration) {
    PatternNames names;
    return elaborate_pattern(ref, env, enumeration, names);
}

Result<CompentRef> Elaborator::elaborate_pattern(parser::ParsentRef ref, const semantic::Scope& env,
                                                 std::optional<CompentRef> enumeration,
                                                 PatternNames& names) {
    const auto& node = parsent[ref];
    if (auto group = std::get_if<parser::Group>(&node.as))
        return elaborate_pattern(*group->inner, env, enumeration, names);
    const auto& syntax = std::get<parser::PatternTerm>(node.as);
    using Syntax = parser::PatternSyntax;
    Pattern pattern{PatternOp::any};
    pattern.gaps = syntax.gaps;
    pattern.unordered = syntax.unordered;
    pattern.operation = syntax.operation;
    pattern.writable = syntax.writable;
    auto capture_reference = [&](parser::ParsentRef operand) {
        const auto* node = &parsent[operand];
        if (const auto* retain = std::get_if<parser::Retain>(&node->as); retain && retain->resolve)
            node = &parsent[retain->operand];
        const auto* name = std::get_if<parser::Name>(&node->as);
        if (!name || name->builtin)
            return false;
        auto found = names.find(name->text);
        if (found == names.end())
            return false;
        pattern.reference = *name;
        pattern.reference_binding = found->second;
        pattern.depends_on_capture = true;
        return true;
    };
    switch (syntax.kind) {
        case Syntax::any: break;
        case Syntax::exact:
        case Syntax::variant: {
            if (syntax.kind == Syntax::exact && capture_reference(*syntax.operand)) {
                pattern.op = PatternOp::reference;
                break;
            }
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
            if (syntax.kind == Syntax::exact && std::holds_alternative<Pattern>(ctx[*value]) &&
                !std::holds_alternative<parser::KindKeyword>(parsent[*syntax.operand].as)) {
                auto collect = [&](auto&& self, CompentRef ref) -> void {
                    const auto& child = std::get<Pattern>(ctx[ref]);
                    if (child.capture)
                        names.try_emplace(child.capture->text, child.capture->span);
                    for (auto part : child.parts)
                        self(self, part);
                    for (auto selector : child.tuple_indices)
                        if (selector)
                            self(self, *selector);
                };
                collect(collect, *value);
                return *value;
            }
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
            // The general tuple type pattern can bootstrap without looking up Type,
            // whose library definition contains Tuple.
            auto inner = syntax.parts.front();
            while (const auto* group = std::get_if<parser::Group>(&parsent[inner].as))
                inner = *group->inner;
            const auto* tuple = std::get_if<parser::PatternTerm>(&parsent[inner].as);
            if (kind_reference(parsent, *syntax.operand) == Kind::type && tuple &&
                tuple->kind == Syntax::tuple && tuple->parts.empty() && !tuple->gaps.empty())
                return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(Kind::tuple)});
            pattern.op = PatternOp::constraint;
            if (!capture_reference(*syntax.operand)) {
                auto constraint = elaborate_constraint(*syntax.operand, env);
                if (!constraint)
                    return constraint.error();
                pattern.operand = *constraint;
            }
            break;
        }
        case Syntax::capture:
            if (syntax.legacy_capture && warnings && warned_legacy_captures.insert(ref).second)
                warnings->push_back({DiagId::invalid_operation, syntax.name->span,
                    "bare variant payload capture is deprecated; write 'as " + syntax.name->text + "'",
                    Severity::warning});
            pattern.op = PatternOp::capture;
            if (syntax.name->text != "_")
                pattern.capture = syntax.name;
            break;
        case Syntax::either: pattern.op = PatternOp::either; break;
        case Syntax::pack:
        case Syntax::tuple:
            pattern.op = syntax.kind == Syntax::pack ? PatternOp::pack : PatternOp::tuple;
            for (const auto& selector : syntax.tuple_selectors)
                pattern.fields.push_back(selector.name
                    ? Pattern::Field{selector.name->text, {}, selector.name->span} : Pattern::Field{});
            break;
        case Syntax::array:  pattern.op = PatternOp::array; break;
        case Syntax::name_binding: pattern.op = PatternOp::name_binding; break;
        case Syntax::signature:
            pattern.op = PatternOp::signature;
            pattern.signature_kind = syntax.signature_kind;
            for (const auto& field : syntax.fields)
                pattern.fields.push_back({field.text, {}, field.span});
            break;
        case Syntax::nominal: pattern.op = PatternOp::nominal; break;
        case Syntax::sum: pattern.op = PatternOp::sum; break;
        case Syntax::concept_structure:
            if (!pattern.gaps.empty() && syntax.relations.empty())
                return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(Kind::concept_)});
            pattern.op = PatternOp::concept_structure;
            pattern.relations = syntax.relations;
            break;
        case Syntax::construction: {
            if (!syntax.operand)
                return ctx.add(Pattern{.op = PatternOp::shape, .shapes = aggregate_shape(Kind::construct)});
            auto type = elaborate_compent(*syntax.operand, env);
            if (!type)
                return type.error();
            const auto* structure = std::get_if<Struct>(&ctx[*type]);
            if (!structure)
                return Diag{DiagId::expected_type, parsent[*syntax.operand].span,
                            "expected a struct type in an initializer pattern"};
            const auto fields = structure->fields;
            pattern.op = PatternOp::construction;
            pattern.operand = *type;
            std::set<std::size_t> selected;
            for (auto target : syntax.initialization_targets) {
                const auto& selector = parsent[target];
                auto field = [&]() -> Result<CompentRef> {
                    if (const auto* name = std::get_if<parser::Name>(&selector.as);
                        name && !name->builtin) {
                        if (const auto* member = lookup_member(*type, name->text)) {
                            record(name->span, member->target, OccurrenceRole::reference, member->declaration);
                            return interpret(member->target, name->span, Access::normal);
                        }
                        if (!env.resolve(name->text))
                            return missing_member(*type, *name);
                    }
                    return elaborate_compent(target, env);
                }();
                if (!field)
                    return field.error();
                auto found = std::ranges::find(fields, *field);
                if (found == fields.end())
                    return Diag{DiagId::invalid_initializer, selector.span,
                                "constructor pattern target must be a field of its struct type"};
                auto position = static_cast<std::size_t>(found - fields.begin());
                if (!selected.insert(position).second)
                    return Diag{DiagId::duplicate_binding, selector.span,
                                "constructor pattern names the same field twice"};
                pattern.fields.push_back({{}, position, selector.span});
            }
            break;
        }
        case Syntax::structure: {
            if (!syntax.operand && syntax.parts.empty() && (!syntax.gaps.empty() || syntax.unordered))
                return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(Kind::structure)});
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
                if (field.text.empty()) {
                    pattern.fields.push_back({});
                    continue;
                }
                if (!names.insert(field.text).second)
                    return Diag{DiagId::duplicate_binding, field.span,
                                "duplicate struct pattern field '" + field.text + "'"};
                if (!pattern.operand) {
                    pattern.fields.push_back({field.text, {}, field.span});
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
            if (syntax.parts.empty() && (!syntax.gaps.empty() || syntax.unordered))
                return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(*syntax.binding_kind)});
            pattern.op = PatternOp::bindings;
            pattern.binding_kind = syntax.binding_kind;
            std::set<std::string_view> names;
            for (const auto& member : syntax.fields) {
                if (member.text.empty()) {
                    pattern.fields.push_back({});
                    continue;
                }
                if (!names.insert(member.text).second)
                    return Diag{DiagId::duplicate_binding, member.span,
                                "duplicate pattern binding '" + member.text + "'"};
                pattern.fields.push_back({member.text, {}, member.span});
            }
            break;
        }
        case Syntax::scope:
        case Syntax::constscope:
            pattern.op = PatternOp::shape;
            pattern.shapes = scope_shape(syntax.kind == Syntax::constscope);
            break;
        case Syntax::region:
            if (syntax.parts.empty() && !syntax.writable) {
                pattern.op = PatternOp::shape;
                pattern.shapes = region_shape();
            } else {
                pattern.op = PatternOp::region;
            }
            break;
        case Syntax::literal:
            pattern.op = PatternOp::shape;
            pattern.shapes = literal_shape();
            break;
        case Syntax::pattern:
            pattern.op = PatternOp::shape;
            pattern.shapes = aggregate_shape(Kind::pattern);
            break;
        case Syntax::array_type: pattern.op = PatternOp::array_type; break;
        case Syntax::slice_type: pattern.op = PatternOp::slice_type; break;
        case Syntax::pointer_type: pattern.op = PatternOp::pointer_type; break;
        case Syntax::expr: {
            auto category = ctx.add(Pattern{PatternOp::shape, {}, {}, {}, expr_shape()});
            if (syntax.parts.empty())
                return category;
            auto inner = elaborate_pattern(syntax.parts.front(), env, {}, names);
            if (!inner)
                return inner.error();
            const auto dependent = std::get<Pattern>(ctx[*inner]).depends_on_capture;
            return ctx.add(Pattern{.op = PatternOp::constraint, .parts = {*inner}, .operand = category,
                .depends_on_capture = dependent});
        }
        case Syntax::expr_operation: pattern.op = PatternOp::expr_operation; break;
    }

    pattern.repeats = syntax.repeats;
    const auto prior = syntax.kind == Syntax::either ? names : PatternNames{};
    for (std::size_t i = 0; i < syntax.parts.size(); ++i) {
        auto branch_names = prior;
        auto& captures = syntax.kind == Syntax::either ? branch_names : names;
        if (!syntax.tuple_selectors.empty()) {
            std::optional<CompentRef> index;
            if (auto selector = syntax.tuple_selectors[i].pattern) {
                auto child = elaborate_pattern(*selector, env, {}, captures);
                if (!child)
                    return child.error();
                index = *child;
                pattern.depends_on_capture |= std::get<Pattern>(ctx[*child]).depends_on_capture;
            }
            pattern.tuple_indices.push_back(index);
        }
        auto child = elaborate_pattern(syntax.parts[i], env, syntax.kind == Syntax::either ||
            syntax.kind == Syntax::capture || syntax.kind == Syntax::constraint ? enumeration :
            std::nullopt, captures);
        if (syntax.kind == Syntax::either && i == 0)
            names = std::move(branch_names);
        if (!child)
            return child.error();
        if (syntax.kind == Syntax::bindings && syntax.binding_constraints[i]) {
            auto constraint = elaborate_constraint(*syntax.binding_constraints[i], env);
            if (!constraint)
                return constraint.error();
            child = ctx.add(Pattern{PatternOp::constraint, {*child}, *constraint});
        }
        pattern.parts.push_back(*child);
        pattern.depends_on_capture |= std::get<Pattern>(ctx[*child]).depends_on_capture;
    }
    if (pattern.op == PatternOp::capture && !pattern.capture)
        return pattern.parts.front();
    if (pattern.capture)
        names.try_emplace(pattern.capture->text, pattern.capture->span);

    const auto any = [&](CompentRef part) { return std::get<Pattern>(ctx[part]).op == PatternOp::any; };
    if (pattern.op == PatternOp::signature) {
        const auto count = pattern.fields.size();
        const auto kind = *pattern.signature_kind;
        const bool any_parameters = count == 0 ? !pattern.gaps.empty() :
            pattern.repeats.size() == count &&
            std::ranges::all_of(pattern.fields, [](const auto& field) {
                return field.name.empty() || field.name == "_";
            }) &&
            std::ranges::none_of(pattern.tuple_indices, [](const auto& selector) {
                return selector.has_value();
            }) &&
            std::all_of(pattern.parts.begin(), pattern.parts.begin() + count, any);
        // A form can lack a result constraint. Even ':' followed by a
        // wildcard requires that a result constraint exists.
        const bool any_result = pattern.parts.size() == count ||
            (kind != Kind::form && any(pattern.parts.back()));
        if (any_parameters && any_result)
            return ctx.add(Pattern{.op = PatternOp::signature, .shapes = aggregate_shape(kind)});
    }
    if (pattern.op == PatternOp::name_binding && std::ranges::all_of(pattern.parts, any))
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(Kind::name)});
    if (pattern.op == PatternOp::pack && pattern.parts.empty() && !pattern.gaps.empty())
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, aggregate_shape(Kind::pack)});
    if (pattern.op == PatternOp::nominal && any(pattern.parts.front()))
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, nominal_shape()});
    if (pattern.op == PatternOp::pointer_type && any(pattern.parts.front()))
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, pointer_shape()});
    if (pattern.op == PatternOp::sum && pattern.parts.empty() && pattern.unordered)
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, sum_shape()});
    if ((pattern.op == PatternOp::array_type || pattern.op == PatternOp::slice_type) &&
        std::ranges::all_of(pattern.parts, any)) {
        const auto mask = pattern.op == PatternOp::array_type ? aggregate_shape(Kind::array) : slice_shape();
        return ctx.add(Pattern{PatternOp::shape, {}, {}, {}, mask});
    }
    if (pattern.op == PatternOp::array_type) {
        auto normalize_bound = [&](auto&& self, CompentRef ref) -> CompentRef {
            auto bound = std::get<Pattern>(ctx[ref]);
            if (bound.op == PatternOp::exact) {
                auto size = ctx.integer_value(*bound.operand);
                if (size && *size >= 0)
                    bound.operand = ctx.intern_literal(Number{ValueType::usize, static_cast<std::uint64_t>(*size)});
                else
                    return ref;
            } else if (bound.op == PatternOp::capture || bound.op == PatternOp::constraint ||
                       bound.op == PatternOp::either) {
                for (auto& child : bound.parts)
                    child = self(self, child);
            } else {
                return ref;
            }
            return ctx.add(std::move(bound));
        };
        pattern.parts[1] = normalize_bound(normalize_bound, pattern.parts[1]);
    }

    if (pattern.op == PatternOp::shape && !pattern.parts.empty() &&
        std::get<Pattern>(ctx[pattern.parts.front()]).op == PatternOp::any)
        pattern.parts.clear();

    if (pattern.op == PatternOp::either) {
        std::uint64_t mask = 0;
        bool signatures_only = true;
        for (auto part : pattern.parts) {
            const auto& child = std::get<Pattern>(ctx[part]);
            const auto child_mask = child.category_mask();
            if (!child_mask) {
                mask = 0;
                break;
            }
            mask |= child_mask;
            signatures_only &= child.op == PatternOp::signature;
        }
        if (mask)
            pattern = Pattern{.op = signatures_only ? PatternOp::signature : PatternOp::shape,
                              .shapes = mask};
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
        for (auto index : pattern.tuple_indices) {
            if (!index)
                continue;
            auto inner = recurse(recurse, *index);
            if (!inner)
                return inner.error();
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
    bool runtime, std::optional<CompentRef> assumed_variant,
    std::span<const PatternCapture> captures) {
    const auto span = subject.span;
    auto pattern = std::get<Pattern>(ctx[id]);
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
    auto first_match = [&](std::vector<PatternMatch> alternatives) -> Result<PatternMatch> {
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
    };
    auto captured = [&]() -> Result<EntRef> {
        auto entry = std::ranges::find_if(captures, [&](const auto& capture) {
            return capture.name.text == pattern.reference->text;
        });
        if (entry == captures.end())
            return Diag{DiagId::unknown_name, pattern.reference->span, "pattern capture is unavailable"};
        record(pattern.reference->span, entry->value.id, OccurrenceRole::reference,
               pattern.reference_binding);
        return entry->value;
    };
    auto extend = [](std::span<const PatternCapture> previous, const PatternMatch& next) {
        std::vector<PatternCapture> result(previous.begin(), previous.end());
        result.insert(result.end(), next.captures.begin(), next.captures.end());
        return result;
    };
    using Position = std::optional<std::size_t>;
    auto match_parts = [&](std::size_t extent,
                           const std::function<std::optional<EntRef>(std::size_t)>& part_at,
                           const std::vector<Position>& pins = {},
                           const std::vector<std::string>* labels = nullptr) -> Result<PatternMatch> {
        const auto count = pattern.parts.size();
        if (pattern.repeats.empty() &&
            (extent < count || (!pattern.unordered && pattern.gaps.empty() && extent != count)))
            return unmatched;
        auto eligible = [&](std::size_t item, std::size_t position) {
            return pins.empty() || !pins[item] || *pins[item] == position;
        };
        auto edge = [&](std::size_t item, std::size_t position,
                        std::span<const PatternCapture> available) -> Result<PatternMatch> {
            if (!eligible(item, position))
                return unmatched;
            if (labels && !pattern.fields[item].name.empty() && pattern.fields[item].name != "_" &&
                (position >= labels->size() || (*labels)[position] != pattern.fields[item].name))
                return unmatched;
            auto component = part_at(position);
            if (!component)
                return unmatched;
            PatternMatch result;
            if (!pattern.tuple_indices.empty() && pattern.tuple_indices[item]) {
                auto selector = ctx.intern_literal(Number{ValueType::i32, position});
                if (labels) {
                    if (position >= labels->size() || (*labels)[position].empty() || (*labels)[position] == "_")
                        return unmatched;
                    selector = ctx.intern_name((*labels)[position], {});
                }
                auto matched = match_pattern(*pattern.tuple_indices[item], {selector, span}, false, {}, available);
                if (!matched || !matched->possible)
                    return matched;
                result = std::move(*matched);
            }
            auto local = extend(available, result);
            auto matched = match_pattern(pattern.parts[item], *component, runtime, {}, local);
            if (!matched)
                return matched.error();
            merge(result, std::move(*matched));
            return result;
        };

        if (!pattern.repeats.empty()) {
            if (pattern.unordered)
                return Diag{DiagId::invalid_operation, span, "unordered pattern cannot contain repetition"};
            auto gather = [&](auto&& self, CompentRef ref, std::map<std::string, parser::Name>& names) -> void {
                const auto& child = std::get<Pattern>(ctx[ref]);
                if (child.capture)
                    names.try_emplace(child.capture->text, *child.capture);
                for (auto part : child.parts)
                    self(self, part, names);
                for (auto selector : child.tuple_indices)
                    if (selector)
                        self(self, *selector, names);
            };
            auto pack_captures = [&](std::size_t item, PatternMatch& result,
                                     const std::vector<PatternMatch>& occurrences, std::size_t size) -> Status {
                std::map<std::string, parser::Name> names;
                gather(gather, pattern.parts[item], names);
                if (pattern.tuple_indices.size() > item && pattern.tuple_indices[item])
                    gather(gather, *pattern.tuple_indices[item], names);
                for (const auto& [name, token] : names) {
                    std::vector<EntRef> values;
                    for (std::size_t i = 0; i < size; ++i)
                        for (const auto& capture : occurrences[i].captures)
                            if (capture.name.text == name)
                                values.push_back(capture.value);
                    CompentRef id = Compctx::unit;
                    if (!runtime) {
                        Pack pack;
                        for (auto value : values)
                            pack.parts.push_back(value.id);
                        id = ctx.intern_type(std::move(pack));
                    } else if (!values.empty()) {
                        Tuple tuple;
                        for (auto& value : values) {
                            auto type = ctx.type_of_value(value.id);
                            if (!type)
                                return Diag{DiagId::invalid_operation, span, "repeated runtime captures require typed values"};
                            tuple.parts.push_back(*type);
                            value = as_value(value);
                        }
                        auto type = ctx.intern_type(std::move(tuple));
                        id = ctx.add(TupleInit{type, std::move(values)});
                    }
                    result.captures.push_back({token, {id, span}});
                }
                return std::monostate{};
            };
            const auto gap = [&](std::size_t item) {
                return std::ranges::binary_search(pattern.gaps, item);
            };
            auto search = [&](auto&& self, std::size_t item, std::size_t next,
                              std::span<const PatternCapture> available) -> Result<PatternMatch> {
                if (item == count)
                    return next == extent || gap(item) ? PatternMatch{} : unmatched;
                std::vector<PatternMatch> alternatives;
                const auto limit = gap(item) ? extent : next;
                const bool repeat = std::ranges::binary_search(pattern.repeats, item);
                for (auto start = next; start <= limit; ++start) {
                    std::vector<PatternMatch> occurrences;
                    const auto max = repeat ? extent - start : std::min<std::size_t>(1, extent - start);
                    for (std::size_t n = 0; n < max; ++n) {
                        auto one = edge(item, start + n, available);
                        if (!one)
                            return one.error();
                        if (!one->possible)
                            break;
                        occurrences.push_back(std::move(*one));
                    }
                    const std::size_t minimum = repeat ? 0 : 1;
                    for (auto remaining = occurrences.size() + 1; remaining > minimum; --remaining) {
                        const auto n = remaining - 1;
                        PatternMatch prefix;
                        for (std::size_t i = 0; i < n && repeat; ++i)
                            merge(prefix, PatternMatch{true, occurrences[i].condition, {}});
                        if (repeat) {
                            if (auto status = pack_captures(item, prefix, occurrences, n); !status)
                                return status.error();
                        } else {
                            prefix = occurrences.front();
                        }
                        auto local = extend(available, prefix);
                        auto tail = self(self, item + 1, start + n, local);
                        if (!tail)
                            return tail.error();
                        merge(prefix, std::move(*tail));
                        if (prefix.possible) {
                            alternatives.push_back(std::move(prefix));
                            if (!alternatives.back().condition)
                                return first_match(std::move(alternatives));
                        }
                    }
                }
                return first_match(std::move(alternatives));
            };
            return search(search, 0, 0, captures);
        }

        if (!pattern.unordered && (pattern.gaps.empty() || pattern.gaps.front() == count)) {
            PatternMatch result;
            for (std::size_t i = 0; i < count && result.possible; ++i) {
                auto local = pattern.depends_on_capture ? extend(captures, result)
                                                        : std::vector<PatternCapture>{};
                auto matched = edge(i, i, local);
                if (!matched)
                    return matched.error();
                merge(result, std::move(*matched));
            }
            return result;
        }

        auto gap = [&](std::size_t item) {
            return std::ranges::binary_search(pattern.gaps, item);
        };
        if (pattern.depends_on_capture) {
            std::set<std::size_t> used;
            auto search = [&](auto&& self, std::size_t item, std::size_t next,
                              std::span<const PatternCapture> available) -> Result<PatternMatch> {
                if (item == count)
                    return pattern.unordered || next == extent || gap(item) ? PatternMatch{} : unmatched;
                if (!pattern.unordered && next > extent - (count - item))
                    return unmatched;
                const auto begin = pattern.unordered ? 0 : next;
                const auto end = pattern.unordered ? extent :
                    (gap(item) ? extent - (count - item) + 1 : next + 1);
                std::vector<PatternMatch> alternatives;
                for (auto position = begin; position < end; ++position) {
                    if (used.contains(position))
                        continue;
                    auto first = edge(item, position, available);
                    if (!first)
                        return first.error();
                    if (!first->possible)
                        continue;
                    auto local = extend(available, *first);
                    if (pattern.unordered)
                        used.insert(position);
                    auto rest = self(self, item + 1, position + 1, local);
                    if (pattern.unordered)
                        used.erase(position);
                    if (!rest)
                        return rest.error();
                    auto matched = std::move(first).value();
                    merge(matched, std::move(rest).value());
                    if (matched.possible) {
                        alternatives.push_back(std::move(matched));
                        if (!alternatives.back().condition)
                            break;
                    }
                }
                return first_match(std::move(alternatives));
            };
            return search(search, 0, 0, captures);
        }

        std::map<std::pair<std::size_t, std::size_t>, PatternMatch> edges;
        auto cached_edge = [&](std::size_t item, std::size_t position) -> Result<PatternMatch> {
            auto key = std::pair{item, position};
            if (auto found = edges.find(key); found != edges.end())
                return found->second;
            auto result = edge(item, position, {});
            if (result)
                edges.emplace(key, *result);
            return result;
        };
        if (!pattern.unordered) {
            std::map<std::pair<std::size_t, std::size_t>, PatternMatch> suffixes;
            auto search = [&](auto&& self, std::size_t item, std::size_t position)
                -> Result<PatternMatch> {
                if (item == count)
                    return position == extent || gap(item) ? PatternMatch{} : unmatched;
                if (position > extent - (count - item))
                    return unmatched;
                auto key = std::pair{item, position};
                if (auto found = suffixes.find(key); found != suffixes.end())
                    return found->second;
                const auto last = gap(item) ? extent - (count - item) : position;
                std::vector<PatternMatch> alternatives;
                for (auto candidate = position; candidate <= last; ++candidate) {
                    auto first = cached_edge(item, candidate);
                    if (!first)
                        return first.error();
                    if (!first->possible)
                        continue;
                    auto rest = self(self, item + 1, candidate + 1);
                    if (!rest)
                        return rest.error();
                    auto candidate_match = std::move(first).value();
                    merge(candidate_match, std::move(rest).value());
                    if (!candidate_match.possible)
                        continue;
                    alternatives.push_back(std::move(candidate_match));
                    if (!alternatives.back().condition)
                        break;
                }
                auto result = first_match(std::move(alternatives));
                if (result)
                    suffixes.emplace(key, *result);
                return result;
            };
            return search(search, 0, 0);
        }

        std::set<std::size_t> used;
        if (!runtime) {
            // An augmenting path detects a complete correspondence without
            // enumerating permutations. Choose the first feasible edge in each row.
            auto feasible = [&](std::size_t first) -> Result<bool> {
                std::map<std::size_t, std::size_t> owners;
                auto augment = [&](auto&& self, std::size_t item, std::set<std::size_t>& visited)
                    -> Result<bool> {
                    const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
                    const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
                    for (auto position = begin; position < end; ++position) {
                        if (used.contains(position) || visited.contains(position))
                            continue;
                        auto matched = cached_edge(item, position);
                        if (!matched)
                            return matched.error();
                        if (!matched->possible)
                            continue;
                        visited.insert(position);
                        auto owner = owners.find(position);
                        if (owner != owners.end()) {
                            auto moved = self(self, owner->second, visited);
                            if (!moved)
                                return moved.error();
                            if (!*moved)
                                continue;
                        }
                        owners[position] = item;
                        return true;
                    }
                    return false;
                };
                for (auto item = first; item < count; ++item) {
                    std::set<std::size_t> visited;
                    auto matched = augment(augment, item, visited);
                    if (!matched || !*matched)
                        return matched;
                }
                return true;
            };
            PatternMatch result;
            for (std::size_t item = 0; item < count; ++item) {
                bool selected = false;
                const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
                const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
                for (auto position = begin; position < end; ++position) {
                    if (used.contains(position))
                        continue;
                    auto matched = cached_edge(item, position);
                    if (!matched)
                        return matched.error();
                    if (!matched->possible)
                        continue;
                    used.insert(position);
                    auto rest = feasible(item + 1);
                    if (!rest)
                        return rest.error();
                    if (*rest) {
                        merge(result, std::move(*matched));
                        selected = true;
                        break;
                    }
                    used.erase(position);
                }
                if (!selected)
                    return unmatched;
            }
            return result;
        }

        // A suffix of non-overlapping scalar tests only needs occurrence counts.
        // This also prunes search after a wildcard has taken one of the positions.
        auto exact_begin = count;
        while (exact_begin > 0) {
            const auto item = exact_begin - 1;
            const auto& entry = std::get<Pattern>(ctx[pattern.parts[item]]);
            if ((!pins.empty() && pins[item]) ||
                (!pattern.tuple_indices.empty() && pattern.tuple_indices[item]) ||
                entry.op != PatternOp::exact || !ctx.is_literal(*entry.operand))
                break;
            const auto type = ctx.value_type(*entry.operand);
            // Floating-point equality can equate different literals, e.g. signed zero.
            if (!is_scalar(type) || is_float(type))
                break;
            --exact_begin;
        }
        auto match_literal_suffix = [&](std::size_t first) -> Result<PatternMatch> {
            std::map<CompentRef, std::pair<std::size_t, std::size_t>> counts;
            for (auto item = first; item < count; ++item) {
                const auto value = *std::get<Pattern>(ctx[pattern.parts[item]]).operand;
                auto entry = counts.try_emplace(value, item, 0).first;
                ++entry->second.second;
            }
            const auto size_type = ctx.basetype(ValueType::usize);
            auto size = [&](std::size_t n) {
                return EntRef{ctx.intern_literal(Number{ValueType::usize, n}), span};
            };
            PatternMatch result;
            for (const auto& [_, group] : counts) {
                const auto [item, required] = group;
                std::size_t fixed = 0;
                std::vector<EntRef> tests;
                for (std::size_t position = 0; position < extent; ++position) {
                    if (used.contains(position))
                        continue;
                    auto match = cached_edge(item, position);
                    if (!match)
                        return match.error();
                    if (!match->possible)
                        continue;
                    if (match->condition)
                        tests.push_back(*match->condition);
                    else
                        ++fixed;
                }
                if (fixed >= required)
                    continue;
                const auto needed = required - fixed;
                if (tests.size() < needed)
                    return unmatched;
                auto total = size(0);
                for (auto test : tests) {
                    auto increment = select(size_type, test, size(1), size(0));
                    total = {ctx.add(Expr{size_type, BinaryExpr{BinaryOp::add, span, total, increment}}), span};
                }
                auto test = EntRef{ctx.add(Expr{Compctx::bool_type,
                    Comparison{Relation::greater_equal, total, size(needed)}}), span};
                merge(result, PatternMatch{true, test, {}});
            }
            return result;
        };

        std::map<std::vector<std::size_t>, PatternMatch> suffixes;
        auto search = [&](auto&& self, std::size_t item) -> Result<PatternMatch> {
            if (item == count)
                return PatternMatch{};
            std::vector<std::size_t> key(used.begin(), used.end());
            if (auto found = suffixes.find(key); found != suffixes.end())
                return found->second;
            if (item >= exact_begin) {
                auto result = match_literal_suffix(item);
                if (result)
                    suffixes.emplace(std::move(key), *result);
                return result;
            }
            std::vector<PatternMatch> alternatives;
            const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
            const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
            for (auto position = begin; position < end; ++position) {
                if (used.contains(position))
                    continue;
                auto first = cached_edge(item, position);
                if (!first)
                    return first.error();
                if (!first->possible)
                    continue;
                used.insert(position);
                auto rest = self(self, item + 1);
                used.erase(position);
                if (!rest)
                    return rest.error();
                auto candidate_match = std::move(first).value();
                merge(candidate_match, std::move(rest).value());
                if (!candidate_match.possible)
                    continue;
                alternatives.push_back(std::move(candidate_match));
                if (!alternatives.back().condition)
                    break;
            }
            auto result = first_match(std::move(alternatives));
            if (result)
                suffixes.emplace(std::move(key), *result);
            return result;
        };
        return search(search, 0);
    };
    auto project = [&](CompentRef type, std::size_t position) {
        auto index = ctx.intern_literal(Number{ValueType::usize, position});
        return EntRef{ctx.add(ArrayIndex{type, subject, {index, span}}), span};
    };

    switch (pattern.op) {
        case PatternOp::any:
            return PatternMatch{};
        case PatternOp::name_binding: {
            if (runtime || !std::holds_alternative<Name>(ctx[subject.id]))
                return unmatched;
            auto definition = pending.find(subject.id);
            if (definition != pending.end() &&
                !(definition->second.active && definition->second.unbinding)) {
                auto completed = complete_binding(subject.id, span);
                if (!completed)
                    return completed.error();
            }
            const auto target = std::get<Name>(ctx[subject.id]).target.value_or(subject.id);
            return match_parts(2, [&](std::size_t i) {
                return EntRef{i == 0 ? subject.id : target, span};
            });
        }
        case PatternOp::reference:
        case PatternOp::exact: {
            auto expected = pattern.reference ? captured() :
                Result<EntRef>{EntRef{*pattern.operand, span}};
            if (!expected)
                return expected.error();
            const auto value = expected->id;
            if (subject.id == value)
                return PatternMatch{};
            if (!runtime || (ctx.is_literal(subject.id) && ctx.is_literal(value)) ||
                (!pattern.reference && !ctx.is_literal(value)) ||
                ctx.type_of_value(subject.id) != ctx.type_of_value(value))
                return unmatched;
            if (!is_scalar(ctx.value_type(value)))
                return Diag{DiagId::invalid_operation, span, "runtime exact pattern requires a scalar value"};
            return PatternMatch{true, compare(subject, *expected), {}};
        }
        case PatternOp::constraint: {
            auto selected = pattern.reference ? captured() :
                Result<EntRef>{EntRef{*pattern.operand, span}};
            if (!selected)
                return selected.error();
            const auto constraint = selected->id;
            if (runtime && std::holds_alternative<Pattern>(ctx[constraint])) {
                auto result = match_pattern(constraint, subject, true, assumed_variant, captures);
                if (!result || !result->possible)
                    return result;
                auto checked = std::move(result).value();
                checked.captures.clear();
                auto inner = match_pattern(pattern.parts.front(), subject, true, assumed_variant, captures);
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
            return match_pattern(pattern.parts.front(), subject, runtime, assumed_variant, captures);
        }
        case PatternOp::capture: {
            auto result = match_pattern(pattern.parts.front(), subject, runtime, assumed_variant, captures);
            if (!result || !result->possible)
                return result;
            auto matched = std::move(result).value();
            matched.captures.push_back({*pattern.capture, subject});
            return matched;
        }
        case PatternOp::either: {
            std::vector<PatternMatch> alternatives;
            for (auto part : pattern.parts) {
                auto candidate = match_pattern(part, subject, runtime, assumed_variant, captures);
                if (!candidate)
                    return candidate.error();
                if (candidate->possible) {
                    alternatives.push_back(std::move(candidate).value());
                    if (!alternatives.back().condition)
                        break;
                }
            }
            return first_match(std::move(alternatives));
        }
        case PatternOp::region: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span, "region pattern requires a compent"};
            auto ref = subject.id;
            if (const auto* variant = std::get_if<EnumVariant>(&ctx[ref]); variant && variant->region)
                ref = *variant->region;
            const auto* entry = std::get_if<Region>(&ctx[ref]);
            if (!entry || (entry->access != RegionAccess::immutable) != pattern.writable ||
                entry->initial.has_value() != (pattern.parts.size() == 2))
                return unmatched;
            const auto region = *entry;
            return match_parts(pattern.parts.size(), [&](std::size_t i) {
                return i == 0 ? EntRef{region.type, span} : *region.initial;
            });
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
            return match_pattern(pattern.parts.front(), {ctx.region_of(region)->type, span}, false, {}, captures);
        }
        case PatternOp::pack:
        case PatternOp::tuple: {
            const bool pack = pattern.op == PatternOp::pack;
            if (pack && (runtime || !std::holds_alternative<Pack>(ctx[subject.id])))
                return unmatched;
            if (subject.id == Compctx::unit ||
                (runtime && ctx.type_of_value(subject.id) == Compctx::unit))
                return match_parts(0, [](std::size_t) { return std::optional<EntRef>{}; });
            auto type = pack || std::holds_alternative<Tuple>(ctx[subject.id]) ? std::optional{subject.id}
                : ctx.type_of_value(subject.id);
            if (!type || (!pack && !std::holds_alternative<Tuple>(ctx[*type])))
                return unmatched;
            const bool direct_type = subject.id == *type;
            const bool init = std::holds_alternative<TupleInit>(ctx[subject.id]);
            if (!direct_type && !init && !runtime)
                return unmatched;
            std::vector<Position> pins;
            const auto parts = pack ? std::get<Pack>(ctx[*type]).parts : std::get<Tuple>(ctx[*type]).parts;
            const auto count = parts.size();
            for (std::size_t i = 0; i < pattern.fields.size(); ++i) {
                const auto& field = pattern.fields[i];
                Position position;
                if (!field.name.empty()) {
                    const auto* member = lookup_member(*type, field.name);
                    if (trace && member)
                        trace->pattern_fields.push_back({field.span, member->target,
                            OccurrenceRole::reference, member->declaration});
                    if (trace && !member)
                        trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_field;
                    if (!member)
                        return unmatched;
                    position = static_cast<std::size_t>(*ctx.integer_value(member->target));
                } else if (pattern.tuple_indices[i]) {
                    const auto& selector = std::get<Pattern>(ctx[*pattern.tuple_indices[i]]);
                    if (selector.op == PatternOp::exact) {
                        auto value = ctx.integer_value(*selector.operand);
                        if (!value || *value < 0 || static_cast<std::size_t>(*value) >= count)
                            return unmatched;
                        position = static_cast<std::size_t>(*value);
                    }
                }
                pins.push_back(position);
            }
            return match_parts(count, [&](std::size_t i) {
                if (direct_type)
                    return EntRef{parts[i], span};
                if (init)
                    return std::get<TupleInit>(ctx[subject.id]).parts[i];
                return project(parts[i], i);
            }, pins);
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
            auto type = pattern.operand.value_or(subject.id);
            if (pattern.operand && ctx.type_of_value(subject.id) != type)
                return unmatched;
            const auto* structure = std::get_if<Struct>(&ctx[type]);
            if (!structure)
                return unmatched;
            const auto count = structure->fields.size();
            const bool compact = std::holds_alternative<StructInit>(ctx[subject.id]);
            const auto* scoped = runtime ? nullptr : std::get_if<InstanceInit>(&ctx[subject.id]);
            if (pattern.operand && !compact && !scoped && !runtime)
                return unmatched;
            std::vector<Position> pins;
            std::set<std::size_t> selected;
            bool missing = false;
            for (const auto& field : pattern.fields) {
                auto position = field.position;
                if (!position && !field.name.empty()) {
                    const auto* member = lookup_member(type, field.name);
                    const auto& fields = std::get<Struct>(ctx[type]).fields;
                    auto found = member ? std::ranges::find(fields, member->target) : fields.end();
                    if (found != fields.end()) {
                        position = static_cast<std::size_t>(found - fields.begin());
                        if (trace)
                            trace->pattern_fields.push_back({field.span, member->target,
                                OccurrenceRole::reference, member->declaration});
                    } else {
                        missing = true;
                        if (trace)
                            trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_field;
                    }
                }
                if (position && !selected.insert(*position).second)
                    missing = true;
                pins.push_back(position);
            }
            if (missing)
                return unmatched;

            std::map<CompentRef, std::optional<EntRef>> scoped_fields;
            std::optional<CompentRef> receiver;
            bool opaque = false;
            if (scoped && !pattern.parts.empty()) {
                receiver = scoped->instance.id;
                const auto& initializers = scoped->explicit_initializers;
                opaque = initializers.extent != initializers.writes.size();
                for (const auto& write : initializers.writes) {
                    auto [entry, unique] = scoped_fields.try_emplace(write.field, write.source);
                    if (!unique)
                        entry->second.reset();
                }
            }
            return match_parts(count, [&](std::size_t position) -> std::optional<EntRef> {
                const auto field = std::get<Struct>(ctx[type]).fields[position];
                if (!pattern.operand)
                    return EntRef{field, span};
                if (compact) {
                    const auto& args = std::get<StructInit>(ctx[subject.id]).arguments;
                    return ctx.field_initializer(field, args, position, subject.span);
                }
                if (runtime)
                    return project(ctx.region_of(field)->type, position);
                auto found = scoped_fields.find(field);
                if (found == scoped_fields.end())
                    return ctx.field_initializer(field, {}, position, subject.span, !opaque);
                const auto source = found->second;
                if (!source || ctx.is_literal(source->id))
                    return source;
                // Only expose inputs that can be used outside the construction scope.
                if (opaque || referenced_regions(SemTree{.tail = source}, ctx).contains(*receiver))
                    return {};
                return source;
            }, pins);
        }
        case PatternOp::construction: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            "constructor pattern requires a compile-time subject"};
            if (ctx.is_literal(subject.id))
                return unmatched;
            const auto type = *pattern.operand;
            const auto count = pattern.parts.size();
            auto match_inputs = [&](std::size_t extent, auto input_at) -> Result<PatternMatch> {
                if (extent < count || (pattern.gaps.empty() && extent != count))
                    return unmatched;

                std::size_t next = 0;
                auto gap = pattern.gaps.begin();
                PatternMatch matched;
                std::vector<PatternCapture> available;
                if (pattern.depends_on_capture)
                    available.assign(captures.begin(), captures.end());
                // Each field already has a unique position. A gap changes
                // which position may follow the previous item.
                for (std::size_t i = 0; i < count; ++i) {
                    const bool skip = gap != pattern.gaps.end() && *gap == i;
                    if (skip)
                        ++gap;
                    const auto input = input_at(i);
                    if (input.position < next || (!skip && input.position != next) ||
                        input.position > extent - (count - i))
                        return unmatched;
                    auto result = match_pattern(pattern.parts[i], input.source, false, {}, available);
                    if (!result)
                        return result.error();
                    if (!result->possible)
                        return unmatched;
                    if (pattern.depends_on_capture)
                        available.insert(available.end(), result->captures.begin(), result->captures.end());
                    merge(matched, std::move(*result));
                    next = input.position + 1;
                }
                return next == extent || gap != pattern.gaps.end() ? std::move(matched) : unmatched;
            };
            if (const auto* initial = std::get_if<StructInit>(&ctx[subject.id])) {
                if (initial->type != type ||
                    std::ranges::any_of(pattern.fields, [&](const auto& field) {
                        return *field.position >= initial->arguments.size();
                    }))
                    return unmatched;
                return match_inputs(initial->arguments.size(), [&](std::size_t i) {
                    const auto position = *pattern.fields[i].position;
                    const auto& arguments = std::get<StructInit>(ctx[subject.id]).arguments;
                    return InitializerInput{position, arguments[position]};
                });
            }
            const auto* initial = std::get_if<InstanceInit>(&ctx[subject.id]);
            if (!initial || ctx.region_of(initial->instance.id)->type != type)
                return unmatched;
            if (count == 0 && !pattern.gaps.empty())
                return PatternMatch{};
            auto sequence = select_initializers(initial->explicit_initializers, std::get<Struct>(ctx[type]), pattern);
            if (!sequence)
                return unmatched;
            return match_inputs(sequence->extent, [&](std::size_t i) { return *sequence->inputs[i]; });
        }
        case PatternOp::bindings: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            *pattern.binding_kind == Kind::space ? "binding pattern requires a compile-time space" :
                                "binding pattern requires a compile-time type"};
            const auto* bindings = [&]() -> const Bindings* {
                const auto& type = ctx[subject.id];
                switch (*pattern.binding_kind) {
                    case Kind::space:
                        if (const auto* item = std::get_if<Space>(&type)) return &item->exports;
                        break;
                    case Kind::structure:
                        if (const auto* item = std::get_if<Struct>(&type)) return &item->members;
                        break;
                    case Kind::enumeration:
                        if (const auto* item = std::get_if<Enum>(&type)) return &item->members;
                        break;
                    case Kind::union_:
                        if (const auto* item = std::get_if<Union>(&type)) return &item->members;
                        break;
                    default: break;
                }
                return nullptr;
            }();
            if (!bindings)
                return unmatched;
            std::vector<CompentRef> members;
            for (const auto& binding : *bindings)
                members.push_back(binding.target);
            std::vector<Position> pins;
            bool missing = false;
            for (const auto& field : pattern.fields) {
                Position position;
                if (!field.name.empty()) {
                    const auto* member = find_binding(*bindings, field.name);
                    if (member) {
                        position = static_cast<std::size_t>(member - bindings->data());
                        if (trace)
                            trace->pattern_fields.push_back({field.span, member->target,
                                OccurrenceRole::reference, member->declaration});
                    } else {
                        missing = true;
                        if (trace)
                            trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_member;
                    }
                }
                pins.push_back(position);
            }
            if (missing)
                return unmatched;
            return match_parts(members.size(), [&](std::size_t i) { return EntRef{members[i], span}; }, pins);
        }
        case PatternOp::array_type:
        case PatternOp::slice_type: {
            if (runtime)
                return unmatched;
            const auto* array = std::get_if<Array>(&ctx[subject.id]);
            const auto* slice = std::get_if<Slice>(&ctx[subject.id]);
            if ((pattern.op == PatternOp::array_type && !array) ||
                (pattern.op == PatternOp::slice_type && !slice))
                return unmatched;
            const auto element = array ? array->element : slice->element;
            const auto extent = array ? array->extent : 0;
            return match_parts(pattern.parts.size(), [&](std::size_t i) {
                return EntRef{i == 0 ? element :
                    ctx.intern_literal(Number{ValueType::usize, static_cast<std::uint64_t>(extent)}), span};
            });
        }
        case PatternOp::pointer_type: {
            const auto* pointer = std::get_if<Pointer>(&ctx[subject.id]);
            if (runtime || !pointer)
                return unmatched;
            return match_pattern(pattern.parts.front(), {pointer->target, span}, false, {}, captures);
        }
        case PatternOp::signature: {
            if (runtime)
                return unmatched;
            if (pattern.shapes)
                return pattern.shapes & compent_shape(subject.id, ctx) ? PatternMatch{} : unmatched;
            std::vector<CompentRef> parameters;
            std::vector<std::string> labels;
            std::vector<std::optional<Span>> declarations;
            std::optional<CompentRef> result;
            auto tail_mode = parser::ParameterTail::none;
            if (*pattern.signature_kind == Kind::form) {
                const auto* form = std::get_if<Form>(&ctx[subject.id]);
                if (!form)
                    return unmatched;
                parameters = form->parameters;
                tail_mode = form->tail;
                result = form->result;
                if (const auto* body = std::get_if<FormBody>(&form->body)) {
                    const auto& definition = std::get<parser::Form>((*body->source)[body->definition].as);
                    for (const auto& parameter : definition.parameters) {
                        labels.push_back(parameter.name.text);
                        declarations.push_back(parameter.name.span);
                    }
                }
            } else {
                auto type = subject.id;
                if (*pattern.signature_kind == Kind::fnproto) {
                    const auto* proto = std::get_if<FnProto>(&ctx[subject.id]);
                    if (!proto)
                        return unmatched;
                    type = proto->signature;
                    labels = proto->names;
                    declarations = proto->declarations;
                    result = proto->result_proto;
                } else if (*pattern.signature_kind == Kind::fn) {
                    const auto* fn = std::get_if<Fn>(&ctx[subject.id]);
                    if (!fn)
                        return unmatched;
                    type = fn->signature;
                    labels = fn->names;
                }
                const auto* signature = std::get_if<FnType>(&ctx[type]);
                if (!signature)
                    return unmatched;
                parameters = signature->parameters;
                tail_mode = signature->tail;
                if (!result)
                    result = signature->result;
            }
            if (tail_mode != parser::ParameterTail::none && pattern.repeats.empty() && pattern.gaps.empty())
                return unmatched;
            const auto count = pattern.fields.size();
            std::optional<CompentRef> result_pattern;
            if (pattern.parts.size() > count) {
                if (!result)
                    return unmatched;
                result_pattern = pattern.parts.back();
                pattern.parts.pop_back();
            }
            if (pattern.repeats.empty() && pattern.gaps.empty() && parameters.size() == count)
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& name = pattern.fields[i];
                    if (name.name.empty() || name.name == "_" || i >= labels.size() || labels[i] != name.name)
                        continue;
                    auto declaration = i < declarations.size() ? declarations[i] : std::nullopt;
                    record(name.span, parameters[i], OccurrenceRole::reference, declaration);
                }
            auto params = match_parts(parameters.size(), [&](std::size_t i) {
                return EntRef{parameters[i], span};
            }, {}, &labels);
            if (!params || !params->possible || !result_pattern)
                return params;
            auto local = extend(captures, *params);
            auto tail = match_pattern(*result_pattern, {*result, span}, false, {}, local);
            if (!tail)
                return tail.error();
            auto combined = std::move(params).value();
            merge(combined, std::move(tail).value());
            return combined;
        }
        case PatternOp::nominal: {
            const auto* type = std::get_if<Type>(&ctx[subject.id]);
            if (runtime || !type)
                return unmatched;
            return match_pattern(pattern.parts.front(), {type->underlying, span}, false, {}, captures);
        }
        case PatternOp::sum: {
            const auto* sum = std::get_if<Sum>(&ctx[subject.id]);
            if (runtime || !sum || (!pattern.unordered && sum->variants.size() != pattern.parts.size()))
                return unmatched;
            const auto variants = sum->variants;
            pattern.unordered = true;
            return match_parts(variants.size(), [&](std::size_t i) {
                return EntRef{std::get<EnumVariant>(ctx[variants[i]]).payload, span};
            });
        }
        case PatternOp::concept_structure: {
            const auto* predicate = std::get_if<Concept>(&ctx[subject.id]);
            if (runtime || !predicate)
                return unmatched;
            const auto& definition = std::get<parser::Concept>(parsent[predicate->definition].as);
            const auto count = pattern.relations.size();
            if (definition.requirements.size() < count ||
                (pattern.gaps.empty() && definition.requirements.size() != count))
                return unmatched;
            semantic::Scope env{nullptr, predicate->captures};
            PatternMatch matched;
            std::size_t part_index = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& requirement = definition.requirements[i];
                if (requirement.exact != pattern.relations[i])
                    return unmatched;
                for (auto ref : {requirement.subject, requirement.constraint}) {
                    auto part = pattern.parts[part_index++];
                    if (std::get<Pattern>(ctx[part]).op == PatternOp::any)
                        continue;
                    auto value = elaborate_compent(ref, env, Access::raw);
                    if (!value) {
                        if (value.error().code == DiagId::unknown_name ||
                            value.error().code == DiagId::unknown_member)
                            return unmatched;
                        return value.error();
                    }
                    auto available = extend(captures, matched);
                    auto next = match_pattern(part, {*value, parsent[ref].span}, false, {}, available);
                    if (!next || !next->possible)
                        return next;
                    merge(matched, std::move(next).value());
                }
            }
            return matched;
        }
        case PatternOp::expr_operation: {
            if (runtime || ctx.is_literal(subject.id))
                return unmatched;
            if (pattern.operation == "(" || pattern.operation == "arguments") {
                const auto* expr = std::get_if<Expr>(&ctx[subject.id]);
                const auto* call = expr ? std::get_if<FnCall>(&expr->as) : nullptr;
                if (!call)
                    return unmatched;
                if (pattern.operation == "arguments") {
                    const auto arguments = call->arguments;
                    return match_parts(arguments.size(), [&](std::size_t i) { return arguments[i]; });
                }
                auto callee = match_pattern(pattern.parts[0], call->callee, false, {}, captures);
                if (!callee || !callee->possible)
                    return callee;
                auto available = extend(captures, *callee);
                auto arguments = match_pattern(pattern.parts[1], subject, false, {}, available);
                if (!arguments)
                    return arguments.error();
                auto result = std::move(callee).value();
                merge(result, std::move(arguments).value());
                return result;
            }
            const auto operands = [&]() -> std::optional<std::pair<EntRef, EntRef>> {
                const auto& value = ctx[subject.id];
                if (pattern.operation == ".") {
                    if (const auto* field = std::get_if<FieldPlace>(&value))
                        return std::pair{EntRef{field->base, span}, EntRef{field->field, span}};
                    if (const auto* member = std::get_if<UnionMember>(&value))
                        return std::pair{member->base, EntRef{member->member, span}};
                }
                if (pattern.operation == "[")
                    if (const auto* index = std::get_if<ArrayIndex>(&value))
                        return std::pair{index->base, index->index};
                const auto* expr = std::get_if<Expr>(&value);
                if (!expr)
                    return std::nullopt;
                if (pattern.operation == "=") {
                    if (const auto* block = std::get_if<AssignmentExpr>(&expr->as); block && block->program.tail) {
                        const auto* tail = std::get_if<Expr>(&ctx[block->program.tail->id]);
                        if (tail)
                            expr = tail;
                    }
                    if (const auto* assign = std::get_if<Assign>(&expr->as))
                        return std::pair{assign->target, assign->source};
                }
                if (const auto* binary = std::get_if<BinaryExpr>(&expr->as))
                    if (binary_op(pattern.operation) == binary->op)
                        return std::pair{binary->lhs, binary->rhs};
                if (const auto* comparison = std::get_if<Comparison>(&expr->as)) {
                    constexpr std::pair<std::string_view, Relation> relations[] = {
                        {"==", Relation::equal}, {"!=", Relation::unequal}, {"<", Relation::less},
                        {">", Relation::greater}, {"<=", Relation::less_equal}, {">=", Relation::greater_equal},
                    };
                    if (comparison->boolean_xor ? pattern.operation == "xor" :
                        std::ranges::any_of(relations, [&](const auto& relation) {
                            return relation.first == pattern.operation && relation.second == comparison->relation;
                        }))
                        return std::pair{comparison->lhs, comparison->rhs};
                }
                if (const auto* logical = std::get_if<Conditional>(&expr->as))
                    if (logical->operation != LogicalOperator::none &&
                        logical->operation == logical_operator(pattern.operation)) {
                        const bool conjunction = logical->operation == LogicalOperator::short_and ||
                            logical->operation == LogicalOperator::bit_and;
                        return std::pair{logical->condition,
                                         conjunction ? logical->consequent : logical->alternative};
                    }
                return std::nullopt;
            }();
            if (!operands)
                return unmatched;
            return match_parts(2, [&](std::size_t i) { return i ? operands->second : operands->first; });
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
                return match_pattern(pattern.parts.front(), *init->payload, runtime, {}, captures);
            }
            if (!runtime || type != variant.owner)
                return unmatched;
            PatternMatch result;
            if (!assumed_variant)
                result.condition = variant_test(subject, variant);
            if (!pattern.parts.empty()) {
                auto next = match_pattern(pattern.parts.front(), variant_payload(subject, variant), true, {}, captures);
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
            if (ctx.place_of(subject->id) || ctx.type_of_value(subject->id) != *right)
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
            const auto type = *ctx.type_of_value(value.id);
            if (type == Compctx::unit) {
                target = stage_value(value, *program).id;
            } else {
                target = ctx.add(Region{type, mut ? RegionAccess::writable : RegionAccess::immutable, value});
                owned.insert(target);
                declare_region(*program, {target, capture.name.span}, value);
            }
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
        SemTree staging{};
        auto saved = stage_pattern_subject(*subject, *ctx.type_of_value(subject->id), staging);
        auto result = match_pattern(*pattern, saved, true);
        if (!result)
            return result.error();
        if (!result->possible || result->condition)
            return Diag{DiagId::invalid_operation, span, "let pattern must match every value of the type"};
        program->statements.insert(program->statements.end(), staging.statements.begin(), staging.statements.end());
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
