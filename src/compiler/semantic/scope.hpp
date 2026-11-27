#pragma once
#include "compent_ref.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace islang {
using Bindings = std::vector<std::pair<std::string, CompentRef>>;
std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key);

namespace semantic {
struct Scope {
    const Scope*              parent{};
    Bindings                  bindings;
    std::optional<CompentRef> resolve(std::string_view key) const;
};

} // namespace semantic
} // namespace islang
