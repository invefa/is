#pragma once
#include "scope.hpp"
#include "compiler/parser/astnode.hpp"
#include <memory>

namespace islang {
enum class Kind {
    type, basetype, literal, expr, region, name, scope, constscope, space, structure,
    tuple, array, enumeration, union_, fntype, fnproto, fn, form,
};

std::string_view kind_spelling(Kind kind);

enum class BuiltinForm { assert_ };

struct FormBody {
    std::shared_ptr<const parser::Parsent> source;
    parser::ParsentRef                     definition;
    Bindings                               captures;
};

struct Form {
    std::vector<Kind>                   parameters;
    Kind                                result;
    std::variant<FormBody, BuiltinForm> body;
};
} // namespace islang
