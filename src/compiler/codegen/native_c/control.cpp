#include "emitter.hpp"

namespace islang::native_c {
Result<Value> Function::exit(const Exit& transfer, Span span) {
    auto found = targets.find(transfer.target);
    if (found == targets.end())
        return Diag{DiagId::invalid_operation, span, "control transfer has no active target"};
    auto result = value(transfer.value, Use::immediate);
    if (!result || !result->reaches())
        return result;
    auto& target = found->second;
    const bool continuing = transfer.kind == ExitKind::continue_;
    if (!continuing)
        move(target.result, *result);
    cleanup(target.depth);
    if (continuing) {
        target.continued = true;
        line("goto " + target.repeat + ";");
    } else {
        target.used = true;
        line("goto " + target.exit + ";");
    }
    return never;
}

Result<Value> Function::branch(const Conditional& branch, CompentRef type, std::optional<Value> into) {
    auto condition = value(branch.condition, Use::immediate);
    if (!condition || !condition->reaches())
        return condition;
    auto destination = into ? *into : temporary(type, "branch");
    auto arm = [&](EntRef ref) -> Status {
        ++indent;
        enter();
        auto result = value_into(ref, destination);
        if (!result)
            return result.error();
        leave(result->reaches());
        --indent;
        return std::monostate{};
    };
    line("if (" + condition->text + ") {");
    if (auto status = arm(branch.consequent); !status)
        return status.error();
    line("} else {");
    if (auto status = arm(branch.alternative); !status)
        return status.error();
    line("}");
    return destination;
}

Result<Value> Function::loop(const While& loop, CompentRef type) {
    auto result = temporary(type, "loop_value");
    const auto repeat = fresh("continue");
    const auto done = fresh("break");
    if (loop.target)
        targets.emplace(*loop.target, Target{result, done, repeat, scopes.size()});
    line("while (true) {");
    ++indent;
    bool body_reachable = true;
    bool falls_through = false;
    if (loop.condition) {
        enter();
        auto condition = value(*loop.condition, Use::immediate);
        if (!condition)
            return condition.error();
        body_reachable = condition->reaches();
        leave(body_reachable);
        if (body_reachable) {
            line("if (!" + condition->text + ") {");
            ++indent;
            enter();
            auto alternative = value_into(loop.alternative, result);
            if (!alternative)
                return alternative.error();
            falls_through = alternative->reaches();
            leave(falls_through);
            if (falls_through)
                line("break;");
            --indent;
            line("}");
        }
    }
    if (body_reachable) {
        enter();
        auto body = value(loop.body, Use::immediate);
        if (!body)
            return body.error();
        if (body->reaches())
            discard(*body);
        leave(body->reaches());
    }
    if (loop.target && targets.at(*loop.target).continued)
        label(repeat);
    --indent;
    line("}");
    if (loop.target) {
        if (targets.at(*loop.target).used) {
            label(done);
            falls_through = true;
        }
        targets.erase(*loop.target);
    }
    return falls_through ? result : never;
}

Result<bool> Function::statement(const SemNode& node) {
    if (const auto* declaration = std::get_if<Declare>(&node)) {
        if (auto status = declare(*declaration); !status)
            return status.error();
        return !declaration->initial ||
               ctx.type_of_value(declaration->initial->id) != Compctx::never_type;
    }
    if (const auto* assignment = std::get_if<Assign>(&node)) {
        auto result = assign(*assignment, false);
        if (!result)
            return result.error();
        return result->reaches();
    }
    if (const auto* initial = std::get_if<Default>(&node)) {
        auto destination = place(initial->target);
        if (!destination)
            return destination.error();
        if (destination->initialized == "NULL")
            return Diag{DiagId::invalid_operation, initial->target.span,
                        "default initializer requires a stored field"};
        line("if (!*(" + destination->initialized + ")) {");
        ++indent;
        enter();
        auto result = assign({initial->target, initial->source, true}, false);
        if (!result)
            return result.error();
        leave(result->reaches());
        --indent;
        line("}");
        return true;
    }
    if (const auto* finish = std::get_if<Finish>(&node)) {
        auto destination = place(finish->instance);
        if (!destination)
            return destination.error();
        mark_initialized(finish->instance.id, true);
        return true;
    }
    auto result = value(std::get<DoStmt>(node).value, Use::immediate);
    if (!result)
        return result.error();
    if (result->reaches())
        discard(*result);
    return result->reaches();
}

Result<Value> Function::tree(const SemTree& tree, std::optional<Value> into) {
    auto result = into ? *into : temporary(tree.result, "scope_value");
    if (tree.done_target)
        targets.emplace(*tree.done_target, Target{result, fresh("done"), {}, scopes.size()});
    line("{");
    ++indent;
    enter();
    bool reachable = true;
    for (const auto& step : tree.statements) {
        auto state = statement(step);
        if (!state)
            return state.error();
        reachable = *state;
        if (!reachable)
            break;
    }
    if (reachable && tree.tail) {
        auto tail = value_into(*tree.tail, result);
        if (!tail)
            return tail.error();
        reachable = tail->reaches();
    }
    leave(reachable);
    --indent;
    line("}");
    if (tree.done_target) {
        const auto target = targets.extract(*tree.done_target);
        if (target.mapped().used) {
            label(target.mapped().exit);
            reachable = true;
        }
    }
    return reachable ? result : never;
}

void Function::write_function(std::string_view signature, std::ostream& out) {
    out << signature << " {\n" << body.str() << "}\n\n";
}

Status Function::write(CompentRef id, std::ostream& out) {
    current_function = id;
    const auto& fn = std::get<Fn>(ctx[id]);
    const auto& signature = type_as<FnType>(ctx[fn.signature]);
    const auto declaration = program.signature(id);
    const auto& captures = program.captures.at(id);
    if (!captures.empty()) {
        const auto env = program.environment(id);
        line(env + " *isc_environment = (" + env + " *)isc_owner;");
    } else if (program.takes_environment(id)) {
        line("(void)isc_owner;");
    }
    if (fn.builtin == BuiltinFn::assert_) {
        program.runtime.require(Support::assertion);
        line("isc_assert(" + program.argument(fn, 0) + ");");
        write_function(declaration, out);
        return std::monostate{};
    }
    if (!fn.body)
        return Diag{DiagId::invalid_operation, {}, "cannot project an incomplete fn"};
    auto result = temporary(signature.result, "result", false);
    if (fn.return_target)
        targets.emplace(*fn.return_target, Target{result, fresh("return"), {}, scopes.size()});
    for (auto capture : captures) {
        auto cell = "isc_environment->region" + number(capture);
        auto type = ctx.region_of(capture)->type;
        remember(capture, Local{{type, cell + "->value", "&" + cell + "->owner",
                                "&" + cell + "->initialized"}, cell});
    }
    for (std::size_t i = 0; i < fn.parameters.size(); ++i) {
        if (auto status = declare({{fn.parameters[i], fn.body->span}, {}}, program.argument(fn, i));
            !status)
            return status;
    }
    auto natural = value_into(*fn.body, result);
    if (!natural)
        return natural.error();
    bool may_return = natural->reaches();
    if (fn.return_target) {
        const auto& target = targets.at(*fn.return_target);
        if (target.used) {
            label(target.exit);
            may_return = true;
        }
    }
    if (may_return) {
        cleanup(0);
        line(signature.result == Compctx::unit ? "return;" : "return " + result.text + ";");
    } else {
        program.runtime.require(Support::trap);
        line("isc_trap(\"unreachable code executed\");");
    }
    write_function(declaration, out);
    return std::monostate{};
}

Status Function::entry(const SemTree& program_tree, std::ostream& out) {
    auto result = tree(program_tree);
    if (!result)
        return result.error();
    if (result->reaches()) {
        line(types.print_value(result->type, result->text));
        line("putchar('\\n');");
        cleanup(0);
        line("return 0;");
    } else {
        program.runtime.require(Support::trap);
        line("isc_trap(\"unreachable code executed\");");
    }
    write_function("int main(void)", out);
    return std::monostate{};
}
} // namespace islang::native_c
