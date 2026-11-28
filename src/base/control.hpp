#pragma once
#include <cstddef>

namespace islang {
enum class ExitKind { return_, done, break_, continue_ };
enum class ExitId : std::size_t {};
} // namespace islang
