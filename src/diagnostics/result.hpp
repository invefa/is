#pragma once
#include "diagnostic.hpp"
#include <variant>
#include <utility>

namespace islang {
template <class T> class [[nodiscard]] Result {
    std::variant<T, Diagnostic> storage;

public:
    Result(T value) : storage(std::move(value)) {}

    Result(Diagnostic error) : storage(std::move(error)) {}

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

    const Diagnostic& error() const {
        return std::get<Diagnostic>(storage);
    }
};

using Status = Result<std::monostate>;
} // namespace islang
