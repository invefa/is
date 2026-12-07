#pragma once

#include "runtime.hpp"
#include "compiler/compctx.hpp"
#include <iosfwd>
#include <map>
#include <set>

namespace islang::native_c {
std::string identifier(std::string_view spelling);
std::string c_string(std::string_view value, bool octal = false);
std::string scalar_type(ValueType type);
std::string scalar(Runtime& runtime, const Scalar& value);
std::string arithmetic(Runtime& runtime, BinaryOp op, ValueType type, std::string_view left, std::string_view right);
std::string comparison(Runtime& runtime, Relation op, ValueType type, std::string_view left, std::string_view right);

class Types {
    const Compctx& ctx;
    Runtime& runtime;
    std::map<CompentRef, std::string> names;
    std::map<CompentRef, CompentRef> slices;
    std::set<CompentRef> used;
    std::set<CompentRef> cells;
    std::set<CompentRef> snapshots;
    std::set<CompentRef> print_types;

    void use(CompentRef id);
    void definition(CompentRef id, std::ostream& out, std::set<CompentRef>& emitted) const;
    void ownership(CompentRef id, std::ostream& out, bool retain) const;
    void print(CompentRef id, std::ostream& out) const;

public:
    Types(const Compctx& ctx, const Bindings& bindings, Runtime& runtime);
    CompentRef underlying(CompentRef id) const;
    std::string name(CompentRef id) const;
    std::string type(CompentRef id);
    std::string result(CompentRef id);
    CompentRef parameter(const FnType& fn, std::size_t position) const;
    std::string field(CompentRef id, std::size_t index) const;
    std::string payload(CompentRef id) const;
    std::vector<CompentRef> variants(CompentRef id) const;
    bool tag_only(CompentRef id) const;
    std::string enumerator(CompentRef id, std::size_t index) const;

    bool managed(CompentRef id) const;
    std::string cell(CompentRef id);
    std::string snapshot(CompentRef id);
    std::string print_function(CompentRef id);
    void write(std::ostream& out) const;
};
} // namespace islang::native_c
