#include "emitter.hpp"

#include <algorithm>
#include <ranges>

namespace islang::native_c {
std::string number(std::size_t index) { return std::to_string(index); }
std::string number(CompentRef index) { return number(static_cast<std::size_t>(index)); }

std::string operation(std::string_view prefix, CompentRef type, const Types& types) {
    return std::string(prefix) + number(types.underlying(type));
}

Program::Program(const Compctx& ctx, const Bindings& bindings, const SemTree& entry,
                 std::span<const FnExport> exports, std::span<const CompentRef> function_order)
    : ctx(ctx), types(ctx, bindings, runtime), captures(find_captures(entry, ctx, exports)) {
    for (const auto& binding : bindings)
        names.try_emplace(binding.target, identifier(binding.name));
    for (auto id : function_order)
        fn_ids.try_emplace(id, fn_ids.size());
    for (const auto& [id, regions] : captures) {
        fn_ids.try_emplace(id, fn_ids.size());
        boxed.insert(regions.begin(), regions.end());
    }
    for (std::size_t i = 0; i < ctx.size(); ++i)
        if (const auto* expression = std::get_if<Expr>(&ctx[CompentRef{i}]))
            if (const auto* address = std::get_if<Address>(&expression->as))
                if (auto info = ctx.place_of(address->place.id))
                    if (const auto* region = std::get_if<Region>(&ctx[info->root]); region && !region->is_static)
                        boxed.insert(info->root);
}

std::string Program::fn_name(CompentRef id) const {
    auto name = names.find(id);
    return numbered("isc_fn", static_cast<std::size_t>(id),
                    name == names.end() ? std::string_view{} : name->second);
}

std::string Program::argument(const Fn& fn, std::size_t index) {
    if (index < fn.names.size() && fn.names[index] != "_")
        return numbered("arg", index, identifier(fn.names[index]));
    return numbered("arg", index);
}

std::string Program::thunk(CompentRef id) const { return "isc_call" + number(id); }
std::string Program::environment(CompentRef id) const { return "IscEnvironment" + number(id); }

std::string Program::global(CompentRef id) {
    types.type(ctx.region_of(id)->type);
    auto name = names.find(id);
    return globals.try_emplace(id, numbered("isc_static", static_cast<std::size_t>(id),
        name == names.end() ? std::string_view{} : name->second)).first->second;
}

std::string Program::signature(CompentRef id, bool wrapper) {
    const auto& fn = std::get<Fn>(ctx[id]);
    const auto& type = type_as<FnType>(ctx[fn.signature]);
    const auto captures_regions = !captures.at(id).empty();
    auto text = "static " + types.result(type.result) + " " +
        (wrapper ? thunk(id) : fn_name(id)) + "(";
    if (wrapper) {
        runtime.require(Support::owner);
        text += "IscOwner *isc_environment";
    } else if (captures_regions)
        text += environment(id) + " *isc_environment";
    auto separated = wrapper || captures_regions;
    for (std::size_t i = 0; i < type.parameters.size(); ++i) {
        if (separated)
            text += ", ";
        text += types.type(types.parameter(type, i)) + ' ' + argument(fn, i);
        separated = true;
    }
    if (!separated)
        text += "void";
    return text + ")";
}

void Program::write_environment(CompentRef id, std::ostream& out) {
    const auto& regions = captures.at(id);
    const auto type = environment(id);
    if (regions.empty())
        return;
    runtime.require(Support::owner);
    out << "typedef struct {\n    IscOwner owner;\n";
    for (auto region : regions)
        out << "    " << types.cell(ctx.region_of(region)->type) << " *region" << number(region) << ";\n";
    out << "} " << type << ";\n";
    out << "static void isc_destroy_environment" << number(id) << "(IscOwner *owner) {\n"
        << "    " << type << " *environment = (" << type << " *)owner;\n";
    for (auto region : regions)
        out << "    isc_release(&environment->region" << number(region) << "->owner);\n";
    out << "}\n";
}

void Program::write_thunk(CompentRef id, std::ostream& out) {
    const auto& fn = std::get<Fn>(ctx[id]);
    const auto& type = type_as<FnType>(ctx[fn.signature]);
    const auto has_environment = !captures.at(id).empty();
    out << signature(id, true) << " {\n";
    if (!has_environment)
        out << "    (void)isc_environment;\n";
    out << "    ";
    if (type.result != Compctx::unit && type.result != Compctx::never_type)
        out << "return ";
    out << fn_name(id) << '(';
    if (has_environment)
        out << '(' << environment(id) << " *)isc_environment";
    for (std::size_t i = 0; i < type.parameters.size(); ++i) {
        if (i || has_environment)
            out << ", ";
        out << argument(fn, i);
    }
    out << ");\n}\n";
}

Status Program::write_export(const FnExport& exported, std::ostream& out) {
    const auto& fn = std::get<Fn>(ctx[exported.target.id]);
    const auto& type = type_as<FnType>(ctx[fn.signature]);
    const auto wrapper = "isc_export" + number(exported.target.id) + "_" +
                         number(exported.symbol_span.begin);
    const auto safe_symbol = std::ranges::all_of(exported.symbol, [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$';
    });
    if (!safe_symbol || (exported.symbol[0] >= '0' && exported.symbol[0] <= '9'))
        return Diag{DiagId::invalid_literal, exported.symbol_span,
                    "C export symbol must use assembler identifier characters"};
    runtime.require(Support::export_name);
    std::string declaration = types.result(type.result) + " " + wrapper + "(";
    for (std::size_t i = 0; i < type.parameters.size(); ++i) {
        if (i)
            declaration += ", ";
        declaration += types.type(type.parameters[i]) + ' ' + argument(fn, i);
    }
    if (type.parameters.empty())
        declaration += "void";
    declaration += ")";
    out << declaration << " __asm__(ISC_STRING(__USER_LABEL_PREFIX__) ";
    // GCC exposes the target's ABI label prefix as a preprocessing token.
    // The source file stringizes it before concatenating the exported name.
    out << c_string(exported.symbol) << ");\n" << declaration << " {\n    ";
    if (type.result != Compctx::unit)
        out << "return ";
    out << fn_name(exported.target.id) << '(';
    for (std::size_t i = 0; i < type.parameters.size(); ++i) {
        if (i)
            out << ", ";
        out << argument(fn, i);
    }
    out << ");\n}\n";
    return std::monostate{};
}
} // namespace islang::native_c
