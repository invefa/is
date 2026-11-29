#include "compiler/compiler.hpp"
#include <iostream>

int main() {
    using namespace islang;
    auto artifact = compile("struct S { static mut x:i32 = 40 }; S::x = S::x + 2; S::x");
    if (!artifact)
        return 1;
    for (int invocation = 0; invocation < 2; ++invocation) {
        auto result = execute(*artifact);
        auto value  = std::get_if<std::int32_t>(&result);
        if (!value || *value != 42)
            return 1;
    }
    // Execution state from the previous artifact must not initialize this slot.
    Artifact uninitialized{{1, {{Opcode::load, 0, {3, 4}}, {Opcode::ret_i32, 0, {4, 4}}}}, {}};
    auto     result = execute(uninitialized);
    auto     error  = std::get_if<Diag>(&result);
    if (!error || error->span.begin != 3 || error->span.end != 4) {
        std::cerr << "Expected a trap at the uninitialized load\n";
        return 1;
    }

    // The callee has no operands. A malformed drop must not consume the caller's value.
    Artifact isolated{
        {0, {{Opcode::constant, 42, {}}, {Opcode::call, 0, {}}, {Opcode::ret_i32, 0, {}}}},
        {{0, {{Opcode::drop, 0, {5, 6}}, {Opcode::ret_unit, 0, {}}}}}};
    result = execute(isolated);
    error  = std::get_if<Diag>(&result);
    if (!error || error->span.begin != 5 || error->message != "missing value for drop") {
        std::cerr << "Expected a trap at the callee's empty operand stack\n";
        return 1;
    }

    Artifact indexed_scalar{{0, {{Opcode::constant, 5, {}}, {Opcode::constant, 0, {}},
                                 {Opcode::array_get, 0, {7, 8}}}}};
    result = execute(indexed_scalar);
    error = std::get_if<Diag>(&result);
    if (!error || error->span.begin != 7 || error->message != "expected array operand")
        return 1;
}
