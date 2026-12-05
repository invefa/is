#include "storage.hpp"
#include <algorithm>
#include <bit>

namespace islang {
const VmArray* array_of(const VmWord& word) {
    auto array = std::get_if<VmArrayRef>(&word);
    return array ? array->get() : nullptr;
}

bool word_matches(const VmWord& word, ValueType type) {
    if (auto array = array_of(word))
        return type == (array->parts ? ValueType::product :
                        array->backing ? ValueType::slice : ValueType::array);
    if (auto pointer = std::get_if<VmPointerRef>(&word))
        return *pointer && type == ValueType::pointer;
    if (std::holds_alternative<VmUnion>(word))
        return type == ValueType::union_;
    if (std::holds_alternative<VmFnRef>(word))
        return type == ValueType::fn;
    auto scalar = std::get_if<std::int64_t>(&word);
    return scalar && (is_scalar(type) || (type == ValueType::unit && *scalar == 0));
}

std::optional<std::size_t> checked_index(const VmWord& word, std::size_t size) {
    auto index = std::get_if<std::int64_t>(&word);
    if (!index || *index < 0 || static_cast<std::uint64_t>(*index) >= size)
        return {};
    return static_cast<std::size_t>(*index);
}

std::optional<VmWord> replace_element(const VmWord& word, std::span<const VmWord> indices,
                                    const VmWord& value) {
    if (indices.empty())
        return value;
    auto array = array_of(word);
    if (!array || array->backing)
        return {};
    auto index = checked_index(indices.front(), array->size());
    if (!index)
        return {};
    auto replacement = replace_element(array->elements[*index], indices.subspan(1), value);
    if (!replacement || !word_matches(*replacement, array->type_at(*index)))
        return {};
    auto updated = *array;
    updated.elements[*index] = std::move(*replacement);
    return VmArrayRef{std::make_shared<const VmArray>(std::move(updated))};
}

const VmWord* selected(const VmWord& word, std::span<const VmWord> indices) {
    auto result = &word;
    for (const auto& item : indices) {
        auto array = array_of(*result);
        auto index = array ? checked_index(item, array->size()) : std::nullopt;
        if (!index)
            return nullptr;
        result = &array->at(*index);
    }
    return result;
}

bool initialized(const VmWord& word) {
    if (auto array = array_of(word); array && array->parts)
        return std::ranges::all_of(array->elements, initialized);
    return !std::holds_alternative<std::monostate>(word);
}

bool can_address(const VmWord& word, std::span<const VmWord> indices) {
    const auto* part = &word;
    for (const auto& item : indices) {
        // A projection from an uninitialized value is checked when it is accessed.
        if (std::holds_alternative<std::monostate>(*part))
            return true;
        auto array = array_of(*part);
        auto index = array ? checked_index(item, array->size()) : std::nullopt;
        if (!index)
            return false;
        part = &array->at(*index);
    }
    return true;
}

std::optional<VmArrayRef> slice_of(VmArrayRef array, const VmWord* lower, const VmWord* upper) {
    if (!array || array->parts)
        return {};
    auto size = array->size();
    auto first = lower ? checked_index(*lower, size + 1) : std::optional<std::size_t>{0};
    auto last = upper ? checked_index(*upper, size + 1) : std::optional{size};
    if (!first || !last || *first > *last)
        return {};
    VmArray view{array->element, {}, {}, array, *first, *last - *first};
    if (array->backing) {
        view.backing = array->backing;
        view.start += array->start;
    }
    return std::make_shared<const VmArray>(std::move(view));
}

std::optional<VmWord> update_union(const VmWord& root, std::span<const VmWord> path,
                                   const VmWord& value, ValueType type) {
    auto word = selected(root, path);
    auto storage = word ? std::get_if<VmUnion>(word) : nullptr;
    auto scalar = std::get_if<std::int64_t>(&value);
    if (!storage || !scalar)
        return {};
    auto updated = *storage;
    if (!updated.write(type, std::bit_cast<std::uint64_t>(*scalar)))
        return {};
    return replace_element(root, path, updated);
}

void store(std::shared_ptr<VmCell>& slot, VmWord value) {
    if (slot)
        slot->value = std::move(value);
    else
        slot = std::make_shared<VmCell>(VmCell{std::move(value)});
}
} // namespace islang
