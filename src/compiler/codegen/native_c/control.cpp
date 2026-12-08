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
    if (cleanup_error)
        return *cleanup_error;
    if (continuing) {
        target.continued = true;
        line("goto " + target.repeat + ";");
    } else {
        target.used = true;
        line("goto " + target.exit + ";");
    }
    return never;
}

Result<Value> Function::branch(const Conditional& branch, CompentRef type, std::optional<Value> into,
                               Sink sink) {
    auto condition = value(branch.condition, Use::immediate);
    if (!condition || !condition->reaches())
        return condition;
    auto destination = sink != Sink::store ? Value{} : into ? *into : temporary(type, "branch");
    bool reachable = false;
    auto arm = [&](EntRef ref) -> Status {
        enter();
        auto result = sink == Sink::store ? value_into(ref, destination, Boundary::existing) :
                                            consume(ref, sink, Boundary::existing);
        if (!result)
            return result.error();
        reachable |= result->reaches();
        leave(result->reaches());
        return std::monostate{};
    };
    open_block("if (" + condition->text + ") {");
    const auto* current = &branch;
    for (;;) {
        if (auto status = arm(current->consequent); !status)
            return status.error();
        const auto* expr = std::get_if<Expr>(&ctx[current->alternative.id]);
        const auto* next = expr && expr->type == type ? std::get_if<Conditional>(&expr->as) : nullptr;
        if (!next || next->operation != LogicalOperator::none || boolean_result(*next) ||
            !inline_condition(next->condition.id))
            break;
        auto test = value(next->condition, Use::immediate);
        if (!test)
            return test.error();
        next_block("} else if (" + test->text + ") {");
        current = next;
    }
    auto empty_unit = [&](auto&& self, CompentRef id) -> bool {
        if (id == Compctx::unit)
            return true;
        const auto* scope = std::get_if<Scope>(&ctx[id]);
        return scope && scope->body.result == Compctx::unit && !scope->body.done_target && scope->body.statements.empty() &&
            (!scope->body.tail || self(self, scope->body.tail->id));
    };
    if (sink == Sink::store && type == Compctx::unit && empty_unit(empty_unit, current->alternative.id)) {
        close_block();
        return destination;
    }
    next_block("} else {");
    if (auto status = arm(current->alternative); !status)
        return status.error();
    close_block();
    return reachable ? destination : never;
}

Result<Value> Function::loop(const While& loop, CompentRef type) {
    auto result = temporary(type, "loop_value");
    const auto repeat = fresh("continue");
    const auto done = fresh("break");
    if (loop.target)
        targets.emplace(*loop.target, Target{result, done, repeat, scopes.size()});
    open_block("while (true) {");
    bool body_reachable = true;
    bool falls_through = false;
    if (loop.condition) {
        enter();
        auto condition = value(*loop.condition, Use::immediate);
        if (!condition)
            return condition.error();
        body_reachable = condition->reaches();
        if (body_reachable && condition->deferred && !scopes.back().cleanup.empty())
            condition = computed(condition->type, condition->text);
        leave(body_reachable);
        if (body_reachable) {
            open_block("if (!" + condition->at_least(Precedence::unary) + ") {");
            enter();
            auto alternative = value_into(loop.alternative, result, Boundary::existing);
            if (!alternative)
                return alternative.error();
            falls_through = alternative->reaches();
            leave(falls_through);
            if (falls_through)
                line("break;");
            close_block();
        }
    }
    if (body_reachable) {
        enter();
        // A while condition is evaluated in the C loop block before the body.
        auto body = value(loop.body, Use::immediate,
                          loop.condition ? Boundary::automatic : Boundary::existing);
        if (!body)
            return body.error();
        if (body->reaches())
            discard(*body);
        leave(body->reaches());
    }
    if (loop.target && targets.at(*loop.target).continued)
        label(repeat);
    close_block();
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
        open_block("{", false);
        enter();
        auto result = assign(*assignment, false);
        if (!result)
            return result.error();
        leave(result->reaches());
        close_block();
        return result->reaches();
    }
    if (const auto* initial = std::get_if<Default>(&node)) {
        const auto mode = program.checked.defaults.at(initial);
        if (mode == DefaultInit::skip)
            return true;
        if (mode == DefaultInit::initialize)
            return statement(Assign{initial->target, initial->source, true});
        const auto local = locals.find(initial->target.id);
        if (local == locals.end() || local->second.default_flag.empty())
            return Diag{DiagId::invalid_operation, initial->target.span,
                        "default initializer requires a stored field"};
        open_block("if (!" + local->second.default_flag + ") {");
        enter();
        auto result = assign({initial->target, initial->source, true}, false);
        if (!result)
            return result.error();
        leave(result->reaches());
        close_block();
        return true;
    }
    if (std::holds_alternative<Finish>(node))
        return true;
    if (const auto* action = std::get_if<Defer>(&node)) {
        scopes.back().cleanup.push_back({{}, {}, action->value});
        return true;
    }
    const auto ref = std::get<DoStmt>(node).value;
    const auto* expr = std::get_if<Expr>(&ctx[ref.id]);
    const auto* op = expr ? std::get_if<Update>(&expr->as) : nullptr;
    open_block("{", false);
    enter();
    auto result = op ? update(*op, ref.span, false) : value(ref, Use::immediate);
    if (!result)
        return result.error();
    if (result->reaches())
        discard(*result);
    leave(result->reaches());
    close_block();
    return result->reaches();
}

bool Function::alias_match_subject(const SemNode& node) {
    const auto* declaration = std::get_if<Declare>(&node);
    if (!declaration || !declaration->initial || declaration->components ||
        program.addressed.contains(declaration->region.id) || program.boxed.contains(declaration->region.id))
        return false;
    const auto source = read_source(*declaration->initial).id;
    const auto* region = std::get_if<Region>(&ctx[source]);
    const auto local = locals.find(source);
    if (!region || region->access != RegionAccess::immutable || local == locals.end() ||
        !stable_local(source) || types.managed(region->type))
        return false;
    remember(declaration->region.id, local->second);
    return true;
}

Result<Value> Function::tree(const SemTree& tree, std::optional<Value> into, Boundary boundary,
                             Sink sink, bool match) {
    const bool literal_tail = sink == Sink::store && !into && !tree.done_target && tree.tail &&
        std::holds_alternative<Literal>(ctx[tree.tail->id]);
    auto result = sink != Sink::store || literal_tail ? Value{} :
        into ? *into : temporary(tree.result, "scope_value");
    if (tree.done_target)
        targets.emplace(*tree.done_target, Target{result, fresh("done"), {}, scopes.size()});
    const bool own_block = boundary == Boundary::automatic;
    if (own_block)
        open_block("{", false);
    // Keep the semantic scope even if the generated C shares its parent's braces.
    enter();
    bool reachable = true;
    for (const auto& step : tree.statements) {
        if (match && &step == &tree.statements.front() && alias_match_subject(step))
            continue;
        auto state = statement(step);
        if (!state)
            return state.error();
        reachable = *state;
        if (!reachable)
            break;
    }
    std::optional<Value> assertion;
    if (reachable && tree.tail) {
        // The assertion belongs after the scope's cleanup. Keep only its bool
        // alive when it cannot be consumed directly at the tail.
        const bool pending = sink == Sink::assertion && !scopes.back().cleanup.empty();
        auto tail = literal_tail || pending ? value(*tree.tail, Use::stored) : sink == Sink::store ?
            value_into(*tree.tail, result, Boundary::existing) :
            consume(*tree.tail, sink, Boundary::existing);
        if (!tail)
            return tail.error();
        reachable = tail->reaches();
        if (literal_tail)
            result = std::move(*tail);
        if (pending && reachable)
            assertion = *tail;
    }
    leave(reachable);
    if (cleanup_error)
        return *cleanup_error;
    if (assertion) {
        program.runtime.require(Support::assertion);
        line("isc_assert(" + assertion->text + ");");
    }
    if (own_block)
        close_block();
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
    out << signature << " {\n";
    std::size_t depth = 1;
    for (const auto& entry : body) {
        if (entry.kind == Line::omitted)
            continue;
        if (entry.kind == Line::label) {
            out << entry.code << '\n';
            continue;
        }
        if (entry.kind == Line::close || entry.kind == Line::next)
            --depth;
        const std::string prefix(depth * 4, ' ');
        std::string_view text = entry.code;
        for (auto end = text.find('\n'); end != std::string_view::npos; end = text.find('\n')) {
            out << prefix << text.substr(0, end) << '\n';
            text.remove_prefix(end + 1);
        }
        out << prefix << text << '\n';
        if (entry.kind == Line::open || entry.kind == Line::next)
            ++depth;
    }
    out << "}\n\n";
}

Status Function::write(CompentRef id, std::ostream& out) {
    current_function = id;
    const auto& fn = std::get<Fn>(ctx[id]);
    const auto& signature = type_as<FnType>(ctx[fn.signature]);
    const auto declaration = program.signature(id);
    const auto& captures = program.captures.at(id);
    const bool borrowed = program.borrows_captures(id);
    if (!captures.empty() && !borrowed) {
        const auto env_type = program.env_type(id);
        line(env_type + " *isc_env = (" + env_type + " *)isc_owner;");
    } else if (program.takes_env(id)) {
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
    const bool direct_result = !fn.return_target && signature.result != Compctx::unit &&
                               signature.result != Compctx::never_type && !types.managed(signature.result);
    auto result = direct_result ? Value{} : temporary(signature.result, "result", false);
    if (fn.return_target)
        targets.emplace(*fn.return_target, Target{result, fresh("return"), {}, scopes.size()});
    for (auto capture : captures) {
        auto type = ctx.region_of(capture)->type;
        if (borrowed && !program.boxed.contains(capture)) {
            auto argument = program.capture_argument(capture);
            remember(capture, Local{{type, "(*" + argument + ")", "NULL", {}, true}, {}});
        } else {
            auto cell = borrowed ? program.capture_argument(capture) : "isc_env->region" + number(capture);
            remember(capture, Local{{type, cell + "->value", "&" + cell + "->owner"}, cell});
        }
    }
    for (std::size_t i = 0; i < fn.parameters.size(); ++i) {
        if (auto status = declare({{fn.parameters[i], fn.body->span}, {}}, program.argument(fn, i));
            !status)
            return status;
    }
    auto natural = direct_result ? consume(*fn.body, Sink::return_, Boundary::existing) :
                                   value_into(*fn.body, result, Boundary::existing);
    if (!natural)
        return natural.error();
    if (direct_result) {
        if (cleanup_error)
            return *cleanup_error;
        write_function(declaration, out);
        return std::monostate{};
    }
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
        if (cleanup_error)
            return *cleanup_error;
        line(signature.result == Compctx::unit ? "return;" : "return " + result.text + ";");
    } else {
        program.runtime.require(Support::trap);
        line("isc_trap(\"unreachable code executed\");");
    }
    write_function(declaration, out);
    return std::monostate{};
}

Status Function::entry(const SemTree& program_tree, std::ostream& out) {
    auto result = tree(program_tree, {}, Boundary::existing);
    if (!result)
        return result.error();
    if (result->reaches()) {
        line(types.print_value(result->type, result->text));
        line("putchar('\\n');");
        cleanup(0);
        if (cleanup_error)
            return *cleanup_error;
        line("return 0;");
    } else {
        program.runtime.require(Support::trap);
        line("isc_trap(\"unreachable code executed\");");
    }
    write_function("int main(void)", out);
    return std::monostate{};
}
} // namespace islang::native_c
