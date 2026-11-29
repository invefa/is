#include "elaborator.hpp"
#include "eval.hpp"
#include <limits>

namespace islang {

Result<CompentRef> Elaborator::elaborate_array(const parser::Subscript& form,
                                               const semantic::Scope&   env) {
    auto base = elaborate_type(form.base, env);
    if (!base)
        return base.error();
    Array type{*base, {}};
    for (auto index : form.indices) {
        auto size = use(index, env);
        if (!size)
            return size.error();
        auto bound = evaluate(*size, ctx);
        if (!bound)
            return bound.error();
        auto integer = ctx.integer_value(*bound);
        if (!integer || *integer < 0)
            return Diag{DiagId::invalid_operation, parsent[index].span,
                        "expected nonnegative array extent"};
        type.shape.push_back(*integer);
    }
    return ctx.intern_type(std::move(type));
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
    if (occurrences) {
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
            if (!is_scalar(ctx.value_type(initial->id)))
                return Diag{DiagId::invalid_initializer, initial->span,
                            "only scalar constant field initializers are supported"};
            auto value = evaluate(*initial, ctx);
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
