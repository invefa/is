#pragma once
#include "artifact.hpp"
#include "base/value.hpp"
#include "report/diag.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace islang {
struct VmArray;
using VmArrayRef = std::shared_ptr<const VmArray>;
using VmWord = std::variant<std::int64_t, VmArrayRef>;

struct VmArray {
    ValueType           element;
    std::vector<VmWord> elements;
};

using RunResult = std::variant<std::monostate, std::int32_t, std::int64_t, bool, std::string,
                               VmArrayRef, Number, Diag>;
[[nodiscard]] RunResult execute(const Artifact& artifact);
void                    disassemble(const Artifact& artifact, std::ostream& output);
void                    render_array(const VmArray& array, const Artifact& artifact,
                                     std::ostream& output);
} // namespace islang
