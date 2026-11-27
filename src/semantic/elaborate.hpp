#pragma once
#include "diagnostics/result.hpp"
#include "entity.hpp"
namespace islang {
struct Module {
    Entities entities;
    Bindings bindings;
    Scope entry;
};
Result<Module> elaborate(std::string_view source);
}
