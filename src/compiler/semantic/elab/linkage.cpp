#include "elaborator.hpp"
#include "compiler/semantic/captures.hpp"
#include <algorithm>

namespace islang {
namespace {
bool c_abi_scalar(CompentRef type, const Compctx& ctx) {
    const auto* base = std::get_if<Basetype>(&ctx[type]);
    if (!base)
        return false;
    const auto kind = base->type;
    return kind == ValueType::boolean ||
           (is_number(kind) && kind != ValueType::isize && kind != ValueType::usize);
}
} // namespace

Result<FnExport> Elaborator::elaborate_export(const parser::Export& control,
                                             const semantic::LexicalScope& env) {
    if (control.abi.text != "c")
        return Diag{DiagId::invalid_operation, control.abi.span,
                    "unknown export ABI '" + control.abi.text + "'"};

    auto target = resolve_compent(control.target, env);
    if (!target)
        return target.error();
    if (!std::holds_alternative<Fn>(ctx[target->id]))
        return Diag{DiagId::invalid_operation, target->span, "export target must be a fn"};
    if (auto completed = complete_fn(target->id); !completed)
        return completed.error();
    const auto& fn = std::get<Fn>(ctx[target->id]);
    if (fn.builtin || !fn.body)
        return Diag{DiagId::invalid_operation, target->span,
                    "export target must be a defined user fn"};

    const auto& signature = std::get<FnType>(ctx[fn.signature]);
    if (signature.tail != parser::ParameterTail::none ||
        (signature.result != Compctx::unit && !c_abi_scalar(signature.result, ctx)) ||
        std::ranges::any_of(signature.parameters, [&](CompentRef type) {
            return !c_abi_scalar(type, ctx);
        }))
        return Diag{DiagId::expected_type, target->span,
                    "C export requires fixed-width numeric or bool types and allows unit as the result"};

    auto symbol = resolve_compent(control.symbol, env);
    if (!symbol)
        return symbol.error();
    const auto& name = std::get<std::string>(std::get<Literal>(ctx[symbol->id]).value);
    if (name.empty() || std::ranges::any_of(name, [](unsigned char byte) {
            return byte <= ' ' || byte == 0x7f;
        }))
        return Diag{DiagId::invalid_literal, symbol->span,
                    "export symbol must be nonempty and contain no ASCII whitespace or control characters"};
    return FnExport{Abi::c, name, *target, symbol->span};
}

Status validate_exports(std::span<const FnExport> exports, const Compctx& ctx,
                        std::vector<Diag>* diagnostics) {
    if (exports.empty())
        return std::monostate{};

    auto captures = find_captures({}, ctx, exports);
    std::set<std::string_view> symbols;
    for (const auto& item : exports) {
        std::optional<Diag> error;
        if (!captures.at(item.target.id).empty())
            error = Diag{DiagId::invalid_operation, item.target.span,
                         "exported fn requires a runtime capture"};
        else if (!symbols.insert(item.symbol).second)
            error = Diag{DiagId::duplicate_binding, item.symbol_span,
                         "duplicate external symbol '" + item.symbol + "'"};
        if (!error)
            continue;
        if (!diagnostics)
            return *error;
        diagnostics->push_back(std::move(*error));
    }
    return std::monostate{};
}
} // namespace islang
