#pragma once
#include "diag.hpp"
#include <type_traits>
#include <variant>
#include <utility>

namespace islang {
template <class T, class Error = Diag> class [[nodiscard]] Result {
    std::variant<T, Error> storage;

public:
    Result(T value) : storage(std::move(value)) {}

    Result(Error error) : storage(std::move(error)) {}

    template <class Failure>
        requires (!std::is_same_v<Error, Diag> &&
                  !std::is_same_v<std::remove_cvref_t<Failure>, T> &&
                  std::is_constructible_v<Error, Failure&&>)
    Result(Failure&& error) : storage(std::in_place_type<Error>, std::forward<Failure>(error)) {}

    explicit operator bool() const {
        return std::holds_alternative<T>(storage);
    }

    const T& operator*() const {
        return std::get<T>(storage);
    }

    const T* operator->() const {
        return &**this;
    }

    T value() && {
        return std::get<T>(std::move(storage));
    }

    const Error& error() const {
        return std::get<Error>(storage);
    }
};

using Status = Result<std::monostate>;
} // namespace islang
