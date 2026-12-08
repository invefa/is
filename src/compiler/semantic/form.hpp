#pragma once
#include "lexical_scope.hpp"
#include "compiler/syntax/astnode.hpp"
#include <memory>

namespace islang {
enum class BuiltinForm { assert_ };

struct FormBody {
    std::shared_ptr<const parser::Parsent> source;
    parser::ParsentRef                     definition;
    Bindings                               captures;
    std::shared_ptr<const Bindings>         form_caller{};
};

struct Form {
    std::vector<CompentRef>             parameters;
    std::optional<CompentRef>            result;
    std::variant<FormBody, BuiltinForm> body;
    parser::ParameterTail tail{};
    std::optional<std::size_t> repeated{};
    std::vector<std::size_t> external{};
    std::vector<std::size_t> inferred{};
    std::vector<std::optional<CompentRef>> defaults{};
};
} // namespace islang
