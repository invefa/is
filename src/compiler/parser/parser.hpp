#pragma once
#include "report/result.hpp"
#include "astnode.hpp"

namespace islang {
Result<parser::Parsent> parse(std::string_view source);
}
