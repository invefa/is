#include "compiler/check.hpp"
#include "compiler/codegen/codegen.hpp"
#include "compiler/project/project.hpp"
#include "compiler/parser/parser.hpp"
#include "compiler/source/sources.hpp"
#include "vm/vm.hpp"
#include <iostream>

using namespace islang;

bool semantic_error(std::string_view source, DiagId expected) {
    auto parsent = parse(source);
    if (!parsent)
        return false;
    auto result = elaborate(*parsent);
    return !result && result.error().code == expected;
}

bool module_check() {
    const Sources sources("use unfinished = ; use unresolved = absent; use healthy = 42;", {}, true);
    const auto strict = check_module(sources);
    if (strict.module || strict.trace || strict.parse_errors.empty() || !strict.semantic_errors.empty() ||
        strict.first_error() != &strict.parse_errors.front())
        return false;

    const auto recovered = check_module(sources, {.mode = CheckMode::recovery, .trace = true});
    return recovered.module && recovered.trace && !recovered.parse_errors.empty() &&
           recovered.first_error() == &recovered.parse_errors.front() &&
           recovered.semantic_errors.size() == 1 && recovered.semantic_errors.front().code == DiagId::unknown_name &&
           recovered.module->bindings.size() == 1 && recovered.module->bindings.front().name == "healthy";
}

bool block_shape() {
    auto parsed = parse(std::string("{ 1; (2 + 3 * unresolved) }"));
    if (!parsed)
        return false;
    const auto& parsent = *parsed;
    if (!parsent.root.tail)
        return false;
    auto block = std::get_if<parser::Scope>(&parsent[*parsent.root.tail].as);
    if (!block || block->statements.size() != 1 || !block->tail)
        return false;
    auto group = std::get_if<parser::Group>(&parsent[*block->tail].as);
    if (!group || !group->inner)
        return false;
    auto sum = std::get_if<parser::Binary>(&parsent[*group->inner].as);
    if (!sum || sum->op != "+")
        return false;
    auto product = std::get_if<parser::Binary>(&parsent[sum->rhs].as);
    if (!product || product->op != "*")
        return false;
    auto name = std::get_if<parser::Name>(&parsent[product->rhs].as);
    return name && name->text == "unresolved" && name->span.begin == 14 && name->span.end == 24;
}

bool compent_shape() {
    auto parsed = parse("use flag = true; use n = !flag; n");
    if (!parsed)
        return false;
    auto module = elaborate(*parsed);
    if (!module || module->bindings.size() != 2 || !module->entry.tail)
        return false;

    const auto& ctx     = module->ctx;
    auto        literal = std::get_if<Literal>(&ctx[module->bindings.front().target]);
    auto        expr    = std::get_if<Expr>(&ctx[module->entry.tail->id]);
    return literal && std::holds_alternative<bool>(literal->value) && expr &&
           expr->type == Compctx::bool_type && std::holds_alternative<Comparison>(expr->as);
}

bool enum_compents() {
    auto parsed = parse("use E = enum { empty, number(i32), flag(bool) }; use Variant = E::flag;");
    if (!parsed)
        return false;
    auto module = elaborate(*parsed);
    if (!module || module->bindings.size() != 2)
        return false;

    auto owner   = module->bindings[0].target;
    auto variant = std::get_if<EnumVariant>(&module->ctx[module->bindings[1].target]);
    return variant && variant->owner == owner && variant->index == 2 &&
           variant->payload == Compctx::bool_type;
}

bool project_and_codegen() {
    auto parsed = parse("if(true) 40 + 2 else 0");
    if (!parsed)
        return false;
    auto module = elaborate(*parsed);
    if (!module)
        return false;
    auto lir = project(module->entry, module->ctx, {0, 0});
    if (!lir)
        return false;

    const auto& blocks = lir->entry.blocks;
    if (blocks.size() != 4 || !blocks.front().terminator)
        return false;
    const auto& terminator = *blocks.front().terminator;
    const auto* branch = std::get_if<lir::Branch>(&terminator.op);
    if (!branch || branch->consequent != blocks[1].id || branch->alternative != blocks[2].id)
        return false;

    auto returns = [](const lir::Module& input, std::int32_t expected) {
        auto artifact = codegen(input);
        if (!artifact)
            return false;
        auto result = execute(*artifact);
        const auto* number = std::get_if<std::int32_t>(&result);
        return number && *number == expected;
    };
    if (!returns(*lir, 42))
        return false;

    // A backend must preserve both destinations even when the true block does not follow the branch.
    auto reordered = *lir;
    std::swap(reordered.entry.blocks[1], reordered.entry.blocks[2]);
    if (!returns(reordered, 42))
        return false;
    reordered.entry.blocks.front().code.front().op = lir::Push{false};
    if (!returns(reordered, 0))
        return false;

    auto invalid = *lir;
    auto& target = std::get<lir::Branch>(invalid.entry.blocks.front().terminator->op).alternative;
    target = lir::BlockId{invalid.entry.blocks.size()};
    auto rejected = codegen(invalid);
    if (rejected || rejected.error().span.begin != terminator.span.begin)
        return false;
    invalid = *lir;
    invalid.entry.blocks.back().terminator.reset();
    return !codegen(invalid);
}

int main() {
    if (!module_check()) {
        std::cerr << "Unexpected strict or recovered module check\n";
        return 1;
    }
    if (!compent_shape()) {
        std::cerr << "Unexpected literal or expr compent\n";
        return 1;
    }
    if (!enum_compents()) {
        std::cerr << "Unexpected enum variant identity or payload\n";
        return 1;
    }
    if (!project_and_codegen()) {
        std::cerr << "Unexpected LIR jump or ISVM encoding\n";
        return 1;
    }
    if (!block_shape()) {
        std::cerr << "Unexpected syntax parsent\n";
        return 1;
    }
    if (!semantic_error("use a = absent;", DiagId::unknown_name) ||
        !semantic_error("space { use a = 1; use a = 2; };", DiagId::duplicate_binding) ||
        !semantic_error("2147483648", DiagId::invalid_literal) ||
        !semantic_error("1 = 2;", DiagId::invalid_operation) ||
        !semantic_error("struct { 1; }", DiagId::invalid_operation))
    {
        std::cerr << "Semantic error rejected at wrong stage\n";
        return 1;
    }
    if (parse("{ (1 + 2 }") || parse("use a = ;") || !parse("{ let:i32 }"))
        return 1;
}
