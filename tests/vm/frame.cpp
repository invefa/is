#include "semantic/frontend.hpp"
#include <iostream>

int main() {
    using namespace islang;
    auto program = compile("use x = let mut:i32 = 40; x = x + 2; x");
    if (!program) return 1;
    for (int invocation = 0; invocation < 2; ++invocation) {
        auto result = execute(*program);
        auto value = std::get_if<std::int32_t>(&result);
        if (!value || *value != 42) return 1;
    }
    // Execution state from the previous program must not initialize this slot.
    Program uninitialized{1, {{Opcode::load, 0, {3, 4}}, {Opcode::ret_i32, 0, {4, 4}}}};
    auto result = execute(uninitialized);
    auto error = std::get_if<Diagnostic>(&result);
    if (!error || error->span.begin != 3 || error->span.end != 4) {
        std::cerr << "Expected a trap at the uninitialized load\n";
        return 1;
    }
}
