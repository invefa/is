#pragma once
#include <iosfwd>
#include <string_view>

namespace islang {
void inspect(std::string_view source, std::ostream& output);
}
