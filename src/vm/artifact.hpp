#pragma once
#include "instruction.hpp"
#include <vector>

namespace islang {
using Instream = std::vector<Instruction>;

struct VmFunction {
    std::size_t slots{};
    Instream    instream;
    std::size_t parameters{};
};

struct Artifact {
    VmFunction              entry;
    std::vector<VmFunction> functions;
};

} // namespace islang
