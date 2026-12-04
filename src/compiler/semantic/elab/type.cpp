#include "elaborator.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_type(parser::ParsentRef ref, const semantic::LexicalScope& env) {
    auto id = elaborate_compent(ref, env);
    if (!id)
        return id.error();
    if (auto proto = std::get_if<FnProto>(&ctx[*id]))
        return proto->signature;
    if (!ctx.is_type(*id))
        return Diag{DiagId::expected_type, parsent[ref].span,
                    "expected type, found " + ctx.describe_compent(*id)};
    return id;
}

Result<CompentRef> Elaborator::elaborate_nominal(const parser::Type& syntax, const semantic::LexicalScope& env) {
    auto id = elaborate_type(syntax.type, env);
    if (!id)
        return id.error();
    return ctx.add(Nominal{*id});
}

} // namespace islang
