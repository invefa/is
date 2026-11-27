#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace islang {
enum class EntityId : std::size_t {};
using Bindings = std::vector<std::pair<std::string, EntityId>>;
std::optional<EntityId> lookup(const Bindings& bindings, std::string_view key);

struct Environment {
    const Environment*      parent{};
    Bindings                bindings;
    std::optional<EntityId> resolve(std::string_view key) const;
};

} // namespace islang
