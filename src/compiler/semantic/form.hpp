#pragma once
#include "scope.hpp"
#include "compiler/parser/astnode.hpp"
#include <memory>

namespace islang {
enum class Kind {
    type, basetype, literal, expr, region, name, scope, constscope, space, structure,
    tuple, array, enumeration, union_, fntype, fnproto, fn, form, kind,
};

class Compctx;
std::string_view kind_spelling(Kind kind);
std::string_view kind_member(Kind kind);
void bind_kinds(Compctx& ctx, semantic::Scope& builtins);
CompentRef builtin_kind(const Compctx& ctx, const semantic::Scope& builtins, Kind kind);
std::optional<Kind> kind_reference(const parser::Parsent& source, parser::ParsentRef ref);
bool fits_kind(CompentRef id, Kind kind, const Compctx& ctx);
std::optional<Kind> entity_kind(CompentRef id, const Compctx& ctx);

enum class BuiltinForm { assert_ };

struct FormBody {
    std::shared_ptr<const parser::Parsent> source;
    parser::ParsentRef                     definition;
    Bindings                               captures;
};

struct Form {
    std::vector<CompentRef>             parameters;
    std::optional<CompentRef>            result;
    std::variant<FormBody, BuiltinForm> body;
};
} // namespace islang
