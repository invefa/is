#include "lifetimes.hpp"
#include "compiler/compctx.hpp"

#include <algorithm>
#include <deque>

namespace islang {
bool contains_pointer(CompentRef type, const Compctx& ctx) {
    const auto& entity = ctx[type];
    if (has_type<Pointer>(entity))
        return true;
    if (const auto* nominal = type_if<Nominal>(&entity))
        return contains_pointer(nominal->underlying, ctx);
    if (const auto* array = type_if<Array>(&entity))
        return contains_pointer(array->element, ctx);
    if (const auto* slice = type_if<Slice>(&entity))
        return contains_pointer(slice->element, ctx);
    if (const auto* tuple = type_if<Tuple>(&entity))
        return std::ranges::any_of(tuple->parts, [&](auto part) { return contains_pointer(part, ctx); });
    if (const auto* structure = type_if<Struct>(&entity))
        return std::ranges::any_of(structure->fields, [&](auto field) {
            return contains_pointer(ctx.region_of(field)->type, ctx);
        });
    if (const auto* enumeration = type_if<Enum>(&entity))
        return std::ranges::any_of(enumeration->variants, [&](const Binding& member) {
            return contains_pointer(std::get<EnumVariant>(ctx[member.target]).payload, ctx);
        });
    if (const auto* sum = type_if<SumType>(&entity))
        return std::ranges::any_of(sum->variants, [&](auto member) {
            return contains_pointer(std::get<EnumVariant>(ctx[member]).payload, ctx);
        });
    return false;
}

namespace {
// A value describes all possible addresses it carries, including within products.
// A projected address can update its root only conservatively, as an indexed write.
enum class RegionOrigin { local, parameter, capture, static_ };

struct Origin {
    RegionOrigin kind;
    std::size_t slot{};
    bool projected{};
    auto operator<=>(const Origin&) const = default;
};

using Origins = std::set<Origin>;

bool merge(Origins& into, const Origins& from) {
    const auto size = into.size();
    into.insert(from.begin(), from.end());
    return size != into.size();
}

bool frame_address(Origin origin) {
    return origin.kind == RegionOrigin::local || origin.kind == RegionOrigin::capture;
}

struct State {
    std::vector<Origins> stack;
    std::map<std::size_t, Origins> slots;
    std::map<std::size_t, std::size_t> marks;

    Origins pop() {
        auto value = std::move(stack.back());
        stack.pop_back();
        return value;
    }

    Origins collect(std::size_t count) {
        Origins value;
        for (; count; --count)
            value.merge(pop());
        return value;
    }

    bool join(const State& other) {
        bool changed = false;
        for (std::size_t i = 0; i < stack.size(); ++i)
            changed |= merge(stack[i], other.stack[i]);
        for (const auto& [slot, value] : other.slots)
            changed |= merge(slots[slot], value);
        for (const auto& [slot, mark] : other.marks)
            changed |= marks.try_emplace(slot, mark).second;
        return changed;
    }
};

// This pass uses the same scope exits and evaluation order as projection. Function
// summaries describe returned addresses in terms of their argument positions.
class Lifetimes {
    const lir::Module& module;
    std::vector<std::optional<Origins>> returns;
    const lir::Fn* fn{};
    std::optional<Diag> error;
    bool diagnose{};

    void reject(Span span, std::string_view message) {
        if (diagnose && !error)
            error = Diag{DiagId::invalid_operation, span, std::string(message)};
    }

    void store(State& state, std::size_t slot, Origins value, bool partial, Span span) {
        if (auto dest = fn->local_depths.find(slot); dest != fn->local_depths.end()) {
            for (auto origin : value)
                if (origin.kind == RegionOrigin::local && fn->local_depths.at(origin.slot) > dest->second)
                    reject(span, "pointer escapes into storage that outlives its region");
        } else if (slot >= fn->parameters && slot < fn->parameters + fn->captures) {
            if (std::ranges::any_of(value, frame_address))
                reject(span, "pointer escapes into captured storage");
        }
        if (partial)
            state.slots[slot].merge(value);
        else
            state.slots[slot] = std::move(value);
    }

    bool call(State& state, std::optional<std::size_t> known, std::size_t arguments,
              ValueType result, bool has_callee, bool carries_address, Span span) {
        std::vector<Origins> inputs(arguments);
        for (auto i = arguments; i > 0; --i)
            inputs[i - 1] = state.pop();
        if (has_callee)
            state.pop();
        if (!known && (carries_address || std::ranges::any_of(inputs, [](const Origins& arg) {
                return !arg.empty();
            }))) {
            reject(span, "cannot prove pointer lifetimes at an indirect call");
            return false;
        }
        if (result == ValueType::never || (known && !returns.at(*known)))
            return false;
        if (result != ValueType::unit) {
            Origins value;
            if (known) {
                for (auto origin : *returns[*known]) {
                    if (origin.kind == RegionOrigin::static_)
                        value.insert(origin);
                    else if (origin.kind == RegionOrigin::parameter)
                        for (auto actual : inputs.at(origin.slot)) {
                            actual.projected |= origin.projected;
                            value.insert(actual);
                        }
                }
            }
            state.stack.push_back(std::move(value));
        }
        return true;
    }

    bool step(State& state, const lir::Lir& instruction) {
        return std::visit([&](const auto& op) -> bool {
            using T = std::decay_t<decltype(op)>;
            const auto span = instruction.span;
            auto& stack = state.stack;
            if constexpr (std::is_same_v<T, lir::Push> || std::is_same_v<T, lir::Uninitialized> ||
                          std::is_same_v<T, lir::LdStatic> || std::is_same_v<T, lir::FnValue>) {
                stack.emplace_back();
            } else if constexpr (std::is_same_v<T, lir::LdV>) {
                stack.push_back(state.slots[op.slot]);
            } else if constexpr (std::is_same_v<T, lir::StV>) {
                store(state, op.slot, state.pop(), false, span);
            } else if constexpr (std::is_same_v<T, lir::CloseLocal>) {
                for (const auto& value : stack)
                    if (std::ranges::any_of(value, [&](Origin origin) {
                            return origin.kind == RegionOrigin::local && origin.slot == op.slot;
                        }))
                        reject(span, "pointer escapes the scope of its region");
                state.slots.erase(op.slot);
            } else if constexpr (std::is_same_v<T, lir::Address>) {
                state.collect(op.depth);
                auto kind = op.is_static ? RegionOrigin::static_ :
                    fn->local_depths.contains(op.slot) ? RegionOrigin::local : RegionOrigin::capture;
                stack.push_back({Origin{kind, op.slot, op.depth != 0}});
            } else if constexpr (std::is_same_v<T, lir::OffsetAddress>) {
                state.collect(op.depth);
                auto roots = state.pop();
                Origins members;
                for (auto root : roots) {
                    root.projected = true;
                    members.insert(root);
                }
                stack.push_back(std::move(members));
            } else if constexpr (std::is_same_v<T, lir::ReadPointer>) {
                auto roots = state.pop();
                if (roots.empty()) {
                    reject(span, "cannot prove the source of the pointer being read");
                    return false;
                }
                Origins result;
                if (op.carries_address)
                    for (auto origin : roots) {
                        if (origin.kind == RegionOrigin::local)
                            merge(result, state.slots[origin.slot]);
                        else
                            reject(span, "cannot prove the lifetime of a pointer loaded from external storage");
                    }
                stack.push_back(std::move(result));
            } else if constexpr (std::is_same_v<T, lir::WritePointer>) {
                const auto roots = state.pop();
                const auto value = state.pop();
                if (roots.empty()) {
                    reject(span, "cannot prove the source of the pointer being written through");
                    return false;
                }
                for (auto origin : roots) {
                    if (origin.kind == RegionOrigin::local)
                        store(state, origin.slot, value, origin.projected || roots.size() != 1, span);
                    else if (!value.empty())
                        reject(span, "cannot prove that this pointer write stays within its region's lifetime");
                }
            } else if constexpr (std::is_same_v<T, lir::FnCall>) {
                const auto& callee = module.fns.at(op.fn);
                return call(state, op.fn, callee.parameters, callee.result, false, false, span);
            } else if constexpr (std::is_same_v<T, lir::IndirectCall>) {
                return call(state, op.known, op.arguments, op.result, true, op.carries_address, span);
            } else if constexpr (std::is_same_v<T, lir::ArrayGet>) {
                state.pop();
                if (!op.carries_address)
                    stack.back().clear();
            } else if constexpr (std::is_same_v<T, lir::MakeArray>) {
                auto value = state.collect(op.count);
                stack.push_back(std::move(value));
            } else if constexpr (std::is_same_v<T, lir::MakeProduct>) {
                auto value = state.collect(op.parts.size());
                stack.push_back(std::move(value));
            } else if constexpr (std::is_same_v<T, lir::ArraySet>) {
                auto value = state.collect(op.depth + 2);
                stack.push_back(std::move(value));
            } else if constexpr (std::is_same_v<T, lir::MakeSlice>) {
                state.collect(static_cast<std::size_t>(op.lower) + op.upper);
            } else if constexpr (std::is_same_v<T, lir::Length>) {
                stack.back().clear();
            } else if constexpr (std::is_same_v<T, lir::MarkStack>) {
                state.marks[op.slot] = stack.size();
            } else if constexpr (std::is_same_v<T, lir::UnwindStack>) {
                auto kept = op.keep_value ? state.pop() : Origins{};
                stack.resize(state.marks.at(op.slot));
                if (op.keep_value)
                    stack.push_back(std::move(kept));
            } else if constexpr (std::is_same_v<T, lir::Initialized>) {
                state.collect(op.depth);
                stack.emplace_back();
            } else if constexpr (std::is_same_v<T, lir::UnionAccess>) {
                if (op.operation != lir::UnionOp::address) {
                    if (op.operation == lir::UnionOp::write) {
                        auto aggregate = state.pop();
                        state.collect(op.depth + 1);
                        stack.push_back(std::move(aggregate));
                    } else {
                        if (op.operation == lir::UnionOp::read || op.member != ValueType::unavailable)
                            state.pop();
                        stack.emplace_back();
                    }
                }
            } else if constexpr (std::is_same_v<T, lir::Drop> || std::is_same_v<T, lir::Assert> ||
                                 std::is_same_v<T, lir::StStatic>) {
                state.pop();
            } else if constexpr (std::is_same_v<T, lir::BinOp> || std::is_same_v<T, lir::Compare> ||
                                 std::is_same_v<T, lir::SpanStride>) {
                state.collect(std::is_same_v<T, lir::SpanStride> ? 3 : 2);
                stack.emplace_back();
            } else {
                static_assert(std::is_same_v<T, lir::ReadOnlyAddress>);
            }
            return true;
        }, instruction.op);
    }

    std::optional<Origins> run(const lir::Fn& function) {
        fn = &function;
        std::optional<Origins> returned;
        std::map<lir::BlockId, const lir::Block*> blocks;
        for (const auto& block : function.blocks)
            blocks.emplace(block.id, &block);
        auto entry = function.blocks.front().id;
        std::deque pending{entry};
        std::map<lir::BlockId, State> incoming;
        auto& initial = incoming[entry];
        for (std::size_t i = 0; i < function.address_parameters.size(); ++i)
            if (function.address_parameters[i])
                initial.slots[i].insert(Origin{RegionOrigin::parameter, i});
        while (!pending.empty()) {
            const auto id = pending.front();
            pending.pop_front();
            auto state = incoming.at(id);
            const auto& block = *blocks.at(id);
            bool reachable = true;
            for (const auto& op : block.code)
                if (!step(state, op)) {
                    reachable = false;
                    break;
                }
            if (!reachable)
                continue;
            const auto& terminator = *block.terminator;
            auto edge = [&](lir::BlockId next) {
                auto [it, inserted] = incoming.try_emplace(next, state);
                if (!inserted && it->second.stack.size() != state.stack.size()) {
                    reject(terminator.span, "inconsistent projected stack at control flow join");
                    return;
                }
                if (inserted || it->second.join(state))
                    pending.push_back(next);
            };
            if (const auto* jump = std::get_if<lir::Jump>(&terminator.op)) {
                edge(jump->target);
            } else if (const auto* branch = std::get_if<lir::Branch>(&terminator.op)) {
                state.pop();
                edge(branch->consequent);
                edge(branch->alternative);
            } else if (const auto* result = std::get_if<lir::Return>(&terminator.op)) {
                if (!returned)
                    returned.emplace();
                if (result->type == ValueType::unit)
                    continue;
                for (auto origin : state.stack.back()) {
                    if (frame_address(origin))
                        reject(terminator.span, "returning this pointer would escape its region's lifetime");
                    else
                        returned->insert(origin);
                }
            }
        }
        return returned;
    }

public:
    explicit Lifetimes(const lir::Module& module) : module(module), returns(module.fns.size()) {}

    Status check() {
        bool changed;
        do {
            changed = false;
            for (std::size_t i = module.fns.size(); i > 0; --i) {
                auto result = run(module.fns[i - 1]);
                if (!result)
                    continue;
                auto& known = returns[i - 1];
                if (!known) {
                    known = std::move(result);
                    changed = true;
                } else {
                    changed |= merge(*known, *result);
                }
            }
        } while (changed);
        diagnose = true;
        for (const auto& function : module.fns)
            run(function);
        run(module.entry);
        if (error)
            return *error;
        return std::monostate{};
    }
};
} // namespace

Status check_lifetimes(const lir::Module& module) {
    return Lifetimes(module).check();
}
} // namespace islang
