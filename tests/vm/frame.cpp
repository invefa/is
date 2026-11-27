#include "compiler/compiler.hpp"
#include <iostream>

int main() {
    using namespace islang;
    auto program = compile("use x = let mut:i32 = 40; x = x + 2; x");
    if (!program)
        return 1;
    for (int invocation = 0; invocation < 2; ++invocation) {
        auto result = execute(*program);
        auto value  = std::get_if<std::int32_t>(&result);
        if (!value || *value != 42)
            return 1;
    }
    // Execution state from the previous program must not initialize this slot.
    Program uninitialized{{1, {{Opcode::load, 0, {3, 4}}, {Opcode::ret_i32, 0, {4, 4}}}}, {}};
    auto    result = execute(uninitialized);
    auto    error  = std::get_if<Diagnostic>(&result);
    if (!error || error->span.begin != 3 || error->span.end != 4) {
        std::cerr << "Expected a trap at the uninitialized load\n";
        return 1;
    }

    // The callee has no operands. A malformed drop must not consume the caller's value.
    Program isolated{
        {0, {{Opcode::constant, 42, {}}, {Opcode::call, 0, {}}, {Opcode::ret_i32, 0, {}}}},
        {{0, {{Opcode::drop, 0, {5, 6}}, {Opcode::ret_unit, 0, {}}}}}};
    result = execute(isolated);
    error  = std::get_if<Diagnostic>(&result);
    if (!error || error->span.begin != 5 || error->message != "missing value for drop") {
        std::cerr << "Expected a trap at the callee's empty operand stack\n";
        return 1;
    }
}
