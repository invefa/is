#include "elaborator.hpp"
#include "eval.hpp"
#include <limits>

namespace islang {

Result<CompentRef> Elaborator::elaborate_array(const parser::Subscript& form,
                                               const semantic::Scope& env) {
    auto base = use(form.base, env);
    if (!base)
        return base.error();
    auto candidate = base->id;
    if (auto proto = std::get_if<FnProto>(&ctx[candidate]))
        candidate = proto->signature;
    if (ctx.is_type(candidate)) {
        auto extent = use(form.index, env);
        if (!extent)
            return extent.error();
        auto value = eval_constant(*extent);
        if (!value)
            return value.error();
        auto bound = ctx.integer_value(*value);
        if (!bound || *bound < 0)
            return Diag{DiagId::invalid_operation, extent->span, "expected nonnegative array extent"};
        return ctx.intern_type(Array{candidate, *bound});
    }

    auto type = ctx.type_of_value(base->id);
    auto array = type ? std::get_if<Array>(&ctx[*type]) : nullptr;
    if (!array)
        return Diag{DiagId::invalid_operation, base->span, "subscript requires a type or array value"};
    const auto element = array->element;
    auto index = runtime_value(form.index, env);
    if (!index)
        return index.error();
    if (!is_integer(ctx.value_type(index->id)))
        return Diag{DiagId::invalid_operation, index->span, "array index requires i32 or i64"};
    return ctx.add(ArrayIndex{element, *base, *index});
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

Result<CompentRef> Elaborator::elaborate_tuple(const parser::Tuple&   form,
                                               const semantic::Scope& env) {
    Tuple type;
    for (const auto& part : form.parts) {
        if (part.name) {
            const auto& name = *part.name;
            if (lookup(type.members, name.text))
                return Diag{DiagId::duplicate_binding, name.span,
                            "duplicate tuple member '" + name.text + "'"};
            if (type.parts.size() > std::numeric_limits<std::int32_t>::max())
                return Diag{DiagId::invalid_operation, name.span,
                            "tuple position exceeds i32 range"};
            type.members.emplace_back(
                name.text, ctx.intern_literal(static_cast<std::int32_t>(type.parts.size())), name.span);
            record(name.span, type.members.back().target, OccurrenceRole::member);
        }
        auto id = elaborate_type(part.type, env);
        if (!id)
            return id.error();
        type.parts.push_back(*id);
    }
    return ctx.intern_type(std::move(type));
}

Result<CompentRef> Elaborator::elaborate_enum(const parser::Enum&    form,
                                              const semantic::Scope& env) {
    Bindings payloads;
    for (const auto& variant : form.variants) {
        const auto& name = variant.name;
        if (lookup(payloads, name.text))
            return Diag{DiagId::duplicate_binding, name.span,
                        "duplicate enum variant '" + name.text + "'"};

        auto payload = Compctx::unit;
        if (variant.payload) {
            auto type = elaborate_type(*variant.payload, env);
            if (!type)
                return type.error();
            payload = *type;
        }
        payloads.emplace_back(name.text, payload, name.span);
    }
    auto result = ctx.intern_enum(payloads);
    if (trace) {
        const auto& variants = std::get<Enum>(ctx[result]).variants;
        for (std::size_t i = 0; i < variants.size(); ++i)
            record(form.variants[i].name.span, variants[i].target, OccurrenceRole::member);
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
