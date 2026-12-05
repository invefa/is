#pragma once
#include "vm.hpp"
#include <span>

namespace islang {
struct VmCell {
    VmWord value;
};

struct VmEnvironment {
    std::vector<std::shared_ptr<VmCell>> cells;
};

struct VmPointer {
    std::weak_ptr<VmCell> cell;
    std::vector<VmWord> path;
    bool writable;
    std::optional<ValueType> union_member{};
};

const VmArray* array_of(const VmWord& word);
bool word_matches(const VmWord& word, ValueType type);
std::optional<std::size_t> checked_index(const VmWord& word, std::size_t size);
const VmWord* selected(const VmWord& word, std::span<const VmWord> indices);
bool initialized(const VmWord& word);
bool can_address(const VmWord& word, std::span<const VmWord> indices);
std::optional<VmWord> replace_element(const VmWord& word, std::span<const VmWord> indices,
                                      const VmWord& value);
std::optional<VmArrayRef> slice_of(VmArrayRef array, const VmWord* lower, const VmWord* upper);

std::optional<VmWord> update_union(const VmWord& root, std::span<const VmWord> path,
                                   const VmWord& value, ValueType type);

void store(std::shared_ptr<VmCell>& slot, VmWord value);
} // namespace islang
