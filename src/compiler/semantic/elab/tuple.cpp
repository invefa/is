#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>
#include <limits>
#include <ranges>

namespace islang {
void Elaborator::record_list_expansion(parser::ParsentRef ref, std::size_t count, const Bindings& members,
                                       std::optional<CompentRef> runtime_type) {
    if (!trace)
        return;
    SemanticTrace::ListExpansion expansion{runtime_type, std::vector<std::string>(count)};
    for (const auto& member : members)
        if (auto index = ctx.integer_value(member.target);
            index && *index >= 0 && static_cast<std::size_t>(*index) < count)
            expansion.names[static_cast<std::size_t>(*index)] = member.name;
    auto [site, inserted] = trace->expansions.try_emplace(ref, expansion);
    if (!inserted) {
        const auto* previous = std::get_if<SemanticTrace::ListExpansion>(&site->second);
        if (!previous || *previous != expansion)
            site->second = std::monostate{};
    }
}

Result<std::optional<Elaborator::TupleExpansion>> Elaborator::expand_tuple(
    parser::ParsentRef ref, const semantic::LexicalScope& env, SemTree& program, bool allow_type) {
    const auto* spread = std::get_if<parser::Solve>(&parsent[ref].as);
    if (!spread)
        return std::optional<TupleExpansion>{};
    auto operand = elaborate_compent(spread->operand, env, Access::raw);
    if (!operand)
        return operand.error();
    auto type = ctx.type_of_value(*operand);
    const auto span = parsent[ref].span;
    auto expanded = [&](TupleExpansion value, std::optional<CompentRef> stored_type)
        -> std::optional<TupleExpansion> {
        record_list_expansion(ref, value.parts.size(), value.members, stored_type);
        return std::move(value);
    };
    if (*operand == Compctx::unit || type == Compctx::unit) {
        stage_value({*operand, span}, program);
        return expanded({}, *operand == Compctx::unit ? std::nullopt : type);
    }
    const bool type_operand = allow_type && std::holds_alternative<Tuple>(ctx[*operand]);
    if (type_operand)
        type = *operand;
    if (!type)
        return std::optional<TupleExpansion>{};
    const auto* tuple = std::get_if<Tuple>(&ctx[*type]);
    if (!tuple)
        return std::optional<TupleExpansion>{};
    const auto shape = *tuple;
    TupleExpansion expansion{{}, shape.members};
    if (type_operand) {
        for (auto part : shape.parts)
            expansion.parts.push_back({part, span});
        return expanded(std::move(expansion), {});
    }
    if (const auto* init = std::get_if<TupleInit>(&ctx[*operand])) {
        expansion.parts = init->parts;
        return expanded(std::move(expansion), type);
    }
    auto saved = stage_value({*operand, span}, program);
    for (std::size_t i = 0; i < shape.parts.size(); ++i) {
        auto index = ctx.intern_literal(Number{ValueType::i32, i});
        auto part = ctx.add(ArrayIndex{shape.parts[i], saved, {index, span}});
        expansion.parts.push_back({part, span});
    }
    return expanded(std::move(expansion), type);
}

Result<CompentRef> Elaborator::elaborate_tuple(const parser::Tuple& syntax,
    const semantic::LexicalScope& env, std::optional<CompentRef> expected) {
    if (syntax.pack) {
        Pack pack;
        for (const auto& part : syntax.parts) {
            if (const auto* spread = std::get_if<parser::Solve>(&parsent[part.operand].as)) {
                auto operand = elaborate_compent(spread->operand, env, Access::raw);
                if (!operand)
                    return operand.error();
                if (const auto* inner = std::get_if<Pack>(&ctx[*operand])) {
                    if (part.name)
                        return Diag{DiagId::invalid_operation, part.name->span, "pack expansion cannot itself have a name"};
                    record_list_expansion(part.operand, inner->parts.size(), inner->members);
                    const auto expansion = *inner;
                    const auto start = pack.parts.size();
                    pack.parts.insert(pack.parts.end(), expansion.parts.begin(), expansion.parts.end());
                    for (const auto& member : expansion.members) {
                        if (find_binding(pack.members, member.name))
                            return Diag{DiagId::duplicate_binding, parsent[part.operand].span,
                                        "duplicate pack member '" + member.name + "' after expansion"};
                        const auto position = ctx.intern_literal(Number{ValueType::i32,
                            start + static_cast<std::size_t>(*ctx.integer_value(member.target))});
                        pack.members.emplace_back(member.name, position, member.declaration);
                    }
                    continue;
                }
            }
            auto value = resolve_compent(part.operand, env);
            if (!value)
                return value.error();
            if (part.name) {
                if (pack.parts.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
                    return Diag{DiagId::invalid_operation, part.name->span, "pack position exceeds i32 range"};
                if (find_binding(pack.members, part.name->text))
                    return Diag{DiagId::duplicate_binding, part.name->span, "duplicate pack member"};
                auto position = ctx.intern_literal(Number{ValueType::i32, pack.parts.size()});
                pack.members.emplace_back(part.name->text, position, part.name->span);
                record(part.name->span, position, OccurrenceRole::member);
            }
            pack.parts.push_back(value->id);
        }
        return ctx.intern_type(std::move(pack));
    }
    std::optional<Tuple> shape;
    if (expected) {
        if (auto expected_tuple = std::get_if<Tuple>(&ctx[*expected]))
            shape = *expected_tuple;
    }
    SemTree program;
    std::vector<EntRef> parts;
    std::vector<std::optional<parser::Name>> names;
    bool values = shape.has_value();
    auto append = [&](EntRef value, const std::optional<parser::Name>& name) {
        values |= !ctx.is_type(value.id) && !std::holds_alternative<FnProto>(ctx[value.id]);
        parts.push_back(program.statements.empty() ? value : stage_value(value, program));
        names.push_back(name);
    };
    for (const auto& entry : syntax.parts) {
        auto ref = entry.operand;
        SemTree preparation;
        auto expanded = expand_tuple(ref, env, preparation, !shape);
        if (!expanded)
            return expanded.error();
        if (*expanded) {
            if (!preparation.statements.empty()) {
                if (program.statements.empty())
                    for (auto& part : parts)
                        part = stage_value(part, program);
                program.statements.insert(program.statements.end(),
                    preparation.statements.begin(), preparation.statements.end());
            }
            if (entry.name)
                return Diag{DiagId::invalid_initializer, entry.name->span, "tuple expansion cannot itself have a name"};
            for (std::size_t i = 0; i < (**expanded).parts.size(); ++i) {
                std::optional<parser::Name> name;
                for (const auto& member : (**expanded).members)
                    if (ctx.integer_value(member.target) == static_cast<std::int64_t>(i)) {
                        name = parser::Name{member.name, member.declaration.value_or(parsent[ref].span)};
                        break;
                    }
                append((**expanded).parts[i], name);
            }
            continue;
        }
        const auto index = parts.size();
        auto part = shape && index < shape->parts.size()
            ? runtime_value(ref, env, shape->parts[index]) : resolve_compent(ref, env);
        if (!part)
            return part.error();
        append(*part, entry.name);
    }
    if (shape && shape->parts.size() != parts.size())
        return Diag{DiagId::invalid_initializer, parts.empty() ? Span{} : parts.front().span,
                    "tuple initializer length mismatch"};
    if (parts.empty()) {
        if (program.statements.empty())
            return Compctx::unit;
        program.result = Compctx::unit;
        return ctx.add(Scope{std::move(program)});
    }
    Tuple type;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        auto& part = parts[i];
        if (values) {
            auto component = ctx.type_of_value(part.id);
            if (!component) {
                auto error = Diag{DiagId::invalid_initializer, part.span,
                    "tuple value requires a value here, found " + ctx.describe_compent(part.id)};
                if (!shape && (ctx.is_type(part.id) || std::holds_alternative<FnProto>(ctx[part.id]))) {
                    for (const auto& other : parts) {
                        if (!ctx.is_type(other.id) && !std::holds_alternative<FnProto>(ctx[other.id])) {
                            error.notes.push_back({other.span,
                                "this component makes the tuple a value; use types for all components to describe a tuple type"});
                            break;
                        }
                    }
                }
                return error;
            }
            if (shape && shape->parts[i] != *component)
                return type_mismatch(part.span, "tuple component type mismatch", shape->parts[i],
                                     *component, DiagId::invalid_initializer);
            if (*component != Compctx::unit && !is_stored_value(isvm::value_representation(part.id, ctx)))
                return Diag{DiagId::invalid_initializer, part.span,
                            "tuple component has no runtime storage: " + ctx.describe_type(*component)};
            type.parts.push_back(*component);
            part = read_value(part);
        } else {
            auto proto = std::get_if<FnProto>(&ctx[part.id]);
            type.parts.push_back(proto ? proto->signature : part.id);
        }

        if (const auto& name = names[i]) {
            if (lookup(type.members, name->text))
                return Diag{DiagId::duplicate_binding, name->span, "duplicate tuple member"};
            if (i > std::numeric_limits<std::int32_t>::max())
                return Diag{DiagId::invalid_operation, name->span, "tuple position exceeds i32 range"};
            auto position = ctx.intern_literal(Number{ValueType::i32, i});
            if (shape && lookup(shape->members, name->text) != position)
                return Diag{DiagId::invalid_initializer, name->span, "tuple member does not match its type"};
            type.members.emplace_back(name->text, position, name->span);
            record(name->span, position, OccurrenceRole::member);
        }
    }

    auto tuple = shape ? *expected : ctx.intern_type(std::move(type));
    if (!values)
        return tuple;
    auto value = ctx.add(TupleInit{tuple, std::move(parts)});
    if (program.statements.empty())
        return value;
    program.tail = EntRef{value, {}};
    program.result = tuple;
    return ctx.add(Scope{std::move(program)});
}
} // namespace islang
