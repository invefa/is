#pragma once
#include "instruction.hpp"
#include <vector>

namespace islang {
using Instream = std::vector<Instruction>;

struct VmFn {
    std::size_t slots{};
    Instream    instream;
    std::size_t parameters{};
};

struct Artifact {
    VmFn              entry;
    std::vector<VmFn> fns;
};

} // namespace islang
