#pragma once
#include "artifact.hpp"
#include "base/union_storage.hpp"
#include "report/diag.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct VmArray;
struct VmPointer;
struct VmEnvironment;

using VmUnion = UnionStorage;

using VmArrayRef   = std::shared_ptr<const VmArray>;
using VmPointerRef = std::shared_ptr<const VmPointer>;
struct VmFnRef {
    std::size_t index;
    std::shared_ptr<const VmEnvironment> environment{};
};

using VmWord = std::variant<std::int64_t, VmArrayRef, VmPointerRef, VmUnion, VmFnRef, std::monostate>;

struct VmArray {
    ValueType           element;
    std::vector<VmWord> elements;
    std::optional<std::vector<ValueType>> parts;

    // Slices retain the immutable array version from which they were made.
    VmArrayRef backing;
    std::size_t start{}, extent{};

    std::size_t size() const { return backing ? extent : elements.size(); }

    const VmWord& at(std::size_t position) const {
        return backing ? backing->elements[start + position] : elements[position];
    }

    ValueType type_at(std::size_t position) const {
        return parts ? (*parts)[position] : element;
    }

};

using RunResult = std::variant<std::monostate, std::int32_t, std::int64_t, bool, std::string,
                               VmArrayRef, VmPointerRef, VmUnion, VmFnRef, Number, Diag>;
[[nodiscard]] RunResult execute(const Artifact& artifact);
void                    disassemble(const Artifact& artifact, std::ostream& output);
void                    render_union(VmUnion value, std::ostream& output);
void                    render_array(const VmArray& array, const Artifact& artifact,
                                     std::ostream& output);
} // namespace islang
