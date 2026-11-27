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
} // namespace islang
