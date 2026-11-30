#pragma once
#include "instruction.hpp"
#include "base/linkage.hpp"
#include <string>
#include <vector>

namespace islang {
using Instream = std::vector<Instruction>;

struct VmFn {
    std::size_t slots{};
    Instream    instream;
    std::size_t parameters{};
    std::size_t captures{};
};

struct VmClosure {
    std::size_t fn;
    std::vector<std::size_t> slots;
};

struct Artifact {
    VmFn                      entry;
    std::vector<VmFn>         fns;
    std::vector<std::int64_t> static_initializers;
    std::vector<std::string>  strings;
    std::vector<std::vector<ValueType>> products;
    std::vector<VmClosure>              closures;
    std::vector<NativeExport>           native_exports;
};

} // namespace islang
