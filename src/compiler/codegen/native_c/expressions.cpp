#include "emitter.hpp"

#include <algorithm>

namespace islang::native_c {
namespace {
Diag invalid(Span span, std::string message) {
    return {DiagId::invalid_operation, span, std::move(message)};
}
} // namespace

Result<Value> Function::fn_value(CompentRef id, Span span, Use use) {
    const auto& fn = std::get<Fn>(ctx[id]);
    const auto& captures = program.captures.at(id);
    std::string env_owner = "NULL";
    if (!captures.empty()) {
        program.runtime.require(Support::allocation);
        const auto env_type = program.env_type(id);
        const auto env = variable(env_type + " *", "env", "isc_allocate(sizeof(" + env_type + "))");
        line(env + "->owner = (IscOwner){1, isc_destroy_env" + number(id) + "};");
        for (auto region : captures) {
            auto local = locals.find(region);
            if (local == locals.end() || local->second.cell.empty())
                return invalid(span, "capture requires storage in the enclosing function");
            line(env + "->region" + number(region) + " = " + local->second.cell + ";");
            line("isc_retain(&" + local->second.cell + "->owner);");
        }
        env_owner = "&" + env + "->owner";
    }
    return computed(fn.signature, "(" + types.type(fn.signature) + "){ " + program.fn_name(id) +
        ", " + env_owner + " }", use);
}

bool Function::simple_value(CompentRef id) const {
    const auto& entity = ctx[id];
    if (std::holds_alternative<Literal>(entity) || std::holds_alternative<Region>(entity))
        return true;
    if (const auto* field = std::get_if<FieldPlace>(&entity))
        return ctx.region_of(id)->is_static || simple_value(field->base);
    if (const auto* expr = std::get_if<Expr>(&entity)) {
        if (const auto* read = std::get_if<Read>(&expr->as))
            return simple_value(read->region);
        if (const auto* length = std::get_if<Length>(&expr->as)) {
            auto type = ctx.type_of_value(length->operand.id);
            return type && has_type<Array>(ctx[types.underlying(*type)]) &&
                   simple_value(length->operand.id);
        }
    }
    return false;
}

bool Function::stable_local(CompentRef id) const {
    if (auto local = locals.find(id); local != locals.end())
        return local->second.place.owner == "NULL" && !local->second.place.indirect;
    if (const auto* field = std::get_if<FieldPlace>(&ctx[id]); field && !ctx.region_of(id)->is_static)
        return stable_local(field->base);
    if (const auto* index = std::get_if<ArrayIndex>(&ctx[id]); index && ctx.place_of(id) &&
        simple_value(index->index.id) && ctx.integer_value(index->index.id))
        return stable_local(index->base.id);
    if (const auto* expr = std::get_if<Expr>(&ctx[id]))
        if (const auto* read = std::get_if<Read>(&expr->as))
            return stable_local(read->region);
    return false;
}

Result<Value> Function::call(const FnCall& invocation, CompentRef type, Use use) {
    Value callable;
    std::string name;
    std::string arguments;
    const auto* concrete = std::get_if<Fn>(&ctx[invocation.callee.id]);
    if (concrete && (current_function == invocation.callee.id ||
                     program.captures.at(invocation.callee.id).empty())) {
        name = program.fn_name(invocation.callee.id);
        if (program.takes_env(invocation.callee.id))
            arguments = program.captures.at(invocation.callee.id).empty() ? "NULL" : "isc_owner";
    } else {
        // A local which cannot be reached by address or capture will still hold
        // the closure env on return. Only borrow it if argument evaluation is
        // also harmless; otherwise freeze the callee before evaluating arguments.
        const bool borrow = stable_local(invocation.callee.id) && std::ranges::all_of(
            invocation.arguments, [&](EntRef arg) { return simple_value(arg.id); });
        auto found = value(invocation.callee, borrow ? Use::initializer : Use::stored);
        if (!found || !found->reaches())
            return found;
        callable = *found;
        name = concrete ? program.fn_name(invocation.callee.id) : callable.text + ".call";
        arguments = callable.text + ".env";
    }

    std::vector<Value> parameters;
    auto simple_suffix = invocation.arguments.size();
    while (simple_suffix && simple_value(invocation.arguments[simple_suffix - 1].id))
        --simple_suffix;
    for (std::size_t index = 0; index < invocation.arguments.size(); ++index) {
        auto argument = invocation.arguments[index];
        const bool immediate = index >= simple_suffix || index + 1 == invocation.arguments.size();
        auto result = value(argument, immediate ? Use::immediate : Use::stored);
        if (!result || !result->reaches())
            return result;
        if (!arguments.empty())
            arguments += ", ";
        arguments += result->text;
        parameters.push_back(*result);
    }
    if (callable.owned || std::ranges::any_of(parameters, &Value::owned))
        use = Use::stored;
    auto result = computed(type, name + "(" + arguments + ")", use);
    if (result.reaches()) {
        for (auto parameter : parameters)
            if (parameter.owned)
                discard(parameter);
        if (callable.owned)
            discard(callable);
    } else {
        program.runtime.require(Support::trap);
        line("isc_trap(\"function with no normal result returned\");");
    }
    return result;
}

Result<Value> Function::slice(const SliceRange& range, CompentRef type, Span) {
    auto base = value(range.base);
    if (!base || !base->reaches())
        return base;
    auto base_type = types.underlying(base->type);
    const auto* array = type_if<Array>(&ctx[base_type]);
    std::string length = array ? number(static_cast<std::size_t>(array->extent)) : base->text + ".length";
    std::string lower = "0";
    std::string upper = length;
    if (range.lower) {
        auto bound = value(*range.lower);
        if (!bound || !bound->reaches())
            return bound;
        lower = "(uint64_t)" + bound->text;
    }
    if (range.upper) {
        auto bound = value(*range.upper);
        if (!bound || !bound->reaches())
            return bound;
        upper = "(uint64_t)" + bound->text;
    }
    program.runtime.require(Support::slice_bounds);
    line("isc_check_slice(" + lower + ", " + upper + ", " + length + ");");
    std::string data;
    std::string owner;
    if (array) {
        const auto snapshot_type = types.snapshot(base->type);
        auto snapshot = variable(snapshot_type + " *", "snapshot",
                                 "isc_allocate(sizeof(" + snapshot_type + "))");
        line(snapshot + "->owner.refs = 1;");
        if (types.managed(base->type))
            line(snapshot + "->owner.destroy = isc_destroy_snapshot" + number(base->type) + ";");
        move(Place{base->type, snapshot + "->value"}, *base);
        owner = "&" + snapshot + "->owner";
        data = snapshot + "->value.data";
    } else {
        data = base->text + ".data";
        owner = base->text + ".owner";
        line("isc_retain(" + owner + ");");
    }
    auto result = computed(type, "(" + types.type(type) + "){ " + data + " + (" + lower +
        "), (" + upper + ") - (" + lower + "), " + owner + " }");
    if (!array)
        discard(*base);
    return result;
}

Result<Value> Function::expression(const Expr& expr, Span span, Use use) {
    const auto& as = expr.as;
    if (const auto* read_expr = std::get_if<Read>(&as))
        return value({read_expr->region, span}, use);
    if (const auto* address = std::get_if<Address>(&as)) {
        auto target = place(address->place);
        if (!target)
            return target.error();
        if (target->type == Compctx::never_type)
            return never;
        if (target->owner != "NULL") {
            program.runtime.require(Support::allocation);
            line("isc_weak_retain(" + target->owner + ");");
        }
        auto result = computed(expr.type, "(" + types.type(expr.type) + "){ &(" + target->text + "), " +
            target->owner + ", " + target->union_size + " }");
        if (target->pointer)
            discard(*target->pointer);
        return result;
    }
    if (const auto* binary = std::get_if<BinaryExpr>(&as)) {
        const bool inline_left = std::holds_alternative<Literal>(ctx[binary->rhs.id]) ||
            (simple_value(binary->lhs.id) && simple_value(binary->rhs.id));
        auto lhs = value(binary->lhs, inline_left ? Use::immediate : Use::stored);
        if (!lhs || !lhs->reaches())
            return lhs;
        auto rhs = value(binary->rhs, Use::immediate);
        if (!rhs || !rhs->reaches())
            return rhs;
        return computed(expr.type, arithmetic(program.runtime, binary->op, ctx.basetype_kind(lhs->type),
                                              lhs->text, rhs->text), use);
    }
    if (const auto* compare = std::get_if<Comparison>(&as)) {
        const bool inline_left = std::holds_alternative<Literal>(ctx[compare->rhs.id]) ||
            (simple_value(compare->lhs.id) && simple_value(compare->rhs.id));
        auto lhs = value(compare->lhs, inline_left ? Use::immediate : Use::stored);
        if (!lhs || !lhs->reaches())
            return lhs;
        auto rhs = value(compare->rhs, Use::immediate);
        if (!rhs || !rhs->reaches())
            return rhs;
        return computed(expr.type, comparison(program.runtime, compare->relation, ctx.basetype_kind(lhs->type),
                                               lhs->text, rhs->text), use);
    }
    if (const auto* stride = std::get_if<SpanStride>(&as)) {
        auto high = value(stride->high);
        if (!high || !high->reaches())
            return high;
        auto low = value(stride->low, Use::immediate);
        if (!low || !low->reaches())
            return low;
        return computed(expr.type, "(((uint64_t)" + high->text + " - (uint64_t)" + low->text +
                        ") % UINT64_C(" + number(stride->stride) + ") == 0)", use);
    }
    if (const auto* assignment = std::get_if<Assign>(&as))
        return assign(*assignment, true);
    if (const auto* assignment = std::get_if<AssignmentExpr>(&as))
        return tree(assignment->program);
    if (const auto* op = std::get_if<Update>(&as))
        return update(*op, span);
    if (const auto* conditional = std::get_if<Conditional>(&as))
        return branch(*conditional, expr.type);
    if (const auto* match = std::get_if<Match>(&as))
        return tree(match->program);
    if (const auto* repeated = std::get_if<While>(&as))
        return loop(*repeated, expr.type);
    if (const auto* transfer = std::get_if<Exit>(&as))
        return exit(*transfer, span);
    if (const auto* invoke = std::get_if<FnCall>(&as))
        return call(*invoke, expr.type, use);
    if (const auto* range = std::get_if<SliceRange>(&as))
        return slice(*range, expr.type, span);
    if (const auto* length = std::get_if<Length>(&as)) {
        const auto type = ctx.type_of_value(length->operand.id);
        const auto* array = type ? type_if<Array>(&ctx[types.underlying(*type)]) : nullptr;
        if (array && simple_value(length->operand.id))
            return Value{expr.type, "UINT64_C(" + number(array->extent) + ")"};
        auto operand = value(length->operand, array ? Use::immediate : Use::stored);
        if (!operand || !operand->reaches())
            return operand;
        if (array) {
            discard(*operand);
            return Value{expr.type, "UINT64_C(" + number(array->extent) + ")"};
        }
        auto result = computed(expr.type, operand->text + ".length");
        discard(*operand);
        return result;
    }
    if (const auto* component = std::get_if<EnumComponent>(&as)) {
        auto subject = value(component->subject, Use::immediate);
        if (!subject || !subject->reaches())
            return subject;
        auto selected = component->tag
            ? (types.tag_only(subject->type) ? "(uint64_t)" + subject->text
                                           : "((uint64_t)" + subject->text + ".tag - UINT64_C(1))")
            : subject->text + ".payload." + types.payload(expr.type);
        auto result = computed(expr.type, std::move(selected), subject->owned ? Use::stored : use, true);
        if (subject->owned)
            discard(*subject);
        return result;
    }
    if (const auto* assertion = std::get_if<Assert>(&as)) {
        auto condition = value(assertion->condition, Use::immediate);
        if (!condition || !condition->reaches())
            return condition;
        program.runtime.require(Support::assertion);
        line("isc_assert(" + condition->text + ");");
        return Value{};
    }
    return invalid(span, "C projection cannot lower this expression");
}

Result<Value> Function::aggregate(CompentRef type, std::span<const Initializer> inputs, Use use,
                                  std::optional<std::size_t> tag) {
    // C does not order initializer expressions. Emit earlier nonliteral inputs in
    // separate statements, including reads that a later input could invalidate.
    auto trailing = inputs.size();
    while (trailing && std::holds_alternative<Literal>(ctx[inputs[trailing - 1].input.id]))
        --trailing;

    std::vector<std::string> entries;
    if (tag)
        entries.push_back(".tag = " + number(*tag));
    std::vector<Value> owned;
    for (std::size_t index = 0; index < inputs.size(); ++index) {
        const auto& [designator, input] = inputs[index];
        auto part = value(input, index + 1 >= trailing ? Use::immediate : Use::stored);
        if (!part || !part->reaches())
            return part;
        if (part->type == Compctx::unit)
            continue;
        entries.push_back(designator + " = " + part->text);
        if (part->owned)
            owned.push_back(*part);
    }
    std::string initializer;
    if (entries.empty()) {
        initializer = "{0}";
    } else if (entries.size() == 1 && entries.front().find('\n') == std::string::npos) {
        initializer = '{' + entries.front() + '}';
    } else {
        initializer = "{\n";
        for (const auto& entry : entries) {
            initializer += "    ";
            for (char ch : entry) {
                initializer += ch;
                if (ch == '\n')
                    initializer += "    ";
            }
            initializer += ",\n";
        }
        initializer += '}';
    }
    auto result = computed(type, "(" + types.type(type) + ")" + initializer,
                           owned.empty() ? use : Use::stored);
    if (result.deferred)
        result.initializer = std::move(initializer);
    for (auto part : owned)
        clear(part);
    return result;
}

Result<Value> Function::value(EntRef ref, Use use) {
    const auto& compent = ctx[ref.id];
    if (const auto* literal = std::get_if<Literal>(&compent))
        return Value{*ctx.type_of_value(ref.id), scalar(program.runtime, literal->value)};
    if (has_type<Unit>(compent))
        return Value{};
    if (std::holds_alternative<Fn>(compent))
        return fn_value(ref.id, ref.span, use == Use::initializer ? use : Use::stored);
    if (const auto* expr = std::get_if<Expr>(&compent))
        return expression(*expr, ref.span, use);
    if (const auto* scope = std::get_if<Scope>(&compent))
        return tree(scope->body);
    if (const auto* init = std::get_if<InstanceInit>(&compent))
        return tree(init->program);
    if (const auto* index = std::get_if<ArrayIndex>(&compent))
        return subscript(*index, ref.span, use);

    if (const auto* init = std::get_if<ArrayInit>(&compent)) {
        if (init->program)
            return tree(*init->program);
        std::vector<Initializer> inputs;
        for (std::size_t i = 0; i < init->elements.size(); ++i)
            inputs.push_back({".data[" + number(i) + "]", init->elements[i]});
        return aggregate(init->type, inputs, use);
    }
    if (const auto* init = std::get_if<TupleInit>(&compent)) {
        std::vector<Initializer> inputs;
        for (std::size_t i = 0; i < init->parts.size(); ++i)
            inputs.push_back({"." + types.field(init->type, i), init->parts[i]});
        return aggregate(init->type, inputs, use);
    }
    if (const auto* init = std::get_if<StructInit>(&compent)) {
        std::vector<Initializer> inputs;
        const auto& structure = type_as<Struct>(ctx[init->type]);
        for (std::size_t i = 0; i < structure.fields.size(); ++i) {
            auto field = structure.fields[i];
            auto initial = ctx.field_initializer(field, init->arguments, i, ref.span);
            if (!initial)
                return invalid(ref.span, "struct value requires every field to be initialized");
            inputs.push_back({"." + types.field(init->type, i), *initial});
        }
        return aggregate(init->type, inputs, use);
    }
    if (const auto* init = std::get_if<EnumInit>(&compent)) {
        const auto& variant = std::get<EnumVariant>(ctx[init->variant]);
        if (types.tag_only(variant.owner)) {
            if (init->payload) {
                auto payload = value(*init->payload);
                if (!payload || !payload->reaches())
                    return payload;
                discard(*payload);
            }
            return Value{variant.owner, types.enumerator(variant.owner, variant.index)};
        }
        const auto tag = Types::stored_tag(variant.index);
        if (init->payload) {
            const Initializer payload{".payload." + types.payload(variant.payload), *init->payload};
            return aggregate(variant.owner, std::span(&payload, 1), use, tag);
        }
        return aggregate(variant.owner, {}, use, tag);
    }
    if (const auto* init = std::get_if<UnionInit>(&compent)) {
        auto result = computed(init->type, "(" + types.type(init->type) + "){0}",
                               init->initial ? Use::stored : use);
        if (init->initial) {
            auto part = value(*init->initial);
            if (!part || !part->reaches())
                return part;
            auto payload = computed(part->type, part->text);
            program.runtime.require(Support::union_write);
            line("isc_union_write(&" + result.text + ".data, &" + payload.text + ", sizeof " +
                payload.text + ", &" + result.text + ".initialized);");
        }
        return result;
    }
    if (const auto* member = std::get_if<UnionMember>(&compent); member && !ctx.place_of(ref.id)) {
        auto base = value(member->base);
        if (!base || !base->reaches())
            return base;
        const auto type = ctx.region_of(member->member)->type;
        return union_read({type, base->text + ".data", "NULL",
                           "&" + base->text + ".initialized"});
    }
    if (const auto* field = std::get_if<FieldPlace>(&compent);
        field && !ctx.region_of(ref.id)->is_static && !ctx.place_of(ref.id)) {
        auto base = value({field->base, ref.span}, Use::immediate);
        if (!base || !base->reaches())
            return base;
        auto result = computed(ctx.region_of(ref.id)->type,
            "(" + base->text + ")." + types.field(base->type, ctx.field_position(*field)),
            base->owned ? Use::stored : use, true);
        if (base->owned)
            discard(*base);
        return result;
    }
    auto source = place(ref);
    if (!source)
        return source.error();
    return read(*source, ref.span, use);
}

Result<Value> Function::value_into(EntRef ref, const Value& destination) {
    const auto& entity = ctx[ref.id];
    if (ctx.type_of_value(ref.id) == destination.type) {
        if (const auto* scope = std::get_if<Scope>(&entity))
            return tree(scope->body, destination);
        if (const auto* init = std::get_if<InstanceInit>(&entity))
            return tree(init->program, destination);
        if (const auto* init = std::get_if<ArrayInit>(&entity); init && init->program)
            return tree(*init->program, destination);
        if (const auto* expr = std::get_if<Expr>(&entity)) {
            if (const auto* conditional = std::get_if<Conditional>(&expr->as))
                return branch(*conditional, expr->type, destination);
            if (const auto* match = std::get_if<Match>(&expr->as))
                return tree(match->program, destination);
            if (const auto* assignment = std::get_if<AssignmentExpr>(&expr->as))
                return tree(assignment->program, destination);
        }
    }
    auto result = value(ref, Use::immediate);
    if (!result || !result->reaches())
        return result;
    move(destination, *result);
    return destination;
}
} // namespace islang::native_c
