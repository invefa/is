#include "elaborator.hpp"
#include <algorithm>
#include <functional>

namespace islang {
Elaborator::PattNames Elaborator::guaranteed_patt_names(CompentRef ref, bool repeated) const {
    const auto& pattern = std::get<Patt>(ctx[ref]);
    PattNames names;
    if (pattern.capture)
        names.emplace(pattern.capture->text, pattern.capture->span);
    if (pattern.rest_capture)
        names.emplace(pattern.rest_capture->text, pattern.rest_capture->span);
    for (std::size_t i = 0; i < pattern.parts.size(); ++i) {
        const bool packed = repeated || std::ranges::binary_search(pattern.repeats, i);
        if (pattern.optional_initial && i == 1 && !packed)
            continue;
        auto child = guaranteed_patt_names(pattern.parts[i], packed);
        if (pattern.op == PattOp::either && !repeated && i != 0)
            std::erase_if(names, [&](const auto& entry) { return !child.contains(entry.first); });
        else
            names.merge(child);
        if (i < pattern.tuple_indices.size() && pattern.tuple_indices[i]) {
            auto selector = guaranteed_patt_names(*pattern.tuple_indices[i], packed);
            names.merge(selector);
        }
    }
    return names;
}

Result<CompentRef> Elaborator::elaborate_patt(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                              std::optional<CompentRef> enumeration, PattDomain domain) {
    PattNames names;
    return elaborate_patt(ref, env, enumeration, names, domain);
}

Result<CompentRef> Elaborator::elaborate_patt(parser::ParsentRef ref, const semantic::LexicalScope& env,
                                                 std::optional<CompentRef> enumeration,
                                                 PattNames& names, PattDomain domain, bool sum_structure) {
    const auto& node = parsent[ref];
    if (auto group = std::get_if<parser::Group>(&node.as))
        return elaborate_patt(*group->inner, env, enumeration, names, domain, sum_structure);
    const auto& syntax = std::get<parser::PattTerm>(node.as);
    using Syntax = parser::PattSyntax;
    const auto kind = sum_structure && syntax.kind == Syntax::either ? Syntax::sum : syntax.kind;
    if (trace && kind == Syntax::sum)
        trace->sum_patterns.insert(ref);
    if (kind == Syntax::either && syntax.unordered)
        return Diag{DiagId::invalid_operation, node.span,
                    "sum alternative rest requires ': type' on the whole pattern"};
    bool sum_child = false;
    Patt pattern{PattOp::any};
    pattern.gaps = syntax.gaps;
    if (syntax.rest_capture && syntax.rest_capture->text != "_") {
        if (syntax.gaps.size() != 1 || !syntax.repeats.empty())
            return Diag{DiagId::invalid_operation, node.span,
                        "rest capture requires a uniquely positioned gap"};
        pattern.rest_capture = syntax.rest_capture;
        pattern.capture_source = source;
    }
    pattern.capture_exported = syntax.capture_exported;
    pattern.unordered = syntax.unordered;
    pattern.operation = syntax.operation;
    pattern.writable = syntax.writable;
    pattern.optional_access = syntax.optional_access;
    pattern.optional_initial = syntax.optional_initial;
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
    switch (kind) {
        case Syntax::any: break;
        case Syntax::typed_value: {
            auto is_wildcard = [&](parser::ParsentRef ref) {
                const auto* name = std::get_if<parser::Name>(&parsent[ref].as);
                return name && !name->builtin && name->text == "_";
            };
            pattern.op = PattOp::typed_value;
            if (is_wildcard(*syntax.operand))
                break;
            auto type_ref = *syntax.operand;
            if (const auto* array = std::get_if<parser::Subscript>(&parsent[type_ref].as);
                array && is_wildcard(array->index)) {
                pattern.op = PattOp::array_value;
                type_ref = array->base;
            }
            auto type = elaborate_compent(type_ref, env);
            if (!type)
                return type.error();
            if (!ctx.is_type(*type))
                return Diag{DiagId::expected_type, parsent[type_ref].span,
                            "expected a type in the value pattern head"};
            pattern.operand = *type;
            enumeration = has_type<Enum>(ctx[*type]) ? std::optional{*type} : std::nullopt;
            break;
        }
        case Syntax::place: pattern.op = PattOp::place; break;
        case Syntax::span: {
            auto scalar = [&](parser::ParsentRef ref) -> Result<Number> {
                auto value = runtime_value(ref, env);
                if (!value)
                    return value.error();
                auto folded = eval_constant(*value);
                if (!folded)
                    return folded.error();
                if (const auto* literal = std::get_if<Literal>(&ctx[*folded]))
                    if (const auto* number = std::get_if<Number>(&literal->value))
                        return *number;
                return Diag{DiagId::invalid_operation, value->span,
                            "span bounds and step must be constant integers or characters"};
            };
            auto first = scalar(syntax.parts[0]);
            if (!first)
                return first.error();
            auto last = scalar(syntax.parts[1]);
            if (!last)
                return last.error();
            const bool ascii = first->type == ValueType::character && last->type == ValueType::character &&
                               first->bits <= 0x7f && last->bits <= 0x7f;
            if (!ascii && !(is_integer(first->type) && is_integer(last->type)))
                return Diag{DiagId::invalid_operation, node.span,
                            "span bounds must both be integers or both be ASCII characters"};
            std::uint64_t stride = 1;
            bool descending = false;
            if (syntax.parts.size() == 3) {
                auto step = scalar(syntax.parts[2]);
                if (!step)
                    return step.error();
                if (!is_integer(step->type) || step->bits == 0)
                    return Diag{DiagId::invalid_operation, parsent[syntax.parts[2]].span,
                                "span step must be a nonzero integer"};
                auto signed_step = integer_value(*step);
                descending = signed_step && *signed_step < 0;
                stride = descending ? 0 - step->bits : step->bits;
            }
            pattern.op = PattOp::span;
            pattern.span = SpanPattern{*first, *last, stride, descending, syntax.operation == "..="};
            return ctx.add(std::move(pattern));
        }
        case Syntax::category: {
            const auto category = std::get<parser::KindKeyword>(parsent[*syntax.operand].as).kind;
            auto mask = aggregate_shape(category);
            if (category == Kind::region)
                mask = region_shape();
            return ctx.add(Patt{.op = PattOp::shape, .shapes = mask, .category = category});
        }
        case Syntax::exact:
        case Syntax::variant: {
            if (kind == Syntax::exact && capture_reference(*syntax.operand)) {
                pattern.op = PattOp::reference;
                break;
            }
            auto value = [&]() -> Result<CompentRef> {
                if (enumeration) {
                    const auto* name = std::get_if<parser::Name>(&parsent[*syntax.operand].as);
                    if (name && !name->builtin)
                        if (auto member = lookup_member(*enumeration, name->text, name->span)) {
                            record(name->span, member->target, OccurrenceRole::reference,
                                   member->declaration);
                            return member->target;
                        }
                }
                return elaborate_compent(*syntax.operand, env);
            }();
            if (!value)
                return value.error();
            if (kind == Syntax::exact && std::holds_alternative<Patt>(ctx[*value]) &&
                !std::holds_alternative<parser::KindKeyword>(parsent[*syntax.operand].as)) {
                auto guaranteed = guaranteed_patt_names(*value);
                names.merge(guaranteed);
                return *value;
            }
            auto variant = std::get_if<EnumVariant>(&ctx[*value]);
            if (kind == Syntax::variant && ctx.is_type(*value)) {
                if (*value == Compctx::unit && !syntax.parts.empty())
                    return Diag{DiagId::invalid_operation, node.span, "unit alternative has no payload"};
                pattern.op = PattOp::sum_variant;
                pattern.operand = *value;
                break;
            }
            if (kind == Syntax::variant && !variant)
                return Diag{DiagId::invalid_operation, node.span,
                            "expected an enum variant or sum alternative type"};
            if (variant && enumeration && variant->owner != *enumeration)
                return Diag{DiagId::invalid_operation, node.span, "pattern belongs to a different enum"};
            if (variant && variant->payload == Compctx::unit && !syntax.parts.empty())
                return Diag{DiagId::invalid_operation, node.span, "variant has no payload"};
            pattern.op = variant ? PattOp::variant : PattOp::exact;
            pattern.operand = *value;
            break;
        }
        case Syntax::constraint: {
            pattern.op = PattOp::constraint;
            if (!capture_reference(*syntax.operand)) {
                auto constraint = elaborate_constraint(*syntax.operand, env);
                if (!constraint)
                    return constraint.error();
                pattern.operand = *constraint;
                auto subject = syntax.parts.front();
                while (const auto* group = std::get_if<parser::Group>(&parsent[subject].as))
                    subject = *group->inner;
                const auto* term = std::get_if<parser::PattTerm>(&parsent[subject].as);
                if (term && constraint_kind(*constraint, ctx) == Kind::type)
                    sum_child = term->kind == Syntax::either;
            }
            break;
        }
        case Syntax::capture:
            if (syntax.legacy_capture && warnings && warned_legacy_captures.insert(ref).second)
                warnings->push_back({DiagId::invalid_operation, syntax.name->span,
                    "bare variant payload capture is deprecated; write 'as " + syntax.name->text + "'",
                    Severity::warning});
            pattern.op = PattOp::capture;
            if (syntax.name->text != "_") {
                pattern.capture = syntax.name;
                pattern.capture_source = source;
            }
            break;
        case Syntax::either: pattern.op = PattOp::either; break;
        case Syntax::pattern_structure: pattern.op = PattOp::pattern_structure; break;
        case Syntax::pack:
        case Syntax::tuple:
            pattern.op = kind == Syntax::pack ? PattOp::pack :
                domain == PattDomain::entity ? PattOp::tuple_type : PattOp::tuple;
            for (const auto& selector : syntax.tuple_selectors)
                pattern.fields.push_back(selector.name
                    ? Patt::Field{selector.name->text, {}, selector.name->span} : Patt::Field{});
            break;
        case Syntax::array:  pattern.op = PattOp::array; break;
        case Syntax::name_binding: pattern.op = PattOp::name_binding; break;
        case Syntax::signature:
            pattern.op = PattOp::signature;
            pattern.signature_kind = syntax.signature_kind;
            for (const auto& field : syntax.fields)
                pattern.fields.push_back({field.text, {}, field.span});
            break;
        case Syntax::nominal: pattern.op = PattOp::nominal; break;
        case Syntax::sum: pattern.op = PattOp::sum; break;
        case Syntax::concept_structure:
            if (!pattern.gaps.empty() && syntax.relations.empty())
                return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(Kind::concept_)});
            pattern.op = PattOp::concept_structure;
            pattern.relations = syntax.relations;
            break;
        case Syntax::construction: {
            if (!syntax.operand) {
                if (pattern.gaps.size() == 1 && syntax.parts.empty())
                    return ctx.add(Patt{.op = PattOp::shape, .shapes = aggregate_shape(Kind::construct)});
                pattern.op = PattOp::construction;
                break;
            }
            auto type = elaborate_compent(*syntax.operand, env);
            if (!type)
                return type.error();
            const auto* structure = type_if<Struct>(&ctx[*type]);
            if (!structure)
                return Diag{DiagId::expected_type, parsent[*syntax.operand].span,
                            "expected a struct type in an initializer pattern"};
            const auto fields = structure->fields;
            pattern.op = PattOp::construction;
            pattern.operand = *type;
            std::set<std::size_t> selected;
            for (auto target : syntax.initialization_targets) {
                const auto& selector = parsent[target];
                auto field = [&]() -> Result<CompentRef> {
                    if (const auto* name = std::get_if<parser::Name>(&selector.as);
                        name && !name->builtin) {
                        if (const auto* member = lookup_member(*type, name->text, name->span)) {
                            record(name->span, member->target, OccurrenceRole::reference, member->declaration);
                            return interpret(member->target, name->span, Access::normal, &env);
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
                return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(Kind::structure)});
            pattern.op = PattOp::structure;
            if (syntax.operand) {
                auto type = elaborate_compent(*syntax.operand, env);
                if (!type)
                    return type.error();
                if (!has_type<Struct>(ctx[*type]))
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
                const auto& fields = type_as<Struct>(ctx[*pattern.operand]).fields;
                const auto* member = lookup_member(*pattern.operand, field.text, field.span);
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
                return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(*syntax.binding_kind)});
            pattern.op = PattOp::bindings;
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
            if (pattern.gaps.size() == 1 && syntax.parts.empty()) {
                pattern.op = PattOp::shape;
                pattern.shapes = scope_shape(kind == Syntax::constscope);
            } else {
                pattern.op = kind == Syntax::constscope ? PattOp::constscope_result : PattOp::scope_body;
            }
            break;
        case Syntax::region:
            if (syntax.parts.empty() && !syntax.writable) {
                pattern.op = PattOp::shape;
                pattern.shapes = region_shape();
            } else {
                pattern.op = PattOp::region;
            }
            break;
        case Syntax::literal:
            pattern.op = PattOp::shape;
            pattern.shapes = literal_shape();
            break;
        case Syntax::pattern:
            pattern.op = PattOp::shape;
            pattern.shapes = aggregate_shape(Kind::pattern);
            break;
        case Syntax::array_type: pattern.op = PattOp::array_type; break;
        case Syntax::slice_type: pattern.op = PattOp::slice_type; break;
        case Syntax::pointer_type: pattern.op = PattOp::pointer_type; break;
        case Syntax::expr: {
            Patt expression{.op = PattOp::expression, .shapes = expr_shape()};
            if (syntax.parts.empty())
                return ctx.add(std::move(expression));
            auto inner = elaborate_patt(syntax.parts.front(), env, {}, names, PattDomain::value);
            if (!inner)
                return inner.error();
            const auto& part = std::get<Patt>(ctx[*inner]);
            if (auto mask = part.category_mask(); mask && (mask & expression.shapes) == mask)
                return *inner;
            expression.parts.push_back(*inner);
            expression.depends_on_capture = part.depends_on_capture;
            return ctx.add(std::move(expression));
        }
        case Syntax::expr_operation: pattern.op = PattOp::expr_operation; break;
    }

    pattern.repeats = syntax.repeats;
    // A later pattern can only refer to captures guaranteed by every alternative.
    const auto prior = kind == Syntax::either ? names : PattNames{};
    for (std::size_t i = 0; i < syntax.parts.size(); ++i) {
        if (pattern.rest_capture && pattern.gaps.front() == i)
            names.try_emplace(pattern.rest_capture->text, pattern.rest_capture->span);
        const bool optional_initializer = pattern.optional_initial && i == 1;
        auto branch_names = optional_initializer ? names : prior;
        auto& captures = kind == Syntax::either || optional_initializer ? branch_names : names;
        if (!syntax.tuple_selectors.empty()) {
            std::optional<CompentRef> index;
            if (auto selector = syntax.tuple_selectors[i].pattern) {
                auto child = elaborate_patt(*selector, env, {}, captures, PattDomain::entity);
                if (!child)
                    return child.error();
                index = *child;
                pattern.depends_on_capture |= std::get<Patt>(ctx[*child]).depends_on_capture;
            }
            pattern.tuple_indices.push_back(index);
        }
        const auto child_domain = kind == Syntax::sum || sum_child || kind == Syntax::signature ||
            kind == Syntax::array_type || kind == Syntax::pointer_type || kind == Syntax::slice_type ||
            kind == Syntax::nominal ? PattDomain::entity :
            kind == Syntax::typed_value ? PattDomain::value : domain;
        auto child = elaborate_patt(syntax.parts[i], env, kind == Syntax::either ||
            kind == Syntax::capture || kind == Syntax::constraint || kind == Syntax::typed_value ? enumeration :
            std::nullopt, captures, child_domain, sum_child);
        if (kind == Syntax::either) {
            if (i == 0)
                names = std::move(branch_names);
            else
                std::erase_if(names, [&](const auto& entry) { return !branch_names.contains(entry.first); });
        }
        if (!child)
            return child.error();
        if (kind == Syntax::structure && !syntax.operand && !syntax.fields[i].text.empty()) {
            const auto& field = std::get<Patt>(ctx[*child]);
            if (field.op == PattOp::exact && field.operand && ctx.is_type(*field.operand))
                child = ctx.add(Patt{.op = PattOp::region, .parts = {*child}, .writable = true});
        }
        if (kind == Syntax::bindings && syntax.binding_constraints[i]) {
            auto constraint = elaborate_constraint(*syntax.binding_constraints[i], env);
            if (!constraint)
                return constraint.error();
            child = ctx.add(Patt{PattOp::constraint, {*child}, *constraint});
        }
        if (std::ranges::binary_search(pattern.repeats, i)) {
            // Repetition exports a pack for every capture, even for an unselected alternative.
            auto repeated = guaranteed_patt_names(*child, true);
            names.merge(repeated);
            if (!pattern.tuple_indices.empty() && pattern.tuple_indices.back()) {
                auto selector = guaranteed_patt_names(*pattern.tuple_indices.back(), true);
                names.merge(selector);
            }
        }
        pattern.parts.push_back(*child);
        pattern.depends_on_capture |= std::get<Patt>(ctx[*child]).depends_on_capture;
    }
    if (sum_child)
        return pattern.parts.front();
    if (pattern.op == PattOp::capture && !pattern.capture)
        return pattern.parts.front();
    if (pattern.capture)
        names.try_emplace(pattern.capture->text, pattern.capture->span);
    if (pattern.rest_capture)
        names.try_emplace(pattern.rest_capture->text, pattern.rest_capture->span);

    const auto any = [&](CompentRef part) { return std::get<Patt>(ctx[part]).op == PattOp::any; };
    if (pattern.op == PattOp::signature) {
        const auto count = pattern.fields.size();
        const auto kind = pattern.signature_kind;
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
        if (any_parameters && any_result) {
            auto shapes = kind ? aggregate_shape(*kind) :
                aggregate_shape(Kind::fntype) | aggregate_shape(Kind::fnproto);
            return ctx.add(Patt{.op = PattOp::signature, .shapes = shapes});
        }
    }
    if (pattern.op == PattOp::name_binding && std::ranges::all_of(pattern.parts, any))
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(Kind::name)});
    if (pattern.op == PattOp::pack && pattern.parts.empty() && !pattern.gaps.empty())
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(Kind::pack)});
    if (pattern.op == PattOp::tuple_type && pattern.parts.empty() && !pattern.gaps.empty())
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, aggregate_shape(Kind::tuple)});
    if (pattern.op == PattOp::nominal && any(pattern.parts.front()))
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, nominal_shape()});
    if (pattern.op == PattOp::pointer_type && !pattern.writable && any(pattern.parts.front()))
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, pointer_shape()});
    if (pattern.op == PattOp::sum && pattern.parts.empty() && pattern.unordered)
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, sum_shape()});
    if ((pattern.op == PattOp::array_type || pattern.op == PattOp::slice_type) &&
        std::ranges::all_of(pattern.parts, any)) {
        const auto mask = pattern.op == PattOp::array_type ? aggregate_shape(Kind::array) : slice_shape();
        return ctx.add(Patt{PattOp::shape, {}, {}, {}, mask});
    }
    if (pattern.op == PattOp::array_type) {
        auto normalize_bound = [&](auto&& self, CompentRef ref) -> CompentRef {
            auto bound = std::get<Patt>(ctx[ref]);
            if (bound.op == PattOp::exact) {
                auto size = ctx.integer_value(*bound.operand);
                if (size && *size >= 0)
                    bound.operand = ctx.intern_literal(Number{ValueType::usize, static_cast<std::uint64_t>(*size)});
                else
                    return ref;
            } else if (bound.op == PattOp::capture || bound.op == PattOp::constraint ||
                       bound.op == PattOp::either) {
                for (auto& child : bound.parts)
                    child = self(self, child);
            } else {
                return ref;
            }
            return ctx.add(std::move(bound));
        };
        pattern.parts[1] = normalize_bound(normalize_bound, pattern.parts[1]);
    }

    if (pattern.op == PattOp::shape && !pattern.parts.empty() &&
        std::get<Patt>(ctx[pattern.parts.front()]).op == PattOp::any)
        pattern.parts.clear();

    if (pattern.op == PattOp::either) {
        std::uint64_t mask = 0;
        bool signatures_only = true;
        for (auto part : pattern.parts) {
            const auto& child = std::get<Patt>(ctx[part]);
            const auto child_mask = child.category_mask();
            if (!child_mask) {
                mask = 0;
                break;
            }
            mask |= child_mask;
            signatures_only &= child.op == PattOp::signature;
        }
        if (mask)
            pattern = Patt{.op = signatures_only ? PattOp::signature : PattOp::shape,
                              .shapes = mask};
    }
    return ctx.add(std::move(pattern));
}

Status Elaborator::validate_patt(CompentRef id, Span span) const {
    using Names = std::set<std::string_view>;
    auto collect = [&](auto&& recurse, CompentRef ref) -> Result<Names> {
        const auto& pattern = std::get<Patt>(ctx[ref]);
        Names names;
        if (pattern.capture)
            names.insert(pattern.capture->text);
        if (pattern.rest_capture)
            names.insert(pattern.rest_capture->text);
        for (std::size_t i = 0; i < pattern.parts.size(); ++i) {
            auto inner = recurse(recurse, pattern.parts[i]);
            if (!inner)
                return inner.error();
            if ((pattern.op == PattOp::scope_body || pattern.op == PattOp::constscope_result) && !inner->empty())
                return Diag{DiagId::invalid_operation, span, "scope patterns cannot capture contents"};
            if (pattern.op == PattOp::either) {
                // Keep the union for collision checks with siblings outside the choice.
                names.insert(inner->begin(), inner->end());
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

Status Elaborator::bind_captures(const std::vector<PattCapture>& captures, semantic::LexicalScope& env,
                                 Span site, SemTree* program, bool mut) {
    const auto direct = [&](const PattCapture& capture) {
        return capture.source == source && site.begin <= capture.name.span.begin &&
               capture.name.span.end <= site.end;
    };
    if (program)
        for (const auto& capture : captures)
            if (capture.exported && !ctx.type_of_value(capture.output().id))
                return Diag{DiagId::expected_type, direct(capture) ? capture.name.span : site,
                            "capture has no value type"};

    for (const auto& capture : captures) {
        if (!capture.exported)
            continue;
        const auto local_capture = direct(capture);
        const auto name_span = local_capture ? capture.name.span : site;
        auto target = capture.output().id;
        if (program) {
            auto value = read_value(capture.output());
            const auto type = *ctx.type_of_value(value.id);
            if (type == Compctx::unit) {
                target = stage_value(value, *program).id;
            } else {
                target = ctx.add(Region{type, mut ? RegionAccess::writable : RegionAccess::immutable, value});
                adopt_region(target);
                declare_region(*program, {target, name_span}, value);
            }
        }
        parser::Declaration decl{capture.name, {}, false, false, {},
                                 program ? std::optional{parser::BindingConstraint{}} : std::nullopt};
        decl.label->span = name_span;
        const auto origin = !local_capture && capture.source == source
            ? std::optional{capture.name.span} : std::nullopt;
        if (auto status = establish_binding(decl, target, env, false, origin, !local_capture); !status)
            return status;
    }
    return std::monostate{};
}

Result<CompentRef> Elaborator::apply_patt(const parser::PattApplication& syntax,
                                        const semantic::LexicalScope& env, bool runtime) {
    const auto span = parsent[syntax.pattern].span;
    auto pattern = elaborate_patt(syntax.pattern, env, {},
                                  runtime ? PattDomain::value : PattDomain::entity);
    if (!pattern)
        return pattern.error();
    if (auto status = validate_patt(*pattern, span); !status)
        return status.error();
    auto subject = runtime ? runtime_value(syntax.subject, env) : resolve_compent(syntax.subject, env);
    if (!subject)
        return subject.error();
    if (const auto matcher = std::get<Patt>(ctx[*pattern]).lexical) {
        if (runtime)
            return Diag{DiagId::invalid_operation, span, "lexical pattern requires a compile-time input"};
        return apply_lexical(*matcher, *subject, env);
    }
    SemTree staging{};
    const auto matched_subject = runtime
        ? stage_pattern_subject(*subject, *ctx.type_of_value(subject->id), staging) : *subject;
    auto result = match_patt(*pattern, matched_subject, runtime);
    if (!result)
        return result.error();
    if (!result->possible || result->condition)
        return Diag{DiagId::invalid_operation, span, runtime
            ? "let pattern must match every value of the type" : "use destructuring pattern did not match"};
    Space bindings;
    bindings.pattern_site = span;
    if (!staging.statements.empty())
        bindings.initialization.emplace_back(std::make_shared<const std::vector<SemNode>>(
            std::move(staging.statements)));
    for (const auto& capture : result->captures) {
        const auto origin = capture.source == source ? std::optional{capture.name.span} : std::nullopt;
        if (origin && (origin->begin < span.begin || span.end < origin->end))
            record(*origin, capture.value.id, OccurrenceRole::member);
        if (!capture.exported)
            continue;
        const auto target = capture.output().id;
        bindings.exports.emplace_back(capture.name.text, target, origin);
        if (std::holds_alternative<Region>(ctx[target]))
            bindings.initialization.emplace_back(EntRef{target, origin.value_or(span)});
    }
    return ctx.add(std::move(bindings));
}
} // namespace islang
