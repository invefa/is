#include "elaborator.hpp"
#include "compiler/semantic/eval/eval.hpp"
#include <algorithm>
#include <limits>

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

Result<CompentRef> Elaborator::elaborate_tuple(const parser::Tuple& form,
    const semantic::Scope& env, std::optional<CompentRef> expected) {
    std::optional<Tuple> shape;
    if (expected) {
        if (auto expected_tuple = std::get_if<Tuple>(&ctx[*expected]))
            shape = *expected_tuple;
    }
    if (shape && shape->parts.size() != form.parts.size())
        return Diag{DiagId::invalid_initializer, parsent[form.parts.front().operand].span,
                    "tuple initializer length mismatch"};

    std::vector<EntRef> parts;
    bool values = shape.has_value();
    for (std::size_t i = 0; i < form.parts.size(); ++i) {
        auto ref = form.parts[i].operand;
        auto part = shape ? runtime_value(ref, env, shape->parts[i]) : use(ref, env);
        if (!part)
            return part.error();
        values |= !ctx.is_type(part->id) && !std::holds_alternative<FnProto>(ctx[part->id]);
        parts.push_back(*part);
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

        if (const auto& name = form.parts[i].name) {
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
    if (values)
        return ctx.add(TupleInit{tuple, std::move(parts)});
    return tuple;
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
            if (!union_type)
                ctx.inherit_region_access(id);
            regions.push_back(id);
        }
    }
    if (block.tail)
        return invalid(parsent[*block.tail].span);
    return regions;
}

} // namespace islang
