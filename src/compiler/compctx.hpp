#pragma once
#include "base/value.hpp"
#include "compiler/semantic/compent.hpp"
#include <map>

namespace islang {
class Compctx {
    std::vector<Compent> compents{Basetype{ValueType::i32}, Unit{}, Basetype{ValueType::boolean},
                                  Literal{false}, Literal{true}};
    std::map<std::int32_t, CompentRef> integers;
    bool equivalent_regions(const std::vector<CompentRef>& left_regions, const Bindings& left_names,
                            const std::vector<CompentRef>& right_regions,
                            const Bindings&                right_names) const;

public:
    static constexpr CompentRef i32_type{0};
    static constexpr CompentRef unit{1};
    static constexpr CompentRef bool_type{2};

    static constexpr CompentRef boolean(bool value) {
        return value ? CompentRef{4} : CompentRef{3};
    }

    ValueType value_type_of(CompentRef id) const;

    // CompentRef stays valid when the compent table grows. A borrowed Compent can be invalidated.
    const Compent& operator[](CompentRef id) const {
        return compents[static_cast<std::size_t>(id)];
    }

    CompentRef add(Compent value);

    void bind_name(CompentRef id, CompentRef target) {
        std::get<Name>(compents[static_cast<std::size_t>(id)]).target = target;
    }

    void complete_fn(CompentRef id, EntRef body) {
        std::get<Fn>(compents[static_cast<std::size_t>(id)]).body = body;
    }

    ConstScope& constscope(CompentRef id) {
        return std::get<ConstScope>(compents[static_cast<std::size_t>(id)]);
    }

    CompentRef integer(std::int32_t value);
    bool       is_type(CompentRef id) const;

    template <class T> CompentRef intern_type(T type) {
        for (std::size_t i = 0; i < compents.size(); ++i)
            if (auto prior = std::get_if<T>(&compents[i]); prior && *prior == type)
                return CompentRef{i};
        return add(std::move(type));
    }

    CompentRef                intern_struct(Struct value);
    CompentRef                intern_union(Union value);
    CompentRef                intern_enum(const Bindings& payloads);
    std::optional<CompentRef> type_of_value(CompentRef id) const;
    ValueType                 value_type(CompentRef id) const;
};
} // namespace islang
