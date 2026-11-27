#include "elaborator.hpp"
#include "eval.hpp"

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
        auto literal = std::get_if<Literal>(&ctx[*bound]);
        auto integer = literal ? std::get_if<std::int32_t>(&literal->value) : nullptr;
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
    for (auto part : form.parts) {
        auto id = elaborate_type(part, env);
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
        payloads.emplace_back(name.text, payload);
    }
    return ctx.intern_enum(payloads);
}

Result<std::vector<CompentRef>> Elaborator::elaborate_regions(const parser::Scope& block,
                                                              semantic::Scope& local, Span span,
                                                              bool union_type) {
    auto invalid = [union_type](Span where) {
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
        auto effect = declaration(*decl, local, Admission::constructed_here);
        if (!effect)
            return effect.error();
        if (!*effect)
            continue;

        auto        id     = (**effect).id;
        const auto& region = std::get<Region>(ctx[id]);
        if (region.initial) {
            if (union_type)
                return Diag{DiagId::invalid_initializer, region.initial->span,
                            "union region initializers require a selected member"};
            if (!std::holds_alternative<Literal>(ctx[region.initial->id]))
                return Diag{DiagId::invalid_initializer, region.initial->span,
                            "only scalar constant field initializers are supported"};
        }
        regions.push_back(id);
    }
    if (block.tail)
        return invalid(parsent[*block.tail].span);
    return regions;
}

} // namespace islang
