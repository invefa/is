#include "syntax/parser.hpp"
#include "semantic/elaborate.hpp"
#include <iostream>

using namespace islang;

bool semantic_error(std::string_view source, DiagnosticCode expected) {
    auto tree = parse(source);
    if (!tree) return false;
    auto result = elaborate(*tree);
    return !result && result.error().code == expected;
}

bool block_shape() {
    auto parsed = parse(std::string("{ 1; (2 + 3 * unresolved) }"));
    if (!parsed) return false;
    const auto& tree = *parsed;
    if (!tree.root.tail) return false;
    auto block = std::get_if<syntax::Block>(&tree[*tree.root.tail].form);
    if (!block || block->statements.size() != 1 || !block->tail) return false;
    auto group = std::get_if<syntax::Group>(&tree[*block->tail].form);
    if (!group || !group->inner) return false;
    auto sum = std::get_if<syntax::Binary>(&tree[*group->inner].form);
    if (!sum || sum->op != '+') return false;
    auto product = std::get_if<syntax::Binary>(&tree[sum->rhs].form);
    if (!product || product->op != '*') return false;
    auto path = std::get_if<syntax::Path>(&tree[product->rhs].form);
    return path && path->names.front().text == "unresolved" &&
           path->names.front().span.begin == 14 && path->names.front().span.end == 24;
}

int main() {
    if (!block_shape()) { std::cerr << "Unexpected syntax tree\n"; return 1; }
    if (!semantic_error("use a = absent;", DiagnosticCode::unknown_name) ||
        !semantic_error("use a = 1; use a = 2;", DiagnosticCode::duplicate_binding) ||
        !semantic_error("2147483648", DiagnosticCode::invalid_literal) ||
        !semantic_error("1 = 2;", DiagnosticCode::invalid_operation) ||
        !semantic_error("struct { 1; }", DiagnosticCode::invalid_operation)) {
        std::cerr << "Semantic error rejected at wrong stage\n";
        return 1;
    }
    if (parse("{ (1 + 2 }") || parse("use a = ;") || !parse("{ let:i32 }")) return 1;
}
