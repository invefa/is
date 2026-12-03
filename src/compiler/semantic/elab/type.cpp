#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <algorithm>
#include <limits>
#include <ranges>

namespace islang {

Result<CompentRef> Elaborator::elaborate_array(const parser::Subscript& form,
                                               const semantic::Scope& env) {
    std::vector<parser::ParsentRef> indices{form.index};
    auto root = form.base;
    while (auto inner = std::get_if<parser::Subscript>(&parsent[root].as)) {
        indices.push_back(inner->index);
        root = inner->base;
    }
    auto base = use(root, env);
    if (!base)
        return base.error();
    auto candidate = base->id;
    if (auto proto = std::get_if<FnProto>(&ctx[candidate]))
        candidate = proto->signature;
    if (ctx.is_type(candidate)) {
        std::vector<std::int64_t> bounds;
        for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
            auto extent = use(*it, env);
            if (!extent)
                return extent.error();
            auto value = eval_constant(*extent);
            if (!value)
                return value.error();
            auto bound = ctx.integer_value(*value);
            if (!bound || *bound < 0)
                return Diag{DiagId::invalid_operation, extent->span, "expected nonnegative array extent"};
            bounds.push_back(*bound);
        }
        for (auto it = bounds.rbegin(); it != bounds.rend(); ++it)
            candidate = ctx.intern_type(Array{candidate, *it});
        return candidate;
    }

    auto current = *base;
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        auto type = ctx.type_of_value(current.id);
        auto array = type ? std::get_if<Array>(&ctx[*type]) : nullptr;
        auto slice = type ? std::get_if<Slice>(&ctx[*type]) : nullptr;
        if (!array && !slice)
            return Diag{DiagId::invalid_operation, current.span, "subscript requires a type or array value"};
        const auto element = array ? array->element : slice->element;
        auto index = runtime_value(*it, env);
        if (!index)
            return index.error();
        if (!is_integer(ctx.value_type(index->id)))
            return Diag{DiagId::invalid_operation, index->span, "array index requires an integer"};
        current.id = ctx.add(ArrayIndex{element, current, *index});
        current.span.end = std::max(current.span.end, index->span.end);
    }
    return current.id;
}

Result<CompentRef> Elaborator::elaborate_array_init(const parser::ArrayInit& form,
    const semantic::Scope& env, Span span, std::optional<CompentRef> expected) {
    std::optional<CompentRef> element;
    if (expected) {
        auto array = std::get_if<Array>(&ctx[*expected]);
        if (!array)
            return Diag{DiagId::invalid_initializer, span, "array initializer requires an array type"};
        if (static_cast<std::uint64_t>(array->extent) != form.elements.size())
            return Diag{DiagId::invalid_initializer, span, "array initializer length mismatch"};
        element = array->element;
    }
    if (!element && form.elements.empty())
        return Diag{DiagId::expected_type, span, "empty array initializer requires an array type"};

    std::vector<EntRef> values;
    values.reserve(form.elements.size());
    for (auto ref : form.elements) {
        auto value = runtime_value(ref, env, element);
        if (!value)
            return value.error();
        auto type = ctx.type_of_value(value->id);
        if (!type || !is_stored_value(ctx.value_type_of(*type)) || (element && element != type))
            return Diag{DiagId::invalid_initializer, value->span, "array element type mismatch"};
        element = *type;
        values.push_back(*value);
    }
    if (!is_stored_value(ctx.value_type_of(*element)))
        return Diag{DiagId::invalid_initializer, span, "array element type has no runtime storage"};
    auto type = ctx.intern_type(Array{*element, static_cast<std::int64_t>(values.size())});
    return ctx.add(ArrayInit{type, std::move(values)});
}

EntRef Elaborator::stage_value(EntRef value, SemTree& program) {
    auto type = ctx.type_of_value(value.id);
    if (!type || ctx.is_literal(value.id) || *type == Compctx::never_type)
        return value;
    value = as_value(value);
    if (*type == Compctx::unit) {
        program.statements.emplace_back(DoStmt{value});
        return {Compctx::unit, value.span};
    }
    auto stored = ctx.add(Region{*type, RegionAccess::immutable, value});
    declare_region(program, {stored, value.span}, value);
    return as_value({stored, value.span});
}

EntRef Elaborator::stage_pattern_subject(EntRef value, CompentRef type, SemTree& program) {
    if (type == Compctx::unit)
        return stage_value(value, program);

    // Check exhaustiveness against the whole type, even for a literal subject.
    auto temporary = ctx.add(Region{type, RegionAccess::immutable, value});
    owned.insert(temporary);
    program.statements.emplace_back(Declare{{temporary, value.span}, value});
    return as_value({temporary, value.span});
}

void Elaborator::record_list_expansion(Span span, std::size_t count, const Bindings& members,
                                       std::optional<CompentRef> runtime_type) {
    if (!trace)
        return;
    const auto key = std::pair{span.begin, span.end};
    trace->boundary_expansions.insert(key);
    SemanticTrace::ListExpansion expansion{runtime_type, std::vector<std::string>(count)};
    for (const auto& member : members)
        if (auto index = ctx.integer_value(member.target);
            index && *index >= 0 && static_cast<std::size_t>(*index) < count)
            expansion.names[static_cast<std::size_t>(*index)] = member.name;
    auto [site, inserted] = trace->list_expansions.try_emplace(key, expansion);
    if (!inserted && site->second != expansion)
        site->second.reset();
}

Result<std::optional<Elaborator::TupleExpansion>> Elaborator::expand_tuple(
    parser::ParsentRef ref, const semantic::Scope& env, SemTree& program, bool allow_type) {
    const auto* spread = std::get_if<parser::Solve>(&parsent[ref].as);
    if (!spread)
        return std::optional<TupleExpansion>{};
    auto operand = elaborate_compent(spread->operand, env, Access::raw);
    if (!operand)
        return operand.error();
    auto type = ctx.type_of_value(*operand);
    const auto span = parsent[ref].span;
    auto expanded = [&](TupleExpansion value, std::optional<CompentRef> stored_type)
        -> std::optional<TupleExpansion> {
        record_list_expansion(span, value.parts.size(), value.members, stored_type);
        return std::move(value);
    };
    if (*operand == Compctx::unit || type == Compctx::unit) {
        stage_value({*operand, span}, program);
        return expanded({}, *operand == Compctx::unit ? std::nullopt : type);
    }
    const bool type_operand = allow_type && std::holds_alternative<Tuple>(ctx[*operand]);
    if (type_operand)
        type = *operand;
    if (!type)
        return std::optional<TupleExpansion>{};
    const auto* tuple = std::get_if<Tuple>(&ctx[*type]);
    if (!tuple)
        return std::optional<TupleExpansion>{};
    const auto shape = *tuple;
    TupleExpansion expansion{{}, shape.members};
    if (type_operand) {
        for (auto part : shape.parts)
            expansion.parts.push_back({part, span});
        return expanded(std::move(expansion), {});
    }
    if (const auto* init = std::get_if<TupleInit>(&ctx[*operand])) {
        expansion.parts = init->parts;
        return expanded(std::move(expansion), type);
    }
    auto saved = stage_value({*operand, span}, program);
    for (std::size_t i = 0; i < shape.parts.size(); ++i) {
        auto index = ctx.intern_literal(Number{ValueType::i32, i});
        auto part = ctx.add(ArrayIndex{shape.parts[i], saved, {index, span}});
        expansion.parts.push_back({part, span});
    }
    return expanded(std::move(expansion), type);
}

Result<CompentRef> Elaborator::elaborate_tuple(const parser::Tuple& form,
    const semantic::Scope& env, std::optional<CompentRef> expected) {
    if (form.pack) {
        Pack pack;
        for (const auto& part : form.parts) {
            if (const auto* spread = std::get_if<parser::Solve>(&parsent[part.operand].as)) {
                auto operand = elaborate_compent(spread->operand, env, Access::raw);
                if (!operand)
                    return operand.error();
                if (const auto* inner = std::get_if<Pack>(&ctx[*operand])) {
                    if (part.name)
                        return Diag{DiagId::invalid_operation, part.name->span, "pack expansion cannot itself have a name"};
                    record_list_expansion(parsent[part.operand].span, inner->parts.size(), inner->members);
                    const auto expansion = *inner;
                    const auto start = pack.parts.size();
                    pack.parts.insert(pack.parts.end(), expansion.parts.begin(), expansion.parts.end());
                    for (const auto& member : expansion.members) {
                        if (find_binding(pack.members, member.name))
                            return Diag{DiagId::duplicate_binding, parsent[part.operand].span,
                                        "duplicate pack member '" + member.name + "' after expansion"};
                        const auto position = ctx.intern_literal(Number{ValueType::i32,
                            start + static_cast<std::size_t>(*ctx.integer_value(member.target))});
                        pack.members.emplace_back(member.name, position, member.declaration);
                    }
                    continue;
                }
            }
            auto value = use(part.operand, env);
            if (!value)
                return value.error();
            if (part.name) {
                if (pack.parts.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
                    return Diag{DiagId::invalid_operation, part.name->span, "pack position exceeds i32 range"};
                if (find_binding(pack.members, part.name->text))
                    return Diag{DiagId::duplicate_binding, part.name->span, "duplicate pack member"};
                auto position = ctx.intern_literal(Number{ValueType::i32, pack.parts.size()});
                pack.members.emplace_back(part.name->text, position, part.name->span);
                record(part.name->span, position, OccurrenceRole::member);
            }
            pack.parts.push_back(value->id);
        }
        return ctx.intern_type(std::move(pack));
    }
    std::optional<Tuple> shape;
    if (expected) {
        if (auto expected_tuple = std::get_if<Tuple>(&ctx[*expected]))
            shape = *expected_tuple;
    }
    SemTree program;
    std::vector<EntRef> parts;
    std::vector<std::optional<parser::Name>> names;
    bool values = shape.has_value();
    auto append = [&](EntRef value, const std::optional<parser::Name>& name) {
        values |= !ctx.is_type(value.id) && !std::holds_alternative<FnProto>(ctx[value.id]);
        parts.push_back(program.statements.empty() ? value : stage_value(value, program));
        names.push_back(name);
    };
    for (const auto& entry : form.parts) {
        auto ref = entry.operand;
        SemTree preparation;
        auto expanded = expand_tuple(ref, env, preparation, !shape);
        if (!expanded)
            return expanded.error();
        if (*expanded) {
            if (!preparation.statements.empty()) {
                if (program.statements.empty())
                    for (auto& part : parts)
                        part = stage_value(part, program);
                program.statements.insert(program.statements.end(),
                    preparation.statements.begin(), preparation.statements.end());
            }
            if (entry.name)
                return Diag{DiagId::invalid_initializer, entry.name->span, "tuple expansion cannot itself have a name"};
            for (std::size_t i = 0; i < (**expanded).parts.size(); ++i) {
                std::optional<parser::Name> name;
                for (const auto& member : (**expanded).members)
                    if (ctx.integer_value(member.target) == static_cast<std::int64_t>(i)) {
                        name = parser::Name{member.name, member.declaration.value_or(parsent[ref].span)};
                        break;
                    }
                append((**expanded).parts[i], name);
            }
            continue;
        }
        const auto index = parts.size();
        auto part = shape && index < shape->parts.size()
            ? runtime_value(ref, env, shape->parts[index]) : use(ref, env);
        if (!part)
            return part.error();
        append(*part, entry.name);
    }
    if (shape && shape->parts.size() != parts.size())
        return Diag{DiagId::invalid_initializer, parts.empty() ? Span{} : parts.front().span,
                    "tuple initializer length mismatch"};
    if (parts.empty()) {
        if (program.statements.empty())
            return Compctx::unit;
        program.result = Compctx::unit;
        return ctx.add(Scope{std::move(program)});
    }
    Tuple type;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        auto& part = parts[i];
        if (values) {
            auto component = ctx.type_of_value(part.id);
            if (!component) {
                auto error = Diag{DiagId::invalid_initializer, part.span,
                    "tuple value requires a value here, found " + ctx.describe_compent(part.id)};
                if (!shape && (ctx.is_type(part.id) || std::holds_alternative<FnProto>(ctx[part.id]))) {
                    for (const auto& other : parts) {
                        if (!ctx.is_type(other.id) && !std::holds_alternative<FnProto>(ctx[other.id])) {
                            error.notes.push_back({other.span,
                                "this component makes the tuple a value; use types for all components to describe a tuple type"});
                            break;
                        }
                    }
                }
                return error;
            }
            if (shape && shape->parts[i] != *component)
                return type_mismatch(part.span, "tuple component type mismatch", shape->parts[i],
                                     *component, DiagId::invalid_initializer);
            if (*component != Compctx::unit && !is_stored_value(ctx.value_type(part.id)))
                return Diag{DiagId::invalid_initializer, part.span,
                            "tuple component has no runtime storage: " + ctx.describe_type(*component)};
            type.parts.push_back(*component);
            part = as_value(part);
        } else {
            auto proto = std::get_if<FnProto>(&ctx[part.id]);
            type.parts.push_back(proto ? proto->signature : part.id);
        }

        if (const auto& name = names[i]) {
            if (lookup(type.members, name->text))
                return Diag{DiagId::duplicate_binding, name->span, "duplicate tuple member"};
            if (i > std::numeric_limits<std::int32_t>::max())
                return Diag{DiagId::invalid_operation, name->span, "tuple position exceeds i32 range"};
            auto position = ctx.intern_literal(Number{ValueType::i32, i});
            if (shape && lookup(shape->members, name->text) != position)
                return Diag{DiagId::invalid_initializer, name->span, "tuple member does not match its type"};
            type.members.emplace_back(name->text, position, name->span);
            record(name->span, position, OccurrenceRole::member);
        }
    }

    auto tuple = shape ? *expected : ctx.intern_type(std::move(type));
    if (!values)
        return tuple;
    auto value = ctx.add(TupleInit{tuple, std::move(parts)});
    if (program.statements.empty())
        return value;
    program.tail = EntRef{value, {}};
    program.result = tuple;
    return ctx.add(Scope{std::move(program)});
}

Result<CompentRef> Elaborator::elaborate_enum(const parser::Enum&    form,
                                              const semantic::Scope& env, Span span) {
    semantic::Scope local{&env};
    const auto first_occurrence = trace ? trace->occurrences.size() : 0;
    std::vector<CompentRef> regions;
    for (const auto& statement : form.body.statements) {
        const auto* decl = std::get_if<parser::Declaration>(&statement);
        if (!decl || !decl->label)
            return Diag{DiagId::invalid_operation, span, "enum requires named variant region declarations"};
        const auto& name = *decl->label;
        if (lookup(local.bindings, name.text))
            return Diag{DiagId::duplicate_binding, name.span, "duplicate enum variant '" + name.text + "'"};

        bool constructed = false;
        auto target = elaborate_compent(decl->target, local, Access::normal, &constructed);
        if (!target)
            return target.error();
        const auto* region = std::get_if<Region>(&ctx[*target]);
        if (!region || decl->is_static || region->is_static || region->initial)
            return Diag{DiagId::invalid_initializer, name.span,
                        "enum variant requires an uninitialized, non-static region"};
        if (std::ranges::find(regions, *target) == regions.end()) {
            if (!constructed)
                return Diag{DiagId::invalid_initializer, name.span, "enum variant must belong to this enum"};
            ctx.inherit_region_access(*target);
            regions.push_back(*target);
        }
        if (auto status = check_constraint(decl->constraint, *target, local); !status)
            return status.error();
        local.bindings.emplace_back(name.text, *target, name.span);
    }
    auto result = ctx.intern_enum(regions, local.bindings);
    if (trace) {
        const auto& enumeration = std::get<Enum>(ctx[result]);
        for (auto i = first_occurrence; i < trace->occurrences.size(); ++i) {
            auto& occurrence = trace->occurrences[i];
            if (occurrence.role != OccurrenceRole::reference)
                continue;
            auto region = std::ranges::find(regions, occurrence.compent);
            if (region != regions.end())
                occurrence.compent = enumeration.variants[region - regions.begin()].target;
        }
        for (const auto& member : local.bindings)
            record(*member.declaration, *lookup(enumeration.members, member.name), OccurrenceRole::member);
    }
    return result;
}

Result<std::vector<CompentRef>>
Elaborator::elaborate_regions(const parser::Scope& block, semantic::Scope& local, Span span,
                              std::vector<CompentRef>* static_regions) {
    const bool union_type = static_regions == nullptr;
    auto       invalid    = [union_type](Span where) {
        return Diag{DiagId::invalid_operation, where,
                    union_type ? "unsupported union construction statement"
                                        : "unsupported struct construction statement"};
    };
    std::vector<CompentRef> regions;
    std::set<std::string> explicit_names;
    std::set<std::string> expanded_names;
    for (const auto& item : block.statements)
        if (auto decl = std::get_if<parser::Declaration>(&item); decl && decl->label)
            explicit_names.insert(decl->label->text);
    for (const auto& item : block.statements) {
        if (auto include = std::get_if<parser::Import>(&item)) {
            if (auto status = import(*include, local); !status)
                return status.error();
            continue;
        }

        auto decl = std::get_if<parser::Declaration>(&item);
        if (!decl)
            return invalid(span);
        if (decl->is_static && union_type)
            return invalid(parsent[decl->target].span);
        auto effect = declaration(*decl, local, Admission::constructed_here);
        if (!effect)
            return effect.error();
        if (!*effect)
            continue;

        auto id      = (**effect).id;
        auto initial = std::get<Region>(ctx[id]).initial;
        if (initial) {
            if (union_type)
                return Diag{DiagId::invalid_initializer, initial->span,
                            "union region initializers require a selected member"};
            const auto value_type = ctx.value_type(initial->id);
            if (!is_stored_value(value_type) || (decl->is_static && !is_scalar(value_type)))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "unsupported constant field initializer"};
            auto value = eval_constant(*initial);
            if (!value)
                return value.error();
            ctx.set_region_initial(id, EntRef{*value, initial->span});
        }
        if (decl->is_static) {
            if (!initial)
                return Diag{DiagId::invalid_initializer, parsent[decl->target].span,
                            "static region requires a scalar constant initializer"};
            ctx.set_static(id);
            static_regions->push_back(id);
        } else {
            ctx.inherit_region_access(id);
            regions.push_back(id);
        }
        if (decl->expand_members) {
            const auto location = decl->label->span;
            const auto type = ctx.region_of(id)->type;
            const auto* structure = std::get_if<Struct>(&ctx[type]);
            if (union_type || !structure)
                return Diag{DiagId::invalid_operation, location, "member expansion requires a struct field of struct type"};
            const auto fields = structure->fields;
            const auto members = structure->members;
            std::vector<std::pair<std::string, bool>> expansion;
            for (const auto& member : members) {
                if (explicit_names.contains(member.name) || lookup(local.bindings, member.name))
                    continue;
                std::vector<CompentRef> path;
                auto base = member.target;
                while (const auto* place = std::get_if<FieldPlace>(&ctx[base])) {
                    path.push_back(place->field);
                    base = place->base;
                }
                const bool relative = std::ranges::find(fields, base) != fields.end();
                auto target = member.target;
                if (relative) {
                    target = ctx.field_place(id, base);
                    for (auto field : std::views::reverse(path))
                        target = ctx.field_place(target, field);
                }
                local.bindings.emplace_back(member.name, target, member.declaration);
                expanded_names.insert(member.name);
                expansion.emplace_back(member.name, relative);
            }
            const auto& syntax = parsent[*std::get<parser::Let>(parsent[decl->target].as).type].as;
            if (trace && form_definitions.empty() &&
                (std::holds_alternative<parser::Name>(syntax) ||
                 std::holds_alternative<parser::Path>(syntax)))
                trace->member_expansions.insert_or_assign(location.begin, std::move(expansion));
        }
    }
    std::stable_partition(local.bindings.begin(), local.bindings.end(), [&](const Binding& binding) {
        return !expanded_names.contains(binding.name);
    });
    if (block.tail)
        return invalid(parsent[*block.tail].span);
    return regions;
}

} // namespace islang
