#include "elaborator.hpp"
#include "compiler/isvm/representation.hpp"
#include <algorithm>
#include <limits>
#include <ranges>
#include <unordered_map>

namespace islang {
Result<CompentRef> Elaborator::elaborate_array(parser::ParsentRef root,
                                               const semantic::LexicalScope& env) {
    std::vector<parser::ParsentRef> suffixes;
    while (auto inner = std::get_if<parser::Subscript>(&parsent[root].as)) {
        suffixes.push_back(root);
        root = inner->base;
    }
    auto base = resolve_compent(root, env);
    if (!base)
        return base.error();
    auto candidate = base->id;
    if (auto proto = std::get_if<FnProto>(&ctx[candidate]))
        candidate = proto->signature;
    if (ctx.is_type(candidate)) {
        if (std::get<Type>(ctx[candidate]).stub)
            return Diag{DiagId::expected_type, base->span, "type stub has no implementation"};
        std::vector<Array> dimensions;
        for (auto it = suffixes.rbegin(); it != suffixes.rend(); ++it) {
            auto extent = resolve_compent(std::get<parser::Subscript>(parsent[*it].as).index, env);
            if (!extent)
                return extent.error();
            if (const auto* enumeration = type_if<Enum>(&ctx[extent->id])) {
                dimensions.push_back({candidate, static_cast<std::int64_t>(enumeration->variants.size()),
                                      extent->id});
                continue;
            }
            auto value = eval_constant(*extent);
            if (!value)
                return value.error();
            auto bound = ctx.integer_value(*value);
            if (!bound || *bound < 0)
                return Diag{DiagId::invalid_operation, extent->span,
                            "expected a nonnegative array extent or enum type"};
            dimensions.push_back({candidate, *bound});
        }
        for (auto it = dimensions.rbegin(); it != dimensions.rend(); ++it) {
            it->element = candidate;
            candidate = ctx.intern_type(*it);
        }
        return candidate;
    }

    auto current = *base;
    for (auto it = suffixes.rbegin(); it != suffixes.rend(); ++it) {
        const auto& node = parsent[*it];
        const auto& suffix = std::get<parser::Subscript>(node.as);
        if (!node.operators.empty() && ctx.type_of_value(current.id)) {
            auto overload = dispatch_operator("[", {suffix.base, {suffix.index}}, env,
                                              node.operators.front(), current);
            if (!overload)
                return overload.error();
            if (*overload) {
                current = {**overload, node.span};
                continue;
            }
        }
        auto type = ctx.type_of_value(current.id);
        auto array = type ? type_if<Array>(&ctx[*type]) : nullptr;
        auto slice = type ? type_if<Slice>(&ctx[*type]) : nullptr;
        if (!array && !slice)
            return Diag{DiagId::invalid_operation, current.span, "subscript requires a type or array value"};
        const auto element = array ? array->element : slice->element;
        const auto domain = array ? array->index_enum : std::nullopt;
        auto resolved = domain ? resolve_compent(suffix.index, env) : runtime_value(suffix.index, env);
        if (!resolved)
            return resolved.error();
        auto index = *resolved;
        if (domain) {
            if (const auto* variant = std::get_if<EnumVariant>(&ctx[index.id]);
                variant && variant->owner == *domain) {
                index.id = ctx.intern_literal(Number{ValueType::usize, variant->index});
            } else {
                if (ctx.type_of_value(index.id) != domain)
                    return Diag{DiagId::invalid_operation, index.span,
                                "array index requires a variant or value of " + ctx.describe_type(*domain)};
                index.id = ctx.add(Expr{ctx.basetype(ValueType::usize), EnumComponent{read_value(index), true}});
            }
        } else if (!is_integer(ctx.value_basetype(index.id))) {
            return Diag{DiagId::invalid_operation, index.span, "array index requires an integer"};
        }
        current.id = ctx.add(ArrayIndex{element, current, index});
        current.span.end = std::max(current.span.end, index.span.end);
    }
    return current.id;
}

Result<CompentRef> Elaborator::elaborate_array_init(const parser::ArrayInit& syntax,
    const semantic::LexicalScope& env, Span span, std::optional<CompentRef> expected) {
    std::optional<Array> shape;
    if (expected) {
        auto array = type_if<Array>(&ctx[*expected]);
        if (!array)
            return Diag{DiagId::invalid_initializer, span, "array initializer requires an array type"};
        shape = *array;
    }
    std::optional<CompentRef> element = shape ? std::optional{shape->element} : std::nullopt;
    if (!element && syntax.elements.empty())
        return Diag{DiagId::expected_type, span, "empty array initializer requires an array type"};

    struct Entry {
        std::optional<FnProto> prototype;
        bool positional{true};
    };
    std::vector<Entry> entries(syntax.elements.size());
    std::unordered_map<std::size_t, std::size_t> positions;
    std::optional<std::size_t> fallback;
    bool designated = false;
    const auto extent = shape ? static_cast<std::size_t>(shape->extent) : syntax.elements.size();
    auto key_value = [&](parser::ParsentRef ref) -> Result<EntRef> {
        if (shape && shape->index_enum) {
            const auto* name = std::get_if<parser::Name>(&parsent[ref].as);
            if (name && !name->builtin)
                if (const auto* member = lookup_member(*shape->index_enum, name->text, name->span)) {
                    record(name->span, member->target, OccurrenceRole::reference, member->declaration);
                    return EntRef{member->target, name->span};
                }
        }
        return resolve_compent(ref, env);
    };
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = syntax.elements[i];
        if (!entry.key)
            continue;
        const auto& key = parsent[*entry.key];
        if (const auto* name = std::get_if<parser::Name>(&key.as); name && name->text == "_") {
            if (!shape)
                return Diag{DiagId::expected_type, key.span, "array default requires an array type"};
            if (fallback)
                return Diag{DiagId::invalid_initializer, key.span, "duplicate array default"};
            fallback = i;
            entries[i].positional = false;
            designated = true;
            continue;
        }

        std::vector<parser::ParsentRef> keys;
        auto split = [&](auto&& self, parser::ParsentRef ref) -> void {
            const auto& node = parsent[ref].as;
            if (const auto* binary = std::get_if<parser::Binary>(&node); binary && binary->op == "|") {
                self(self, binary->lhs);
                self(self, binary->rhs);
            } else if (const auto* list = std::get_if<parser::BarList>(&node)) {
                if (trace)
                    trace->array_key_lists.insert(ref);
                for (auto alternative : list->operands)
                    self(self, alternative);
            } else {
                keys.push_back(ref);
            }
        };
        split(split, *entry.key);
        for (auto ref : keys) {
            auto target = key_value(ref);
            if (!target)
                return target.error();
            if (!entry.colon && keys.size() == 1) {
                if (const auto* proto = std::get_if<FnProto>(&ctx[target->id])) {
                    entries[i].prototype = *proto;
                    break;
                }
            }
            if (!shape)
                return Diag{DiagId::expected_type, key.span, "indexed array initializer requires an array type"};
            entries[i].positional = false;
            designated = true;
            std::size_t position;
            if (shape->index_enum) {
                const auto* variant = std::get_if<EnumVariant>(&ctx[target->id]);
                if (!variant || variant->owner != *shape->index_enum)
                    return Diag{DiagId::invalid_initializer, target->span,
                                "array initializer key requires a variant of " + ctx.describe_type(*shape->index_enum)};
                position = variant->index;
            } else {
                auto constant = eval_constant(*target);
                if (!constant)
                    return constant.error();
                auto index = ctx.integer_value(*constant);
                if (!index || *index < 0 || static_cast<std::uint64_t>(*index) >= extent)
                    return Diag{DiagId::invalid_initializer, target->span, "array initializer index out of bounds"};
                position = static_cast<std::size_t>(*index);
            }
            if (!positions.emplace(position, i).second)
                return Diag{DiagId::invalid_initializer, target->span, "duplicate array initializer index"};
        }
    }

    if (designated) {
        std::size_t next = 0;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (!entries[i].positional)
                continue;
            while (positions.contains(next))
                ++next;
            if (next == extent)
                return Diag{DiagId::invalid_initializer, parsent[syntax.elements[i].value].span,
                            "no remaining array position for this initializer"};
            positions.emplace(next++, i);
        }
        if (positions.size() != extent && !fallback)
            return Diag{DiagId::invalid_initializer, span, "array initializer leaves positions uninitialized"};
        if (extent > std::vector<EntRef>{}.max_size())
            return Diag{DiagId::invalid_initializer, span, "array initializer is too large"};
    } else if (extent != entries.size()) {
        return Diag{DiagId::invalid_initializer, span, "array initializer length mismatch"};
    }

    SemTree preparation{};
    std::vector<EntRef> values;
    values.reserve(entries.size());
    std::vector<EntRef> staged;
    std::optional<std::vector<EntRef>> inputs;
    if (designated)
        inputs.emplace();
    if (designated)
        staged.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto ref = syntax.elements[i].value;
        auto value = [&]() -> Result<EntRef> {
            if (!entries[i].prototype)
                return runtime_value(ref, env, element);
            const auto location = parsent[ref].span;
            auto fn = fn_from_proto(*entries[i].prototype, ref, env, location);
            if (!fn)
                return fn.error();
            return EntRef{*fn, location};
        }();
        if (!value)
            return value.error();
        auto type = ctx.type_of_value(value->id);
        if (!type || !is_stored_value(isvm::type_representation(*type, ctx)) || (element && element != type))
            return Diag{DiagId::invalid_initializer, value->span, "array element type mismatch"};
        element = *type;
        const bool unused_default = fallback == i && positions.size() == extent;
        values.push_back(*value);
        if (designated) {
            staged.push_back(unused_default ? *value : stage_value(*value, preparation));
            if (!unused_default)
                inputs->push_back(*value);
        }
    }
    if (!is_stored_value(isvm::type_representation(*element, ctx)))
        return Diag{DiagId::invalid_initializer, span, "array element type has no runtime storage"};
    const auto type = expected ? *expected : ctx.intern_type(Array{*element, static_cast<std::int64_t>(extent)});
    auto arrange = [&](const std::vector<EntRef>& input) {
        std::vector<EntRef> arranged;
        arranged.reserve(extent);
        for (std::size_t i = 0; i < extent; ++i) {
            auto selected = positions.find(i);
            arranged.push_back(input[selected == positions.end() ? *fallback : selected->second]);
        }
        return arranged;
    };
    if (designated)
        values = arrange(values);
    if (preparation.statements.empty())
        return ctx.add(ArrayInit{type, std::move(values), {}, std::move(inputs)});
    const auto init = ctx.add(ArrayInit{type, arrange(staged)});
    preparation.tail = EntRef{init, span};
    preparation.result = type;
    return ctx.add(ArrayInit{type, std::move(values), std::move(preparation), std::move(inputs)});
}
} // namespace islang
