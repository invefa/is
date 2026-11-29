#include "elaborator.hpp"
#include "eval.hpp"
#include <array>

namespace islang {
namespace {
constexpr std::array kind_names{
    std::pair{"type", Kind::type},
    std::pair{"basetype", Kind::basetype},
    std::pair{"literal", Kind::literal},
    std::pair{"expr", Kind::expr},
    std::pair{"region", Kind::region},
    std::pair{"name", Kind::name},
    std::pair{"scope", Kind::scope},
    std::pair{"constscope", Kind::constscope},
    std::pair{"space", Kind::space},
    std::pair{"struct", Kind::structure},
    std::pair{"tuple", Kind::tuple},
    std::pair{"array", Kind::array},
    std::pair{"enum", Kind::enumeration},
    std::pair{"union", Kind::union_},
    std::pair{"fntype", Kind::fntype},
    std::pair{"fnproto", Kind::fnproto},
    std::pair{"fn", Kind::fn},
    std::pair{"form", Kind::form},
};

Result<Kind> parse_kind(const parser::Name& constraint) {
    if (auto kind = find_kind(constraint.text))
        return *kind;
    return Diag{DiagId::invalid_operation, constraint.span,
                "unknown form kind '" + constraint.text + "'"};
}

Result<CompentRef> compile_time_assert(EntRef condition, Span call, Compctx& ctx,
                                        Evaluations* trace) {
    if (ctx.value_type(condition.id) != ValueType::boolean)
        return Diag{DiagId::invalid_operation, condition.span, "assert_const requires bool"};
    auto result = evaluate(condition, ctx, trace);
    if (!result)
        return result.error();
    if (*result == Compctx::boolean(false))
        return Diag{DiagId::invalid_operation, call, "assertion failed"};
    return Compctx::unit;
}
} // namespace

std::optional<Kind> find_kind(std::string_view name) {
    for (const auto& [spelling, kind] : kind_names)
        if (name == spelling)
            return kind;
    return {};
}

bool fits_kind(CompentRef id, Kind kind, const Compctx& ctx) {
    const auto& entity = ctx[id];
    switch (kind) {
        case Kind::type:        return ctx.is_type(id);
        case Kind::basetype:    return std::holds_alternative<Basetype>(entity);
        case Kind::literal:     return std::holds_alternative<Literal>(entity) || id == Compctx::unit;
        case Kind::expr:
            return std::holds_alternative<Expr>(entity) || std::holds_alternative<Scope>(entity) ||
                   std::holds_alternative<StructInit>(entity) ||
                   std::holds_alternative<InstanceInit>(entity) ||
                   std::holds_alternative<ArrayInit>(entity) ||
                   std::holds_alternative<TupleInit>(entity) ||
                   std::holds_alternative<EnumInit>(entity) ||
                   std::holds_alternative<UnionInit>(entity) ||
                   std::holds_alternative<UnionMember>(entity) ||
                   std::holds_alternative<Dereference>(entity) ||
                   std::holds_alternative<ArrayIndex>(entity) || fits_kind(id, Kind::literal, ctx);
        case Kind::region:      return ctx.region_of(id) != nullptr;
        case Kind::name:        return std::holds_alternative<Name>(entity);
        case Kind::scope:       return std::holds_alternative<Scope>(entity);
        case Kind::constscope:  return std::holds_alternative<ConstScope>(entity);
        case Kind::space:       return std::holds_alternative<Space>(entity);
        case Kind::structure:   return std::holds_alternative<Struct>(entity);
        case Kind::tuple:       return std::holds_alternative<Tuple>(entity) || id == Compctx::unit;
        case Kind::array:       return std::holds_alternative<Array>(entity);
        case Kind::enumeration: return std::holds_alternative<Enum>(entity);
        case Kind::union_:      return std::holds_alternative<Union>(entity);
        case Kind::fntype:      return std::holds_alternative<FnType>(entity);
        case Kind::fnproto:     return std::holds_alternative<FnProto>(entity);
        case Kind::fn:          return std::holds_alternative<Fn>(entity);
        case Kind::form:        return std::holds_alternative<Form>(entity);
    }
    return false;
}

std::string_view kind_spelling(Kind kind) {
    for (const auto& [name, category] : kind_names)
        if (kind == category)
            return name;
    return {};
}

Result<CompentRef> Elaborator::elaborate_form(parser::ParsentRef ref,
                                            const semantic::Scope& env) {
    const auto& definition = std::get<parser::Form>(parsent[ref].as);
    Form form{{}, {}, FormBody{source, ref, env.capture()}};
    if (definition.result) {
        auto kind = parse_kind(*definition.result);
        if (!kind)
            return kind.error();
        form.result = *kind;
    }
    std::set<std::string_view> names;
    for (const auto& parameter : definition.parameters) {
        if (parameter.name.text != "_" && !names.insert(parameter.name.text).second)
            return Diag{DiagId::duplicate_binding, parameter.name.span, "duplicate form parameter"};
        auto kind = parse_kind(parameter.kind);
        if (!kind)
            return kind.error();
        form.parameters.push_back(*kind);
    }
    return ctx.add(std::move(form));
}

Result<CompentRef> Elaborator::run_form(const FormBody& body,
                                       const std::vector<EntRef>& arguments, Span span) {
    const auto& definition = std::get<parser::Form>((*body.source)[body.definition].as);
    if (trace)
        form_definitions.push_back((*body.source)[body.definition].span);
    semantic::Scope captured{nullptr, body.captures};
    semantic::Scope local{&captured};
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto& parameter = definition.parameters[i].name;
        if (parameter.text != "_") {
            local.bindings.emplace_back(parameter.text, arguments[i].id, parameter.span);
            record(parameter.span, arguments[i].id, OccurrenceRole::parameter);
        }
    }

    auto result = [&]() -> Result<CompentRef> {
        if (auto expr = std::get_if<parser::ParsentRef>(&definition.body))
            return elaborate_compent(*expr, local);
        auto constructed = construct(std::get<parser::Scope>(definition.body), local, span,
                                     Construction::form);
        if (!constructed)
            return constructed.error();
        return constructed->entity;
    }();
    if (trace)
        form_definitions.pop_back();
    return result;
}

Result<CompentRef> Elaborator::apply_form(const parser::FormApplication& application,
                                         const semantic::Scope& env, Span span,
                                         bool* constructed_region) {
    auto first_new = ctx.next_ref();
    auto callee    = use(application.callee, env);
    if (!callee)
        return callee.error();
    auto target = std::get_if<Form>(&ctx[callee->id]);
    if (!target)
        return Diag{DiagId::invalid_operation, span, "form application requires a form"};

    // Elaboration of an argument or the body can grow the compent table.
    const auto form = *target;
    if (application.arguments.size() != form.parameters.size())
        return Diag{DiagId::invalid_operation, span, "wrong form argument count"};

    std::vector<EntRef> arguments;
    for (auto argument : application.arguments) {
        auto entity = use(argument, env);
        if (!entity)
            return entity.error();
        auto expected = form.parameters[arguments.size()];
        if (!fits_kind(entity->id, expected, ctx))
            return Diag{DiagId::invalid_operation, entity->span,
                        "form argument must be of kind '" + std::string(kind_spelling(expected)) + "'"};
        arguments.push_back(*entity);
    }

    constexpr std::size_t max_form_depth = 64;
    if (form_depth >= max_form_depth)
        return Diag{DiagId::invalid_operation, span, "form application depth limit exceeded"};
    ++form_depth;
    auto result = std::visit(
        [&](const auto& body) -> Result<CompentRef> {
            using Body = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<Body, BuiltinForm>)
                return compile_time_assert(arguments.front(), span, ctx,
                                           trace ? &trace->evaluations : nullptr);
            else
                return run_form(body, arguments, span);
        },
        form.body);
    --form_depth;
    if (!result)
        return result.error();
    if (form.result && !fits_kind(*result, *form.result, ctx))
        return Diag{DiagId::invalid_operation, span,
                    "form result must be of kind '" + std::string(kind_spelling(*form.result)) + "'"};
    // A declaration can adopt a fresh region returned by an application.
    if (constructed_region && *result >= first_new && std::holds_alternative<Region>(ctx[*result]))
        *constructed_region = true;
    return result;
}
} // namespace islang
