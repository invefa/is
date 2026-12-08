#include "elaborator.hpp"
#include "compiler/source/sources.hpp"

namespace islang {
Result<CompentRef> Elaborator::elaborate_struct(const parser::Struct& syntax,
                                                 semantic::LexicalScope& local, Span span) {
    local.references.definition_boundary = true;
    local.composite_module = sources ? sources->containing(span).origin : 0;
    Struct structure;
    auto fields = elaborate_regions(syntax.body, local, span, &structure.static_regions);
    if (!fields)
        return fields.error();
    structure.fields = std::move(fields).value();
    structure.members = std::move(local.bindings);
    const auto id = ctx.intern_struct(std::move(structure));
    ctx.define_type_in(id, *local.composite_module);
    return id;
}

Result<CompentRef> Elaborator::elaborate_struct_init(const parser::BracedInit& syntax,
                                                      const semantic::LexicalScope& env, CompentRef type) {
    const auto* structure = type_if<Struct>(&ctx[type]);
    if (!structure)
        return Diag{DiagId::expected_type, parsent[syntax.type].span, "expected struct type"};
    if (syntax.arguments.size() > structure->fields.size())
        return Diag{DiagId::invalid_initializer,
                    parsent[syntax.arguments[structure->fields.size()]].span,
                    "too many struct initializer arguments"};

    StructInit init{type, {}};
    auto       fields = structure->fields;
    for (std::size_t i = 0; i < syntax.arguments.size(); ++i) {
        if (!field_visible(type_as<Struct>(ctx[type]).members, fields[i], parsent[syntax.arguments[i]].span))
            return Diag{DiagId::invalid_initializer, parsent[syntax.arguments[i]].span,
                        "positional initializer cannot access private struct field"};
        auto                      arg        = syntax.arguments[i];
        auto                      field_type = std::get<Region>(ctx[fields[i]]).type;
        EntRef                    value;
        std::optional<CompentRef> value_type;
        if (auto nested = std::get_if<parser::BracedInit>(&parsent[arg].as)) {
            auto id = elaborate_braced_init(*nested, env, field_type);
            if (!id)
                return id.error();
            value      = {*id, parsent[arg].span};
            value_type = ctx.type_of_value(*id);
            record(value.span, value.id, OccurrenceRole::expression);
        } else {
            auto operand = runtime_value(arg, env, field_type);
            if (!operand)
                return operand.error();
            value      = *operand;
            value_type = ctx.type_of_value(value.id);
        }
        if (value_type != field_type)
            return Diag{DiagId::invalid_initializer, value.span,
                        "struct field initializer type mismatch"};
        init.arguments.push_back(value);
    }
    return ctx.add(std::move(init));
}
} // namespace islang
