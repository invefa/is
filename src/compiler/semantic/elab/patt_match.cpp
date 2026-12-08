#include "elaborator.hpp"
#include "compiler/semantic/captures.hpp"
#include <algorithm>
#include <functional>

namespace islang {
namespace {
struct InitializerInput {
    std::size_t position;
    EntRef      source;
};

struct ScopedInitializers {
    std::size_t extent{};
    std::vector<std::optional<InitializerInput>> inputs;
};

std::optional<ScopedInitializers> select_initializers(const ExplicitInitializers& initial,
                                                      const Struct& type, const Patt& pattern) {
    struct Target {
        CompentRef field;
        std::size_t input;
    };
    std::vector<Target> targets;
    targets.reserve(pattern.fields.size());
    for (std::size_t i = 0; i < pattern.fields.size(); ++i)
        targets.push_back({type.fields[*pattern.fields[i].position], i});
    std::ranges::sort(targets, {}, &Target::field);
    ScopedInitializers sequence{initial.extent, std::vector<std::optional<InitializerInput>>(targets.size())};
    for (const auto& write : initial.writes) {
        auto target = std::ranges::lower_bound(targets, write.field, {}, &Target::field);
        if (target == targets.end() || target->field != write.field)
            continue;
        auto& input = sequence.inputs[target->input];
        if (input)
            return {};
        input = InitializerInput{write.position, write.source};
    }
    if (std::ranges::any_of(sequence.inputs, [](const auto& input) { return !input; }))
        return {};
    return sequence;
}
} // namespace

Result<Elaborator::PattMatch> Elaborator::match_patt(CompentRef id, EntRef subject,
    bool runtime, std::optional<CompentRef> assumed_variant,
    std::span<const PattCapture> captures, bool comptime) {
    const auto span = subject.span;
    struct Site {
        std::optional<Span>& current;
        std::optional<Span> previous;
        ~Site() { current = previous; }
    } site{pattern_subject_site, pattern_subject_site};
    if (!pattern_subject_site)
        pattern_subject_site = span;
    auto pattern = std::get<Patt>(ctx[id]);
    const PattMatch unmatched{false, {}, {}};
    auto boolean = [](bool value, Span span) { return EntRef{Compctx::boolean(value), span}; };
    auto select = [&](CompentRef type, EntRef condition, EntRef yes, EntRef no) {
        return EntRef{ctx.add(Expr{type, Conditional{condition, yes, no}}), span};
    };
    auto logical = [&](EntRef lhs, EntRef rhs, LogicalOperator op) {
        const bool disjunction = op == LogicalOperator::short_or;
        auto constant = boolean(disjunction, span);
        auto branch = disjunction ? Conditional{lhs, constant, rhs, op}
                                  : Conditional{lhs, rhs, constant, op};
        return EntRef{ctx.add(Expr{Compctx::bool_type, branch}), span};
    };
    auto compare = [&](EntRef lhs, EntRef rhs) {
        return EntRef{ctx.add(Expr{Compctx::bool_type, Comparison{Relation::equal, lhs, rhs}}), span};
    };
    auto merge = [&](PattMatch& current, PattMatch next) {
        if (!next.possible) {
            current = unmatched;
            return;
        }
        if (current.condition && next.condition)
            current.condition = logical(*current.condition, *next.condition, LogicalOperator::short_and);
        else if (next.condition)
            current.condition = next.condition;
        for (auto& item : next.captures)
            current.captures.push_back(std::move(item));
    };
    auto first_match = [&](std::vector<PattMatch> alternatives) -> Result<PattMatch> {
        if (alternatives.empty())
            return unmatched;
        auto result = std::move(alternatives.back());
        alternatives.pop_back();
        for (auto it = alternatives.rbegin(); it != alternatives.rend(); ++it) {
            if (std::ranges::count_if(result.captures, &PattCapture::exported) !=
                std::ranges::count_if(it->captures, &PattCapture::exported))
                return Diag{DiagId::invalid_operation, span,
                            "runtime pattern alternatives must capture the same names"};
            auto test = *it->condition;
            if (result.condition)
                result.condition = logical(test, *result.condition, LogicalOperator::short_or);
            const auto counterpart = [&](const auto& capture) {
                return std::ranges::find_if(it->captures, [&](const auto& item) {
                    return item.name.text == capture.name.text && item.exported == capture.exported;
                });
            };
            std::erase_if(result.captures, [&](const auto& capture) {
                if (capture.exported)
                    return false;
                const auto other = counterpart(capture);
                const auto type = ctx.type_of_value(capture.value.id);
                return other == it->captures.end() || !type || type != ctx.type_of_value(other->value.id);
            });
            for (auto& capture : result.captures) {
                auto other = counterpart(capture);
                auto type = ctx.type_of_value(capture.value.id);
                if (other == it->captures.end())
                    return Diag{DiagId::invalid_operation, span,
                                "runtime pattern alternatives must capture the same names"};
                if (!type || type != ctx.type_of_value(other->value.id))
                    return Diag{DiagId::invalid_operation, span,
                                "pattern alternatives have incompatible capture types"};
                capture.value = select(*type, test, other->value, capture.value);
            }
        }
        return result;
    };
    auto captured = [&]() -> Result<EntRef> {
        auto entry = std::ranges::find_if(captures, [&](const auto& capture) {
            return capture.name.text == pattern.reference->text;
        });
        if (entry == captures.end())
            return Diag{DiagId::unknown_name, pattern.reference->span, "pattern capture is unavailable"};
        record(pattern.reference->span, entry->value.id, OccurrenceRole::reference,
               pattern.reference_binding);
        return entry->value;
    };
    auto extend = [](std::span<const PattCapture> previous, const PattMatch& next) {
        std::vector<PattCapture> result(previous.begin(), previous.end());
        result.insert(result.end(), next.captures.begin(), next.captures.end());
        return result;
    };
    using Position = std::optional<std::size_t>;
    auto match_parts = [&](std::size_t extent,
                           const std::function<std::optional<EntRef>(std::size_t)>& part_at,
                           const std::vector<Position>& pins = {},
                           const std::vector<std::string>* labels = nullptr,
                           const Bindings* name_targets = nullptr) -> Result<PattMatch> {
        const auto count = pattern.parts.size();
        if (!pattern.repeats.empty() && extent < count - pattern.repeats.size())
            return unmatched;
        if (pattern.repeats.empty() &&
            (extent < count || (!pattern.unordered && pattern.gaps.empty() && extent != count)))
            return unmatched;
        auto eligible = [&](std::size_t item, std::size_t position) {
            return pins.empty() || !pins[item] || *pins[item] == position;
        };
        auto edge = [&](std::size_t item, std::size_t position,
                        std::span<const PattCapture> available) -> Result<PattMatch> {
            if (!eligible(item, position))
                return unmatched;
            if (labels && !pattern.fields[item].name.empty() && pattern.fields[item].name != "_" &&
                (position >= labels->size() || (*labels)[position] != pattern.fields[item].name))
                return unmatched;
            auto component = part_at(position);
            if (!component)
                return unmatched;
            PattMatch result;
            if (!pattern.tuple_indices.empty() && pattern.tuple_indices[item]) {
                CompentRef selector;
                if (name_targets) {
                    const auto& binding = (*name_targets)[position];
                    selector = binding.retained_name ? *binding.retained_name :
                        ctx.intern_name(binding.name, binding.target);
                } else if (labels) {
                    if (position >= labels->size() || (*labels)[position].empty() || (*labels)[position] == "_")
                        return unmatched;
                    selector = ctx.intern_name((*labels)[position], {});
                } else {
                    selector = ctx.intern_literal(Number{ValueType::i32, position});
                }
                auto matched = match_patt(*pattern.tuple_indices[item], {selector, span}, false, {}, available);
                if (!matched || !matched->possible)
                    return matched;
                result = std::move(*matched);
            }
            auto local = extend(available, result);
            auto matched = match_patt(pattern.parts[item], *component, runtime, {}, local, comptime);
            if (!matched)
                return matched.error();
            merge(result, std::move(*matched));
            return result;
        };

        const bool fixed_selectors = (count != 0 || pattern.op == PattOp::structure) &&
            pins.size() == count &&
            std::ranges::all_of(pins, [](const auto& pin) { return pin.has_value(); });
        if (runtime && !comptime &&
            ((pattern.unordered && !fixed_selectors) || pattern.gaps.size() > 1 ||
             pattern.repeats.size() > 1 || (!pattern.repeats.empty() && !pattern.gaps.empty())))
            return Diag{DiagId::invalid_operation, span,
                        "runtime sequence pattern requires statically determined positions"};

        const bool fixed_fields = fixed_selectors && (pattern.unordered ||
            (runtime && pattern.op == PattOp::structure));
        if (fixed_fields && std::set<Position>(pins.begin(), pins.end()).size() != count)
            return unmatched;
        if (runtime && !comptime && !fixed_fields && !pattern.gaps.empty() &&
            std::ranges::any_of(pins, [](const auto& pin) { return pin.has_value(); }))
            return Diag{DiagId::invalid_operation, span,
                        "runtime sequence pattern cannot search around a selected position"};
        const bool positional_gap = pattern.gaps.size() == 1 &&
            std::ranges::none_of(pins, [](const auto& pin) { return pin.has_value(); });
        if (pattern.repeats.empty() && (fixed_fields || positional_gap || pattern.rest_capture)) {
            if (pattern.rest_capture && std::ranges::any_of(pins, [](const auto& pin) { return pin.has_value(); }))
                return Diag{DiagId::invalid_operation, span,
                            "rest capture cannot be combined with named or indexed selectors"};
            const auto skipped = extent - count;
            const auto boundary = pattern.gaps.empty() ? count : pattern.gaps.front();
            PattMatch result;
            for (std::size_t i = 0; i <= count && result.possible; ++i) {
                if (i == boundary && pattern.rest_capture) {
                    std::vector<EntRef> rest;
                    for (std::size_t j = boundary; j < boundary + skipped; ++j) {
                        auto value = part_at(j);
                        if (!value || !ctx.capture_visible(value->id, *pattern_subject_site))
                            return unmatched;
                        rest.push_back(*value);
                    }
                    CompentRef collected;
                    if (pattern.op == PattOp::array) {
                        auto type = ctx.type_of_value(subject.id);
                        const auto element = type_as<Array>(ctx[*type]).element;
                        auto array = ctx.intern_type(Array{element, static_cast<std::int64_t>(skipped)});
                        collected = ctx.add(ArrayInit{array, std::move(rest)});
                    } else if (runtime && !comptime) {
                        Tuple tuple;
                        for (auto& value : rest) {
                            tuple.parts.push_back(*ctx.type_of_value(value.id));
                            value = read_value(value);
                        }
                        auto type = ctx.intern_type(std::move(tuple));
                        collected = rest.empty() ? Compctx::unit : ctx.add(TupleInit{type, std::move(rest)});
                    } else {
                        Pack pack;
                        for (auto value : rest)
                            pack.parts.push_back(value.id);
                        collected = ctx.intern_pack(std::move(pack));
                    }
                    result.captures.push_back({*pattern.rest_capture, {collected, span}, pattern.capture_source});
                }
                if (i == count)
                    break;
                const auto position = fixed_fields ? *pins[i] : i + (i >= boundary ? skipped : 0);
                auto local = pattern.depends_on_capture ? extend(captures, result)
                                                        : std::vector<PattCapture>{};
                auto matched = edge(i, position, local);
                if (!matched)
                    return matched.error();
                merge(result, std::move(*matched));
            }
            return result;
        }

        if (!pattern.repeats.empty()) {
            if (pattern.unordered)
                return Diag{DiagId::invalid_operation, span, "unordered pattern cannot contain repetition"};
            using CaptureOrigins = std::map<std::string, PattCapture>;
            auto gather = [&](auto&& self, CompentRef ref, CaptureOrigins& names) -> void {
                const auto& child = std::get<Patt>(ctx[ref]);
                if (child.capture) {
                    auto entry = names.try_emplace(child.capture->text,
                        PattCapture{*child.capture, {}, child.capture_source, child.capture_exported}).first;
                    entry->second.exported |= child.capture_exported;
                }
                if (child.rest_capture)
                    names.try_emplace(child.rest_capture->text,
                        PattCapture{*child.rest_capture, {}, child.capture_source});
                for (auto part : child.parts)
                    self(self, part, names);
                for (auto selector : child.tuple_indices)
                    if (selector)
                        self(self, *selector, names);
            };
            auto pack_captures = [&](std::size_t item, PattMatch& result,
                                     const std::vector<PattMatch>& occurrences, std::size_t size) -> Status {
                CaptureOrigins names;
                gather(gather, pattern.parts[item], names);
                if (pattern.tuple_indices.size() > item && pattern.tuple_indices[item])
                    gather(gather, *pattern.tuple_indices[item], names);
                auto pack = [&](std::vector<EntRef> values) -> Result<EntRef> {
                    if (!runtime || comptime) {
                        Pack pack;
                        for (auto value : values)
                            pack.parts.push_back(value.id);
                        return EntRef{ctx.intern_pack(std::move(pack)), span};
                    }
                    if (values.empty())
                        return EntRef{Compctx::unit, span};
                    Tuple tuple;
                    for (auto& value : values) {
                        auto type = ctx.type_of_value(value.id);
                        if (!type)
                            return Diag{DiagId::invalid_operation, span, "repeated runtime captures require typed values"};
                        tuple.parts.push_back(*type);
                        value = read_value(value);
                    }
                    auto type = ctx.intern_type(std::move(tuple));
                    return EntRef{ctx.add(TupleInit{type, std::move(values)}), span};
                };
                for (const auto& [name, origin] : names) {
                    std::vector<EntRef> values;
                    std::vector<EntRef> published;
                    for (std::size_t i = 0; i < size; ++i)
                        for (const auto& capture : occurrences[i].captures)
                            if (capture.name.text == name) {
                                values.push_back(capture.value);
                                if (capture.exported)
                                    published.push_back(capture.output());
                            }
                    const bool exported = values.empty() ? origin.exported : !published.empty();
                    const bool separate_output = exported && !std::ranges::equal(values, published, {}, &EntRef::id, &EntRef::id);
                    auto internal = pack(std::move(values));
                    if (!internal)
                        return internal.error();
                    PattCapture capture{origin.name, *internal, origin.source, exported};
                    if (separate_output) {
                        auto output = pack(std::move(published));
                        if (!output)
                            return output.error();
                        capture.exported_value = *output;
                    }
                    result.captures.push_back(std::move(capture));
                }
                return std::monostate{};
            };
            if (runtime && !comptime) {
                const auto repetitions = extent - (count - 1);
                const auto repeated = pattern.repeats.front();
                PattMatch result;
                std::size_t offset = 0;
                for (std::size_t i = 0; i < count && result.possible; ++i) {
                    auto available = extend(captures, result);
                    if (i != repeated) {
                        auto item = edge(i, offset++, available);
                        if (!item)
                            return item.error();
                        merge(result, std::move(*item));
                        continue;
                    }
                    std::vector<PattMatch> occurrences;
                    for (std::size_t n = 0; n < repetitions; ++n) {
                        auto item = edge(i, offset++, available);
                        if (!item || !item->possible)
                            return item;
                        merge(result, PattMatch{true, item->condition, {}});
                        occurrences.push_back(std::move(*item));
                    }
                    if (auto status = pack_captures(i, result, occurrences, repetitions); !status)
                        return status.error();
                }
                return result;
            }
            const auto gap = [&](std::size_t item) {
                return std::ranges::binary_search(pattern.gaps, item);
            };
            auto search = [&](auto&& self, std::size_t item, std::size_t next,
                              std::span<const PattCapture> available) -> Result<PattMatch> {
                if (item == count)
                    return next == extent || gap(item) ? PattMatch{} : unmatched;
                std::vector<PattMatch> alternatives;
                const auto limit = gap(item) ? extent : next;
                const bool repeat = std::ranges::binary_search(pattern.repeats, item);
                for (auto start = next; start <= limit; ++start) {
                    std::vector<PattMatch> occurrences;
                    const auto max = repeat ? extent - start : std::min<std::size_t>(1, extent - start);
                    for (std::size_t n = 0; n < max; ++n) {
                        auto one = edge(item, start + n, available);
                        if (!one)
                            return one.error();
                        if (!one->possible)
                            break;
                        occurrences.push_back(std::move(*one));
                    }
                    const std::size_t minimum = repeat ? 0 : 1;
                    for (auto remaining = occurrences.size() + 1; remaining > minimum; --remaining) {
                        const auto n = remaining - 1;
                        PattMatch prefix;
                        for (std::size_t i = 0; i < n && repeat; ++i)
                            merge(prefix, PattMatch{true, occurrences[i].condition, {}});
                        if (repeat) {
                            if (auto status = pack_captures(item, prefix, occurrences, n); !status)
                                return status.error();
                        } else {
                            prefix = occurrences.front();
                        }
                        auto local = extend(available, prefix);
                        auto tail = self(self, item + 1, start + n, local);
                        if (!tail)
                            return tail.error();
                        merge(prefix, std::move(*tail));
                        if (prefix.possible) {
                            alternatives.push_back(std::move(prefix));
                            if (!alternatives.back().condition)
                                return first_match(std::move(alternatives));
                        }
                    }
                }
                return first_match(std::move(alternatives));
            };
            return search(search, 0, 0, captures);
        }

        if (!pattern.unordered && (pattern.gaps.empty() || pattern.gaps.front() == count)) {
            PattMatch result;
            for (std::size_t i = 0; i < count && result.possible; ++i) {
                auto local = pattern.depends_on_capture ? extend(captures, result)
                                                        : std::vector<PattCapture>{};
                auto matched = edge(i, i, local);
                if (!matched)
                    return matched.error();
                merge(result, std::move(*matched));
            }
            return result;
        }

        auto gap = [&](std::size_t item) {
            return std::ranges::binary_search(pattern.gaps, item);
        };
        if (pattern.depends_on_capture) {
            std::set<std::size_t> used;
            auto search = [&](auto&& self, std::size_t item, std::size_t next,
                              std::span<const PattCapture> available) -> Result<PattMatch> {
                if (item == count)
                    return pattern.unordered || next == extent || gap(item) ? PattMatch{} : unmatched;
                if (!pattern.unordered && next > extent - (count - item))
                    return unmatched;
                const auto begin = pattern.unordered ? 0 : next;
                const auto end = pattern.unordered ? extent :
                    (gap(item) ? extent - (count - item) + 1 : next + 1);
                std::vector<PattMatch> alternatives;
                for (auto position = begin; position < end; ++position) {
                    if (used.contains(position))
                        continue;
                    auto first = edge(item, position, available);
                    if (!first)
                        return first.error();
                    if (!first->possible)
                        continue;
                    auto local = extend(available, *first);
                    if (pattern.unordered)
                        used.insert(position);
                    auto rest = self(self, item + 1, position + 1, local);
                    if (pattern.unordered)
                        used.erase(position);
                    if (!rest)
                        return rest.error();
                    auto matched = std::move(first).value();
                    merge(matched, std::move(rest).value());
                    if (matched.possible) {
                        alternatives.push_back(std::move(matched));
                        if (!alternatives.back().condition)
                            break;
                    }
                }
                return first_match(std::move(alternatives));
            };
            return search(search, 0, 0, captures);
        }

        std::map<std::pair<std::size_t, std::size_t>, PattMatch> edges;
        auto cached_edge = [&](std::size_t item, std::size_t position) -> Result<PattMatch> {
            auto key = std::pair{item, position};
            if (auto found = edges.find(key); found != edges.end())
                return found->second;
            auto result = edge(item, position, {});
            if (result)
                edges.emplace(key, *result);
            return result;
        };
        if (!pattern.unordered) {
            std::map<std::pair<std::size_t, std::size_t>, PattMatch> suffixes;
            auto search = [&](auto&& self, std::size_t item, std::size_t position)
                -> Result<PattMatch> {
                if (item == count)
                    return position == extent || gap(item) ? PattMatch{} : unmatched;
                if (position > extent - (count - item))
                    return unmatched;
                auto key = std::pair{item, position};
                if (auto found = suffixes.find(key); found != suffixes.end())
                    return found->second;
                const auto last = gap(item) ? extent - (count - item) : position;
                std::vector<PattMatch> alternatives;
                for (auto candidate = position; candidate <= last; ++candidate) {
                    auto first = cached_edge(item, candidate);
                    if (!first)
                        return first.error();
                    if (!first->possible)
                        continue;
                    auto rest = self(self, item + 1, candidate + 1);
                    if (!rest)
                        return rest.error();
                    auto candidate_match = std::move(first).value();
                    merge(candidate_match, std::move(rest).value());
                    if (!candidate_match.possible)
                        continue;
                    alternatives.push_back(std::move(candidate_match));
                    if (!alternatives.back().condition)
                        break;
                }
                auto result = first_match(std::move(alternatives));
                if (result)
                    suffixes.emplace(key, *result);
                return result;
            };
            return search(search, 0, 0);
        }

        std::set<std::size_t> used;
        if (!runtime) {
            // An augmenting path detects a complete correspondence without
            // enumerating permutations. Choose the first feasible edge in each row.
            auto feasible = [&](std::size_t first) -> Result<bool> {
                std::map<std::size_t, std::size_t> owners;
                auto augment = [&](auto&& self, std::size_t item, std::set<std::size_t>& visited)
                    -> Result<bool> {
                    const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
                    const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
                    for (auto position = begin; position < end; ++position) {
                        if (used.contains(position) || visited.contains(position))
                            continue;
                        auto matched = cached_edge(item, position);
                        if (!matched)
                            return matched.error();
                        if (!matched->possible)
                            continue;
                        visited.insert(position);
                        auto owner = owners.find(position);
                        if (owner != owners.end()) {
                            auto moved = self(self, owner->second, visited);
                            if (!moved)
                                return moved.error();
                            if (!*moved)
                                continue;
                        }
                        owners[position] = item;
                        return true;
                    }
                    return false;
                };
                for (auto item = first; item < count; ++item) {
                    std::set<std::size_t> visited;
                    auto matched = augment(augment, item, visited);
                    if (!matched || !*matched)
                        return matched;
                }
                return true;
            };
            PattMatch result;
            for (std::size_t item = 0; item < count; ++item) {
                bool selected = false;
                const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
                const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
                for (auto position = begin; position < end; ++position) {
                    if (used.contains(position))
                        continue;
                    auto matched = cached_edge(item, position);
                    if (!matched)
                        return matched.error();
                    if (!matched->possible)
                        continue;
                    used.insert(position);
                    auto rest = feasible(item + 1);
                    if (!rest)
                        return rest.error();
                    if (*rest) {
                        merge(result, std::move(*matched));
                        selected = true;
                        break;
                    }
                    used.erase(position);
                }
                if (!selected)
                    return unmatched;
            }
            return result;
        }

        // A suffix of non-overlapping scalar tests only needs occurrence counts.
        // This also prunes search after a wildcard has taken one of the positions.
        auto exact_begin = count;
        while (exact_begin > 0) {
            const auto item = exact_begin - 1;
            const auto& entry = std::get<Patt>(ctx[pattern.parts[item]]);
            if ((!pins.empty() && pins[item]) ||
                (!pattern.tuple_indices.empty() && pattern.tuple_indices[item]) ||
                entry.op != PattOp::exact || !ctx.is_literal(*entry.operand))
                break;
            const auto type = ctx.value_basetype(*entry.operand);
            // Floating-point equality can equate different literals, e.g. signed zero.
            if (!is_scalar(type) || is_float(type))
                break;
            --exact_begin;
        }
        auto match_literal_suffix = [&](std::size_t first) -> Result<PattMatch> {
            std::map<CompentRef, std::pair<std::size_t, std::size_t>> counts;
            for (auto item = first; item < count; ++item) {
                const auto value = *std::get<Patt>(ctx[pattern.parts[item]]).operand;
                auto entry = counts.try_emplace(value, item, 0).first;
                ++entry->second.second;
            }
            const auto size_type = ctx.basetype(ValueType::usize);
            auto size = [&](std::size_t n) {
                return EntRef{ctx.intern_literal(Number{ValueType::usize, n}), span};
            };
            PattMatch result;
            for (const auto& [_, group] : counts) {
                const auto [item, required] = group;
                std::size_t fixed = 0;
                std::vector<EntRef> tests;
                for (std::size_t position = 0; position < extent; ++position) {
                    if (used.contains(position))
                        continue;
                    auto match = cached_edge(item, position);
                    if (!match)
                        return match.error();
                    if (!match->possible)
                        continue;
                    if (match->condition)
                        tests.push_back(*match->condition);
                    else
                        ++fixed;
                }
                if (fixed >= required)
                    continue;
                const auto needed = required - fixed;
                if (tests.size() < needed)
                    return unmatched;
                auto total = size(0);
                for (auto test : tests) {
                    auto increment = select(size_type, test, size(1), size(0));
                    total = {ctx.add(Expr{size_type, BinaryExpr{BinaryOp::add, span, total, increment}}), span};
                }
                auto test = EntRef{ctx.add(Expr{Compctx::bool_type,
                    Comparison{Relation::greater_equal, total, size(needed)}}), span};
                merge(result, PattMatch{true, test, {}});
            }
            return result;
        };

        std::map<std::vector<std::size_t>, PattMatch> suffixes;
        auto search = [&](auto&& self, std::size_t item) -> Result<PattMatch> {
            if (item == count)
                return PattMatch{};
            std::vector<std::size_t> key(used.begin(), used.end());
            if (auto found = suffixes.find(key); found != suffixes.end())
                return found->second;
            if (item >= exact_begin) {
                auto result = match_literal_suffix(item);
                if (result)
                    suffixes.emplace(std::move(key), *result);
                return result;
            }
            std::vector<PattMatch> alternatives;
            const auto begin = !pins.empty() && pins[item] ? *pins[item] : 0;
            const auto end = !pins.empty() && pins[item] ? std::min(extent, begin + 1) : extent;
            for (auto position = begin; position < end; ++position) {
                if (used.contains(position))
                    continue;
                auto first = cached_edge(item, position);
                if (!first)
                    return first.error();
                if (!first->possible)
                    continue;
                used.insert(position);
                auto rest = self(self, item + 1);
                used.erase(position);
                if (!rest)
                    return rest.error();
                auto candidate_match = std::move(first).value();
                merge(candidate_match, std::move(rest).value());
                if (!candidate_match.possible)
                    continue;
                alternatives.push_back(std::move(candidate_match));
                if (!alternatives.back().condition)
                    break;
            }
            auto result = first_match(std::move(alternatives));
            if (result)
                suffixes.emplace(std::move(key), *result);
            return result;
        };
        return search(search, 0);
    };
    auto project = [&](CompentRef type, std::size_t position) {
        auto index = ctx.intern_literal(Number{ValueType::usize, position});
        return EntRef{ctx.add(ArrayIndex{type, subject, {index, span}}), span};
    };

    switch (pattern.op) {
        case PattOp::any:
            return PattMatch{};
        case PattOp::scope_body: {
            const auto* scope = std::get_if<Scope>(&ctx[subject.id]);
            if (runtime || !scope || scope->captured)
                return unmatched;
            const auto body = scope->body;
            const bool tail = pattern.operation == "tail";
            if (tail && !body.tail)
                return unmatched;
            const auto extent = body.statements.size() + (body.tail ? 1 : 0);
            std::vector<Position> pins(pattern.parts.size());
            if (tail)
                pins.back() = extent - 1;
            return match_parts(extent, [&](std::size_t index) -> std::optional<EntRef> {
                if (index == body.statements.size())
                    return body.tail;
                const auto& node = body.statements[index];
                if (const auto* expression = std::get_if<DoStmt>(&node))
                    return expression->value;
                if (const auto* declaration = std::get_if<Declare>(&node))
                    return declaration->region;
                if (const auto* assignment = std::get_if<Assign>(&node))
                    return EntRef{ctx.add(Expr{Compctx::unit, *assignment}), assignment->target.span};
                return std::nullopt;
            }, pins);
        }
        case PattOp::constscope_result: {
            const auto* scope = std::get_if<ConstScope>(&ctx[subject.id]);
            if (runtime || !scope || !scope->result)
                return unmatched;
            return match_patt(pattern.parts.front(), {*scope->result, span}, false, {}, captures);
        }
        case PattOp::predicate: {
            auto result = matches_constraint(subject, *pattern.operand);
            if (!result)
                return result.error();
            return *result ? PattMatch{} : unmatched;
        }
        case PattOp::typed_value:
        case PattOp::array_value: {
            const auto type = ctx.type_of_value(subject.id);
            if (!type || (!runtime && ctx.is_type(subject.id)))
                return unmatched;
            if (pattern.op == PattOp::typed_value) {
                if (pattern.operand && type != pattern.operand)
                    return unmatched;
            } else {
                const auto* array = type_if<Array>(&ctx[*type]);
                if (!array || array->element != pattern.operand)
                    return unmatched;
            }
            if (runtime)
                return match_patt(pattern.parts.front(), subject, true, assumed_variant, captures, comptime);
            auto constant = evaluate_value(read_value(subject));
            if (!constant) {
                if (std::holds_alternative<RuntimeDependency>(constant.error()))
                    return unmatched;
                return evaluation_diagnostic(constant.error());
            }
            auto result = match_patt(pattern.parts.front(), {*constant, span}, true, {}, captures, true);
            if (!result || !result->possible || !result->condition)
                return result;
            auto condition = eval_constant(*result->condition);
            if (!condition)
                return condition.error();
            if (*condition == Compctx::boolean(false))
                return unmatched;
            return PattMatch{true, {}, result->captures};
        }
        case PattOp::lexical:
            return Diag{DiagId::invalid_operation, span, "lexical pattern requires a token input"};
        case PattOp::place: {
            if (runtime)
                return unmatched;
            const auto place = ctx.place_of(subject.id);
            if (!place || (!pattern.optional_access &&
                           (place->access == PlaceAccess::writable) != pattern.writable))
                return unmatched;
            return match_patt(pattern.parts.front(), subject, false, {}, captures);
        }
        case PattOp::span: {
            const auto& bounds = *pattern.span;
            const auto type = ctx.value_basetype(subject.id);
            const auto normalize = [&](Number bound) -> std::optional<Number> {
                if (bound.type == type)
                    return bound;
                if (is_integer(type) && is_integer(bound.type))
                    return parse_number(number_text(bound), type);
                return {};
            };
            const auto first = normalize(bounds.first);
            const auto last = normalize(bounds.last);
            if (!first || !last)
                return unmatched;
            const auto start = bounds.descending ? Relation::less_equal : Relation::greater_equal;
            const auto end = bounds.descending
                ? (bounds.inclusive ? Relation::greater_equal : Relation::greater)
                : (bounds.inclusive ? Relation::less_equal : Relation::less);
            if (!islang::compare(end, *first, *last))
                return unmatched;
            if (const auto* literal = std::get_if<Literal>(&ctx[subject.id])) {
                const auto* value = std::get_if<Number>(&literal->value);
                if (!value || !islang::compare(start, *value, *first) ||
                    !islang::compare(end, *value, *last))
                    return unmatched;
                const auto [high, low] = bounds.descending ? std::pair{*first, *value}
                                                           : std::pair{*value, *first};
                return on_stride(high, low, bounds.stride) ? PattMatch{} : unmatched;
            }
            if (!runtime)
                return unmatched;
            const EntRef from{ctx.intern_literal(*first), span};
            const EntRef to{ctx.intern_literal(*last), span};
            const auto test = [&](Relation relation, EntRef limit) {
                return EntRef{ctx.add(Expr{Compctx::bool_type, Comparison{relation, subject, limit}}), span};
            };
            auto check_end = test(end, to);
            if (bounds.stride != 1) {
                const auto [high, low] = bounds.descending ? std::pair{from, subject}
                                                           : std::pair{subject, from};
                const EntRef aligned{ctx.add(Expr{Compctx::bool_type,
                    SpanStride{high, low, bounds.stride}}), span};
                check_end = logical(check_end, aligned, LogicalOperator::short_and);
            }
            return PattMatch{true, logical(test(start, from), check_end, LogicalOperator::short_and), {}};
        }
        case PattOp::expression:
            if (!runtime && !(compent_shape(subject.id, ctx) & pattern.shapes))
                return unmatched;
            if (pattern.parts.empty())
                return PattMatch{};
            return match_patt(pattern.parts.front(), subject, runtime, assumed_variant, captures, comptime);
        case PattOp::pattern_structure: {
            if (runtime || !std::holds_alternative<Patt>(ctx[subject.id]))
                return unmatched;
            auto description = subject.id;
            const auto& outer = std::get<Patt>(ctx[description]);
            const auto label = outer.capture ? outer.capture->text : "_";
            if (label != (pattern.operation.empty() ? "_" : pattern.operation) ||
                outer.capture_exported != pattern.capture_exported)
                return unmatched;
            if (outer.op == PattOp::capture)
                description = outer.parts.front();
            const auto& qualified = std::get<Patt>(ctx[description]);
            const bool constrained = qualified.op == PattOp::constraint;
            if (constrained != (pattern.parts.size() == 2))
                return unmatched;
            const auto constraint = constrained ? qualified.operand : std::nullopt;
            if (constrained)
                description = qualified.parts.front();
            const auto& term = std::get<Patt>(ctx[description]);
            if (term.op == PattOp::exact)
                description = *term.operand;
            if (constrained && !constraint) {
                if (std::get<Patt>(ctx[pattern.parts[1]]).op != PattOp::any)
                    return unmatched;
                return match_patt(pattern.parts.front(), {description, span}, false, {}, captures);
            }
            return match_parts(constraint ? 2u : 1u, [&](std::size_t i) {
                return EntRef{i == 0 ? description : *constraint, span};
            });
        }
        case PattOp::name_binding: {
            if (runtime || !std::holds_alternative<Name>(ctx[subject.id]))
                return unmatched;
            auto definition = pending.find(subject.id);
            if (definition != pending.end() &&
                !(definition->second.active && definition->second.retained_binding)) {
                auto completed = complete_binding(subject.id, span);
                if (!completed)
                    return completed.error();
            }
            auto binding = std::get<Name>(ctx[subject.id]).target;
            const auto target = binding ? *binding : ctx.intern_name("", {});
            return match_parts(2, [&](std::size_t i) {
                return EntRef{i == 0 ? subject.id : target, span};
            });
        }
        case PattOp::reference:
        case PattOp::exact: {
            auto expected = pattern.reference ? captured() :
                Result<EntRef>{EntRef{*pattern.operand, span}};
            if (!expected)
                return expected.error();
            const auto value = expected->id;
            if (subject.id == value)
                return PattMatch{};
            if (const auto* actual = std::get_if<Patt>(&ctx[subject.id]))
                if (const auto* required = std::get_if<Patt>(&ctx[value]))
                    return actual->identity == required->identity ? PattMatch{} : unmatched;
            if (!runtime || (ctx.is_literal(subject.id) && ctx.is_literal(value)) ||
                (!pattern.reference && !ctx.is_literal(value)) ||
                ctx.type_of_value(subject.id) != ctx.type_of_value(value))
                return unmatched;
            if (!is_scalar(ctx.value_basetype(value)))
                return Diag{DiagId::invalid_operation, span, "runtime exact pattern requires a scalar value"};
            return PattMatch{true, compare(subject, *expected), {}};
        }
        case PattOp::constraint: {
            auto selected = pattern.reference ? captured() :
                Result<EntRef>{EntRef{*pattern.operand, span}};
            if (!selected)
                return selected.error();
            const auto constraint = selected->id;
            if (runtime && std::holds_alternative<Patt>(ctx[constraint])) {
                auto result = match_patt(constraint, subject, true, assumed_variant, captures, comptime);
                if (!result || !result->possible)
                    return result;
                auto checked = std::move(result).value();
                checked.captures.clear();
                auto inner = match_patt(pattern.parts.front(), subject, true, assumed_variant, captures, comptime);
                if (!inner)
                    return inner.error();
                merge(checked, std::move(inner).value());
                return checked;
            }
            auto check = matches_constraint(subject, constraint);
            if (!check)
                return check.error();
            if (!*check)
                return unmatched;
            return match_patt(pattern.parts.front(), subject, runtime, assumed_variant, captures, comptime);
        }
        case PattOp::capture: {
            if (!ctx.capture_visible(subject.id, *pattern_subject_site))
                return unmatched;
            auto result = match_patt(pattern.parts.front(), subject, runtime, assumed_variant, captures, comptime);
            if (!result || !result->possible)
                return result;
            auto matched = std::move(result).value();
            matched.captures.push_back({*pattern.capture, subject, pattern.capture_source, pattern.capture_exported});
            return matched;
        }
        case PattOp::either: {
            std::vector<PattMatch> alternatives;
            for (auto part : pattern.parts) {
                auto candidate = match_patt(part, subject, runtime, assumed_variant, captures, comptime);
                if (!candidate)
                    return candidate.error();
                if (candidate->possible) {
                    alternatives.push_back(std::move(candidate).value());
                    if (!alternatives.back().condition)
                        break;
                }
            }
            return first_match(std::move(alternatives));
        }
        case PattOp::region: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span, "region pattern requires a compent"};
            auto ref = subject.id;
            if (const auto* variant = std::get_if<EnumVariant>(&ctx[ref]); variant && variant->region)
                ref = *variant->region;
            const auto* entry = std::get_if<Region>(&ctx[ref]);
            if (!entry || (!pattern.optional_access &&
                           (entry->access != RegionAccess::immutable) != pattern.writable))
                return unmatched;
            if (pattern.parts.empty())
                return PattMatch{};
            const auto region = *entry;
            if (!region.initial && pattern.optional_initial)
                return match_patt(pattern.parts.front(), {region.type, span}, false, {}, captures);
            if (region.initial.has_value() != (pattern.parts.size() == 2))
                return unmatched;
            return match_parts(pattern.parts.size(), [&](std::size_t i) {
                return i == 0 ? EntRef{region.type, span} : *region.initial;
            });
        }
        case PattOp::shape: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            "compent shape pattern requires a compile-time subject"};
            if (!(compent_shape(subject.id, ctx) & pattern.shapes))
                return unmatched;
            auto region = subject.id;
            if (const auto* variant = std::get_if<EnumVariant>(&ctx[region]); variant && variant->region)
                region = *variant->region;
            if (pattern.writable && !ctx.writable(region))
                return unmatched;
            if (pattern.parts.empty())
                return PattMatch{};
            return match_patt(pattern.parts.front(), {ctx.region_of(region)->type, span}, false, {}, captures);
        }
        case PattOp::pack:
        case PattOp::tuple:
        case PattOp::tuple_type: {
            const bool pack = pattern.op == PattOp::pack;
            const bool type_pattern = pattern.op == PattOp::tuple_type;
            if (pack && (runtime || !std::holds_alternative<Pack>(ctx[subject.id])))
                return unmatched;
            if (subject.id == Compctx::unit ||
                (runtime && ctx.type_of_value(subject.id) == Compctx::unit))
                return match_parts(0, [](std::size_t) { return std::optional<EntRef>{}; });
            auto type = pack || has_type<Tuple>(ctx[subject.id]) ? std::optional{subject.id}
                : ctx.type_of_value(subject.id);
            if (!type || (!pack && !has_type<Tuple>(ctx[*type])))
                return unmatched;
            const bool direct_type = subject.id == *type;
            if (!pack && (type_pattern != direct_type || (type_pattern && runtime)))
                return unmatched;
            const bool init = std::holds_alternative<TupleInit>(ctx[subject.id]);
            if (!direct_type && !init && !runtime)
                return unmatched;
            std::vector<Position> pins;
            const auto parts = pack ? std::get<Pack>(ctx[*type]).parts : type_as<Tuple>(ctx[*type]).parts;
            const auto count = parts.size();
            for (std::size_t i = 0; i < pattern.fields.size(); ++i) {
                const auto& field = pattern.fields[i];
                Position position;
                if (!field.name.empty()) {
                    const auto* member = lookup_member(*type, field.name, span);
                    if (trace && member)
                        trace->pattern_fields.push_back({field.span, member->target,
                            OccurrenceRole::reference, member->declaration});
                    if (trace && !member)
                        trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_field;
                    if (!member)
                        return unmatched;
                    position = static_cast<std::size_t>(*ctx.integer_value(member->target));
                } else if (pattern.tuple_indices[i]) {
                    const auto& selector = std::get<Patt>(ctx[*pattern.tuple_indices[i]]);
                    if (selector.op == PattOp::exact) {
                        auto value = ctx.integer_value(*selector.operand);
                        if (!value || *value < 0 || static_cast<std::size_t>(*value) >= count)
                            return unmatched;
                        position = static_cast<std::size_t>(*value);
                    }
                }
                pins.push_back(position);
            }
            return match_parts(count, [&](std::size_t i) {
                if (direct_type)
                    return EntRef{parts[i], span};
                if (init)
                    return std::get<TupleInit>(ctx[subject.id]).parts[i];
                return project(parts[i], i);
            }, pins);
        }
        case PattOp::array: {
            if (auto init = std::get_if<ArrayInit>(&ctx[subject.id])) {
                return match_parts(init->elements.size(), [&](std::size_t i) {
                    return std::optional{std::get<ArrayInit>(ctx[subject.id]).elements[i]};
                });
            }
            auto type = ctx.type_of_value(subject.id);
            auto array = runtime && type ? type_if<Array>(&ctx[*type]) : nullptr;
            if (!array) {
                const auto* slice = runtime && type ? type_if<Slice>(&ctx[*type]) : nullptr;
                if (!slice)
                    return unmatched;
                if (pattern.unordered || pattern.gaps.size() > 1 || !pattern.repeats.empty())
                    return Diag{DiagId::invalid_operation, span,
                                "slice pattern requires fixed positions and at most one gap"};
                const auto usize = ctx.basetype(ValueType::usize);
                const auto element = slice->element;
                const auto count = pattern.parts.size();
                const auto boundary = pattern.gaps.empty() ? count : pattern.gaps.front();
                const auto number = [&](std::size_t n) {
                    return EntRef{ctx.intern_literal(Number{ValueType::usize, n}), span};
                };
                const EntRef length{ctx.add(Expr{usize, Length{subject}}), span};
                const auto from_end = [&](std::size_t offset) {
                    if (offset == 0)
                        return length;
                    return EntRef{ctx.add(Expr{usize, BinaryExpr{BinaryOp::subtract, span,
                                                               length, number(offset)}}), span};
                };
                PattMatch result;
                if (count != 0 || pattern.gaps.empty()) {
                    auto comparison = pattern.gaps.empty() ? Relation::equal : Relation::greater_equal;
                    result.condition = EntRef{ctx.add(Expr{Compctx::bool_type,
                        Comparison{comparison, length, number(count)}}), span};
                }
                for (std::size_t i = 0; i <= count && result.possible; ++i) {
                    if (i == boundary && pattern.rest_capture) {
                        auto middle = ctx.add(Expr{*type, SliceRange{subject, number(boundary),
                                                                   from_end(count - boundary), true}});
                        result.captures.push_back({*pattern.rest_capture, {middle, span}, pattern.capture_source});
                    }
                    if (i == count)
                        break;
                    const auto index = i < boundary ? number(i) : from_end(count - i);
                    const auto component = ctx.add(ArrayIndex{element, subject, index, true});
                    auto local = pattern.depends_on_capture ? extend(captures, result)
                                                            : std::vector<PattCapture>{};
                    auto matched = match_patt(pattern.parts[i], {component, span}, runtime, {}, local, comptime);
                    if (!matched)
                        return matched.error();
                    merge(result, std::move(*matched));
                }
                return result;
            }
            const auto element = array->element;
            return match_parts(static_cast<std::size_t>(array->extent), [&](std::size_t i) {
                return std::optional{project(element, i)};
            });
        }
        case PattOp::structure: {
            auto type = pattern.operand.value_or(subject.id);
            if (pattern.operand && ctx.type_of_value(subject.id) != type)
                return unmatched;
            const auto* structure = type_if<Struct>(&ctx[type]);
            if (!structure)
                return unmatched;
            std::vector<std::size_t> visible;
            for (std::size_t i = 0; i < structure->fields.size(); ++i)
                if (field_visible(structure->members, structure->fields[i], *pattern_subject_site))
                    visible.push_back(i);
            const bool compact = std::holds_alternative<StructInit>(ctx[subject.id]);
            const auto* scoped = runtime ? nullptr : std::get_if<InstanceInit>(&ctx[subject.id]);
            if (pattern.operand && !compact && !scoped && !runtime)
                return unmatched;
            std::vector<Position> pins;
            std::set<std::size_t> selected;
            bool missing = false;
            for (const auto& field : pattern.fields) {
                std::optional<std::size_t> position;
                if (field.position) {
                    const auto found = std::ranges::find(visible, *field.position);
                    if (found == visible.end())
                        missing = true;
                    else
                        position = static_cast<std::size_t>(found - visible.begin());
                }
                if (!position && !missing && !field.name.empty()) {
                    const auto* member = lookup_member(type, field.name, span);
                    const auto& fields = type_as<Struct>(ctx[type]).fields;
                    auto found = member ? std::ranges::find(fields, member->target) : fields.end();
                    if (found != fields.end()) {
                        position = static_cast<std::size_t>(
                            std::ranges::find(visible, static_cast<std::size_t>(found - fields.begin())) - visible.begin());
                        if (trace)
                            trace->pattern_fields.push_back({field.span, member->target,
                                OccurrenceRole::reference, member->declaration});
                    } else {
                        missing = true;
                        if (trace)
                            trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_field;
                    }
                }
                if (position && !selected.insert(*position).second)
                    missing = true;
                pins.push_back(position);
            }
            if (missing)
                return unmatched;

            std::map<CompentRef, std::optional<EntRef>> scoped_fields;
            std::optional<CompentRef> receiver;
            bool opaque = false;
            if (scoped && !pattern.parts.empty()) {
                receiver = scoped->instance.id;
                const auto& initializers = scoped->explicit_initializers;
                opaque = initializers.extent != initializers.writes.size();
                for (const auto& write : initializers.writes) {
                    auto [entry, unique] = scoped_fields.try_emplace(write.field, write.source);
                    if (!unique)
                        entry->second.reset();
                }
            }
            return match_parts(visible.size(), [&](std::size_t index) -> std::optional<EntRef> {
                const auto position = visible[index];
                const auto field = type_as<Struct>(ctx[type]).fields[position];
                if (!pattern.operand)
                    return EntRef{field, span};
                if (compact) {
                    const auto& args = std::get<StructInit>(ctx[subject.id]).arguments;
                    return ctx.field_initializer(field, args, position, subject.span);
                }
                if (runtime)
                    return project(ctx.region_of(field)->type, position);
                auto found = scoped_fields.find(field);
                if (found == scoped_fields.end())
                    return ctx.field_initializer(field, {}, position, subject.span, !opaque);
                const auto source = found->second;
                if (!source || ctx.is_literal(source->id))
                    return source;
                // Only expose inputs that can be used outside the construction scope.
                if (opaque || referenced_regions(SemTree{.tail = source}, ctx).contains(*receiver))
                    return {};
                return source;
            }, pins);
        }
        case PattOp::construction: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            "constructor pattern requires a compile-time subject"};
            if (ctx.is_literal(subject.id))
                return unmatched;
            auto check_exports = [&](Result<PattMatch> result) -> Result<PattMatch> {
                if (!result || result->captures.empty())
                    return result;
                const auto* initial = std::get_if<InstanceInit>(&ctx[subject.id]);
                if (!initial)
                    return result;
                SemTree exported;
                for (const auto& capture : result->captures)
                    exported.statements.emplace_back(DoStmt{capture.value});
                const auto references = referenced_regions(exported, ctx, true);
                if (references.contains(initial->instance.id))
                    return unmatched;
                const auto locals = declared_regions(initial->program, ctx);
                if (std::ranges::any_of(locals, [&](CompentRef local) { return references.contains(local); }))
                    return unmatched;
                return result;
            };
            if (!pattern.operand) {
                std::vector<std::optional<EntRef>> inputs;
                auto append = [&](const auto& parts) {
                    for (auto part : parts)
                        inputs.push_back(part);
                };
                const auto& constructor = ctx[subject.id];
                if (const auto* array = std::get_if<ArrayInit>(&constructor))
                    append(array->inputs ? *array->inputs : array->elements);
                else if (const auto* tuple = std::get_if<TupleInit>(&constructor))
                    append(tuple->parts);
                else if (const auto* structure = std::get_if<StructInit>(&constructor)) {
                    const auto& type = type_as<Struct>(ctx[structure->type]);
                    for (std::size_t i = 0; i < structure->arguments.size(); ++i)
                        if (field_visible(type.members, type.fields[i], *pattern_subject_site))
                            inputs.push_back(structure->arguments[i]);
                } else if (const auto* structure = std::get_if<InstanceInit>(&constructor)) {
                    const auto& type = type_as<Struct>(ctx[structure->type]);
                    inputs.resize(structure->explicit_initializers.extent);
                    for (const auto& entry : structure->explicit_initializers.writes)
                        if (field_visible(type.members, entry.field, *pattern_subject_site))
                            inputs[entry.position] = entry.source;
                } else if (const auto* enumeration = std::get_if<EnumInit>(&constructor)) {
                    if (enumeration->payload)
                        inputs.push_back(enumeration->payload);
                } else if (const auto* variant = std::get_if<UnionInit>(&constructor)) {
                    if (variant->initial)
                        inputs.push_back(variant->initial);
                } else {
                    return unmatched;
                }
                return check_exports(match_parts(inputs.size(), [&](std::size_t i) { return inputs[i]; }));
            }
            const auto type = *pattern.operand;
            const auto& structure = type_as<Struct>(ctx[type]);
            if (std::ranges::any_of(pattern.fields, [&](const auto& field) {
                    return !field_visible(structure.members, structure.fields[*field.position], *pattern_subject_site);
                }))
                return unmatched;
            const auto count = pattern.parts.size();
            auto match_inputs = [&](std::size_t extent, auto input_at) -> Result<PattMatch> {
                if (extent < count || (pattern.gaps.empty() && extent != count))
                    return unmatched;

                std::size_t next = 0;
                auto gap = pattern.gaps.begin();
                PattMatch matched;
                std::vector<PattCapture> available;
                if (pattern.depends_on_capture)
                    available.assign(captures.begin(), captures.end());
                // Each field already has a unique position. A gap changes
                // which position may follow the previous item.
                for (std::size_t i = 0; i < count; ++i) {
                    const bool skip = gap != pattern.gaps.end() && *gap == i;
                    if (skip)
                        ++gap;
                    const auto input = input_at(i);
                    if (input.position < next || (!skip && input.position != next) ||
                        input.position > extent - (count - i))
                        return unmatched;
                    auto result = match_patt(pattern.parts[i], input.source, false, {}, available);
                    if (!result)
                        return result.error();
                    if (!result->possible)
                        return unmatched;
                    if (pattern.depends_on_capture)
                        available.insert(available.end(), result->captures.begin(), result->captures.end());
                    merge(matched, std::move(*result));
                    next = input.position + 1;
                }
                return next == extent || gap != pattern.gaps.end() ? std::move(matched) : unmatched;
            };
            if (const auto* initial = std::get_if<StructInit>(&ctx[subject.id])) {
                if (initial->type != type ||
                    std::ranges::any_of(pattern.fields, [&](const auto& field) {
                        return *field.position >= initial->arguments.size();
                    }))
                    return unmatched;
                return match_inputs(initial->arguments.size(), [&](std::size_t i) {
                    const auto position = *pattern.fields[i].position;
                    const auto& arguments = std::get<StructInit>(ctx[subject.id]).arguments;
                    return InitializerInput{position, arguments[position]};
                });
            }
            const auto* initial = std::get_if<InstanceInit>(&ctx[subject.id]);
            if (!initial || ctx.region_of(initial->instance.id)->type != type)
                return unmatched;
            if (count == 0 && !pattern.gaps.empty())
                return PattMatch{};
            auto sequence = select_initializers(initial->explicit_initializers, structure, pattern);
            if (!sequence)
                return unmatched;
            return check_exports(match_inputs(sequence->extent, [&](std::size_t i) { return *sequence->inputs[i]; }));
        }
        case PattOp::bindings: {
            if (runtime)
                return Diag{DiagId::invalid_operation, span,
                            *pattern.binding_kind == Kind::space ? "binding pattern requires a compile-time space" :
                                "binding pattern requires a compile-time type"};
            const auto* bindings = [&]() -> const Bindings* {
                const auto& type = ctx[subject.id];
                switch (*pattern.binding_kind) {
                    case Kind::space:
                        if (const auto* item = std::get_if<Space>(&type)) return &item->exports;
                        break;
                    case Kind::structure:
                        if (const auto* item = type_if<Struct>(&type)) return &item->members;
                        break;
                    case Kind::enumeration:
                        if (const auto* item = type_if<Enum>(&type)) return &item->members;
                        break;
                    case Kind::union_:
                        if (const auto* item = type_if<Union>(&type)) return &item->members;
                        break;
                    default: break;
                }
                return nullptr;
            }();
            if (!bindings)
                return unmatched;
            Bindings members;
            for (const auto& binding : *bindings)
                if (!binding.name.empty() && member_visible(binding, *pattern_subject_site))
                    members.push_back(binding);
            std::vector<Position> pins;
            bool missing = false;
            for (const auto& field : pattern.fields) {
                Position position;
                if (!field.name.empty()) {
                    const auto* member = find_binding(members, field.name);
                    if (member) {
                        position = static_cast<std::size_t>(member - members.data());
                        if (trace)
                            trace->pattern_fields.push_back({field.span, member->target,
                                OccurrenceRole::reference, member->declaration});
                    } else {
                        missing = true;
                        if (trace)
                            trace->probes[{field.span.begin, field.span.end}] |= ProbeState::missing_member;
                    }
                }
                pins.push_back(position);
            }
            if (missing)
                return unmatched;
            return match_parts(members.size(), [&](std::size_t i) { return EntRef{members[i].target, span}; },
                               pins, nullptr, &members);
        }
        case PattOp::array_type:
        case PattOp::slice_type: {
            if (runtime)
                return unmatched;
            const auto* array = type_if<Array>(&ctx[subject.id]);
            const auto* slice = type_if<Slice>(&ctx[subject.id]);
            if ((pattern.op == PattOp::array_type && !array) ||
                (pattern.op == PattOp::slice_type && !slice))
                return unmatched;
            const auto element = array ? array->element : slice->element;
            const auto extent = array ? array->extent : 0;
            const auto index_enum = array ? array->index_enum : std::nullopt;
            return match_parts(pattern.parts.size(), [&](std::size_t i) {
                if (i == 0)
                    return EntRef{element, span};
                if (index_enum)
                    return EntRef{*index_enum, span};
                return EntRef{ctx.intern_literal(Number{ValueType::usize, static_cast<std::uint64_t>(extent)}), span};
            });
        }
        case PattOp::pointer_type: {
            const auto* pointer = type_if<Pointer>(&ctx[subject.id]);
            if (runtime || !pointer || (pattern.writable && !pointer->writable))
                return unmatched;
            return match_patt(pattern.parts.front(), {pointer->target, span}, false, {}, captures);
        }
        case PattOp::signature: {
            if (runtime)
                return unmatched;
            if (pattern.shapes)
                return pattern.shapes & compent_shape(subject.id, ctx) ? PattMatch{} : unmatched;
            std::vector<CompentRef> parameters;
            std::vector<std::string> labels;
            std::vector<std::optional<Span>> declarations;
            std::optional<CompentRef> result;
            auto tail_mode = parser::ParameterTail::none;
            if (pattern.signature_kind == Kind::form) {
                const auto* form = std::get_if<Form>(&ctx[subject.id]);
                if (!form)
                    return unmatched;
                parameters = form->parameters;
                tail_mode = form->tail;
                result = form->result;
                if (const auto* body = std::get_if<FormBody>(&form->body)) {
                    const auto& definition = std::get<parser::Form>((*body->source)[body->definition].as);
                    for (const auto& parameter : definition.parameters) {
                        labels.push_back(parameter.name.text);
                        declarations.push_back(parameter.name.span);
                    }
                }
            } else {
                auto type = subject.id;
                if (pattern.signature_kind == Kind::fnproto ||
                    (!pattern.signature_kind && std::holds_alternative<FnProto>(ctx[subject.id]))) {
                    const auto* proto = std::get_if<FnProto>(&ctx[subject.id]);
                    if (!proto)
                        return unmatched;
                    type = proto->signature;
                    labels = proto->names;
                    declarations = proto->declarations;
                    result = proto->result_proto;
                } else if (pattern.signature_kind == Kind::fn) {
                    const auto* fn = std::get_if<Fn>(&ctx[subject.id]);
                    if (!fn)
                        return unmatched;
                    type = fn->signature;
                    labels = fn->names;
                }
                const auto* signature = type_if<FnType>(&ctx[type]);
                if (!signature)
                    return unmatched;
                parameters = signature->parameters;
                tail_mode = signature->tail;
                if (!result)
                    result = signature->result;
            }
            if (tail_mode != parser::ParameterTail::none && pattern.repeats.empty() && pattern.gaps.empty())
                return unmatched;
            const auto count = pattern.fields.size();
            std::optional<CompentRef> result_pattern;
            if (pattern.parts.size() > count) {
                if (!result)
                    return unmatched;
                result_pattern = pattern.parts.back();
                pattern.parts.pop_back();
            }
            if (pattern.repeats.empty() && pattern.gaps.empty() && parameters.size() == count)
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& name = pattern.fields[i];
                    if (name.name.empty() || name.name == "_" || i >= labels.size() || labels[i] != name.name)
                        continue;
                    auto declaration = i < declarations.size() ? declarations[i] : std::nullopt;
                    record(name.span, parameters[i], OccurrenceRole::reference, declaration);
                }
            auto params = match_parts(parameters.size(), [&](std::size_t i) {
                return EntRef{parameters[i], span};
            }, {}, &labels);
            if (!params || !params->possible || !result_pattern)
                return params;
            auto local = extend(captures, *params);
            auto tail = match_patt(*result_pattern, {*result, span}, false, {}, local);
            if (!tail)
                return tail.error();
            auto combined = std::move(params).value();
            merge(combined, std::move(tail).value());
            return combined;
        }
        case PattOp::nominal: {
            const auto* type = type_if<Nominal>(&ctx[subject.id]);
            if (runtime || !type)
                return unmatched;
            return match_patt(pattern.parts.front(), {type->underlying, span}, false, {}, captures);
        }
        case PattOp::sum: {
            const auto* sum = type_if<SumType>(&ctx[subject.id]);
            if (runtime || !sum || (!pattern.unordered && sum->variants.size() != pattern.parts.size()))
                return unmatched;
            const auto variants = sum->variants;
            pattern.unordered = true;
            return match_parts(variants.size(), [&](std::size_t i) {
                return EntRef{std::get<EnumVariant>(ctx[variants[i]]).payload, span};
            });
        }
        case PattOp::concept_structure: {
            const auto* predicate = std::get_if<Concept>(&ctx[subject.id]);
            if (runtime || !predicate || !predicate->definition)
                return unmatched;
            const auto& definition = std::get<parser::Concept>(parsent[*predicate->definition].as);
            const auto count = pattern.relations.size();
            if (definition.requirements.size() < count ||
                (pattern.gaps.empty() && definition.requirements.size() != count))
                return unmatched;
            const auto prepared = predicate->requirements;
            semantic::LexicalScope captured{nullptr, predicate->captures};
            semantic::LexicalScope caller;
            if (predicate->form_caller) {
                caller.bindings = *predicate->form_caller;
                captured.form_caller = &caller;
            }
            PattMatch matched;
            std::size_t part_index = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& requirement = definition.requirements[i];
                if (requirement.exact != pattern.relations[i])
                    return unmatched;
                semantic::LexicalScope env{&captured};
                if (i < prepared.size() && prepared[i].scope)
                    env.bindings = *prepared[i].scope;
                for (auto ref : {requirement.subject, requirement.constraint}) {
                    auto part = pattern.parts[part_index++];
                    if (std::get<Patt>(ctx[part]).op == PattOp::any)
                        continue;
                    if (i >= prepared.size())
                        return unmatched;
                    const auto& resolved = ref == requirement.subject ? prepared[i].left : prepared[i].right;
                    auto operand = resolved ? Result<ConceptOperand>{ConceptOperand{*resolved}} :
                        probe_concept_operand(ref, env, ConceptProbeMode::structure);
                    if (!operand)
                        return operand.error();
                    const auto* value = std::get_if<EntRef>(&*operand);
                    if (!value)
                        return unmatched;
                    auto available = extend(captures, matched);
                    auto next = match_patt(part, *value, false, {}, available);
                    if (!next || !next->possible)
                        return next;
                    merge(matched, std::move(next).value());
                }
            }
            return matched;
        }
        case PattOp::expr_operation: {
            if (runtime || ctx.is_literal(subject.id))
                return unmatched;
            if (pattern.operation == "(" || pattern.operation == "arguments") {
                const auto* expr = std::get_if<Expr>(&ctx[subject.id]);
                const auto* call = expr ? std::get_if<FnCall>(&expr->as) : nullptr;
                if (!call)
                    return unmatched;
                if (pattern.operation == "arguments") {
                    const auto arguments = call->arguments;
                    return match_parts(arguments.size(), [&](std::size_t i) { return arguments[i]; });
                }
                auto callee = match_patt(pattern.parts[0], call->callee, false, {}, captures);
                if (!callee || !callee->possible)
                    return callee;
                auto available = extend(captures, *callee);
                auto arguments = match_patt(pattern.parts[1], subject, false, {}, available);
                if (!arguments)
                    return arguments.error();
                auto result = std::move(callee).value();
                merge(result, std::move(arguments).value());
                return result;
            }
            const auto operands = [&]() -> std::optional<std::pair<EntRef, EntRef>> {
                const auto& value = ctx[subject.id];
                if (pattern.operation == ".") {
                    if (const auto* field = std::get_if<FieldPlace>(&value))
                        return std::pair{EntRef{field->base, span}, EntRef{field->field, span}};
                    if (const auto* member = std::get_if<UnionMember>(&value))
                        return std::pair{member->base, EntRef{member->member, span}};
                }
                if (pattern.operation == "[")
                    if (const auto* index = std::get_if<ArrayIndex>(&value))
                        return std::pair{index->base, index->index};
                const auto* expr = std::get_if<Expr>(&value);
                if (!expr)
                    return std::nullopt;
                if (pattern.operation == "=") {
                    if (const auto* block = std::get_if<AssignmentExpr>(&expr->as); block && block->program.tail) {
                        const auto* tail = std::get_if<Expr>(&ctx[block->program.tail->id]);
                        if (tail)
                            expr = tail;
                    }
                    if (const auto* assign = std::get_if<Assign>(&expr->as))
                        return std::pair{assign->target, assign->source};
                }
                if (const auto* binary = std::get_if<BinaryExpr>(&expr->as))
                    if (binary_op(pattern.operation) == binary->op)
                        return std::pair{binary->lhs, binary->rhs};
                if (const auto* comparison = std::get_if<Comparison>(&expr->as)) {
                    constexpr std::pair<std::string_view, Relation> relations[] = {
                        {"==", Relation::equal}, {"!=", Relation::unequal}, {"<", Relation::less},
                        {">", Relation::greater}, {"<=", Relation::less_equal}, {">=", Relation::greater_equal},
                    };
                    if (comparison->boolean_xor ? pattern.operation == "xor" :
                        std::ranges::any_of(relations, [&](const auto& relation) {
                            return relation.first == pattern.operation && relation.second == comparison->relation;
                        }))
                        return std::pair{comparison->lhs, comparison->rhs};
                }
                if (const auto* logical = std::get_if<Conditional>(&expr->as))
                    if (logical->operation != LogicalOperator::none &&
                        logical->operation == logical_operator(pattern.operation)) {
                        const bool conjunction = logical->operation == LogicalOperator::short_and ||
                            logical->operation == LogicalOperator::bit_and;
                        return std::pair{logical->condition,
                                         conjunction ? logical->consequent : logical->alternative};
                    }
                return std::nullopt;
            }();
            if (!operands)
                return unmatched;
            return match_parts(2, [&](std::size_t i) { return i ? operands->second : operands->first; });
        }
        case PattOp::variant:
        case PattOp::sum_variant: {
            const auto type = ctx.type_of_value(subject.id);
            auto selected = pattern.operand;
            if (pattern.op == PattOp::sum_variant)
                selected = type ? ctx.sum_variant(*type, *pattern.operand) : std::nullopt;
            if (!selected || (assumed_variant && assumed_variant != selected))
                return unmatched;
            const auto variant = std::get<EnumVariant>(ctx[*selected]);
            if (auto init = std::get_if<EnumInit>(&ctx[subject.id])) {
                if (init->variant != *selected)
                    return unmatched;
                if (pattern.parts.empty())
                    return PattMatch{};
                return match_patt(pattern.parts.front(), *init->payload, runtime, {}, captures, comptime);
            }
            if (!runtime || type != variant.owner)
                return unmatched;
            PattMatch result;
            if (!assumed_variant)
                result.condition = variant_test(subject, variant);
            if (!pattern.parts.empty()) {
                auto next = match_patt(pattern.parts.front(), variant_payload(subject, variant), true, {}, captures, comptime);
                if (!next)
                    return next.error();
                merge(result, std::move(next).value());
            }
            return result;
        }
    }
    return unmatched;
}
} // namespace islang
