#pragma once
#include "compent_ref.hpp"
#include "base/control.hpp"
#include "compiler/lexer/location.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace islang {
using Bindings = std::vector<std::pair<std::string, CompentRef>>;
std::optional<CompentRef> lookup(const Bindings& bindings, std::string_view key);

namespace semantic {
struct ExitTarget {
    ExitKind                  kind;
    ExitId                    id;
    std::optional<CompentRef> type;
    bool                      used{};
    std::optional<Span>       first_result;
};

struct Scope {
    const Scope*              parent{};
    Bindings                  bindings;
    ExitTarget*               exit_target{};
    std::optional<CompentRef> resolve(std::string_view key) const;
    Bindings capture() const;
};

} // namespace semantic
} // namespace islang
