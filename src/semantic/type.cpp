#include "elaborator.hpp"
#include "eval.hpp"

namespace islang {

Result<EntityId> Elaborator::array_type(const syntax::Subscript& form, const Environment& env) {
    auto base = type_of_form(form.base, env);
    if (!base)
        return base.error();
    ArrayType type{*base, {}};
    for (auto index : form.indices) {
        auto size = use(index, env);
        if (!size)
            return size.error();
        auto bound = evaluate(*size, entities);
        if (!bound)
            return bound.error();
        auto integer = std::get_if<std::int32_t>(&entities[*bound]);
        if (!integer || *integer < 0)
            return Diagnostic{DiagnosticCode::invalid_operation, tree[index].span,
                              "expected nonnegative array extent"};
        type.shape.push_back(*integer);
    }
    return entities.intern_type(std::move(type));
}

Result<EntityId> Elaborator::tuple_type(const syntax::Tuple& form, const Environment& env) {
    TupleType type;
    for (auto part : form.parts) {
        auto id = type_of_form(part, env);
        if (!id)
            return id.error();
        type.parts.push_back(*id);
    }
    return entities.intern_type(std::move(type));
}
} // namespace islang
