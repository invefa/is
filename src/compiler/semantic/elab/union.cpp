#include "elaborator.hpp"
#include "compiler/source/sources.hpp"
#include "compiler/isvm/representation.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_union(const parser::Union& syntax,
                                                semantic::LexicalScope& local, Span span) {
    local.references.definition_boundary = true;
    local.composite_module = sources ? sources->containing(span).origin : 0;
    auto regions = elaborate_regions(syntax.body, local, span, nullptr);
    if (!regions)
        return regions.error();
    const auto id = ctx.intern_union(Union{std::move(regions).value(), std::move(local.bindings)});
    ctx.define_type_in(id, *local.composite_module);
    return id;
}

Result<CompentRef> Elaborator::elaborate_union_init(const parser::BracedInit& syntax, CompentRef type) {
    if (isvm::type_representation(type, ctx) != ValueType::union_)
        return Diag{DiagId::invalid_initializer, parsent[syntax.type].span,
                    "union storage requires numeric or bool members"};
    if (!syntax.arguments.empty())
        return Diag{DiagId::invalid_initializer, parsent[syntax.type].span,
                    "union initializer requires a field initializer or assignment"};
    return ctx.add(UnionInit{type, {}});
}
} // namespace islang
