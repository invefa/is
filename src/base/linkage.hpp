#pragma once
#include "value.hpp"
#include <cstddef>
#include <vector>

namespace islang {
enum class Abi { c };

constexpr std::string_view abi_name(Abi abi) {
    switch (abi) {
        case Abi::c: return "c";
    }
    return {};
}

struct NativeExport {
    Abi                    abi;
    std::string            symbol;
    std::size_t            fn;
    std::vector<ValueType> parameters;
    ValueType              result;
};
} // namespace islang
