#pragma once
#include "compent_ref.hpp"
#include "report/result.hpp"
#include <cstddef>
#include <optional>
#include <string_view>

namespace islang {
namespace parser {
enum class ParsentRef : std::size_t;
struct Parsent;
}
namespace semantic {
struct LexicalScope;
}

enum class Kind {
    type, basetype, literal, construct, expr, region, name, scope, constscope, space, structure,
    tuple, pack, array, enumeration, union_, sumtype, fntype, fnproto, fn, form, kind, pattern, concept_, count,
};

class Compctx;
std::string_view kind_spelling(Kind kind);
std::string_view kind_member(Kind kind);
std::string_view kind_keyword(Kind kind);
std::optional<Kind> keyword_kind(std::string_view keyword);
Status bind_kinds(Compctx& ctx, semantic::LexicalScope& builtins, CompentRef definition);
std::optional<Kind> constraint_kind(CompentRef id, const Compctx& ctx);
CompentRef builtin_kind(const Compctx& ctx, const semantic::LexicalScope& builtins, Kind kind);
std::optional<Kind> kind_reference(const parser::Parsent& source, parser::ParsentRef ref);
bool fits_kind(CompentRef id, Kind kind, const Compctx& ctx);
std::optional<Kind> compent_kind(CompentRef id, const Compctx& ctx);

} // namespace islang
