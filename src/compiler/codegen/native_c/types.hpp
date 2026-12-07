#pragma once

#include "runtime.hpp"
#include "compiler/compctx.hpp"
#include <iosfwd>
#include <map>
#include <set>

namespace islang::native_c {
std::string identifier(std::string_view spelling);
std::string numbered(std::string_view prefix, std::size_t index, std::string_view binding = {});
std::string c_string(std::string_view value, bool octal = false);
std::string scalar_type(ValueType type);
std::string scalar(Runtime& runtime, const Scalar& value);
std::string arithmetic(Runtime& runtime, BinaryOp op, ValueType type, std::string_view left, std::string_view right);
std::string comparison(Runtime& runtime, Relation op, ValueType type, std::string_view left, std::string_view right);

enum class Ownership { retain, release };

class Types {
public:
    using FnNumbers = std::map<CompentRef, std::vector<std::pair<std::string, std::size_t>>>;

private:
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
    void write_ownership(CompentRef id, std::ostream& out, Ownership op) const;
    void print(CompentRef id, std::ostream& out, const FnNumbers& functions) const;
    void use_printer(CompentRef id);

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
    static std::string_view tag_type(std::size_t max_tag);
    // Zero is reserved for cleared tagged values; language variant indices stay zero-based.
    static std::size_t stored_tag(std::size_t index) { return index + 1; }
    std::string enumerator(CompentRef id, std::size_t index) const;

    bool managed(CompentRef id) const;
    std::string ownership_name(CompentRef id, Ownership op) const;
    std::string cell(CompentRef id);
    std::string snapshot(CompentRef id);
    std::string print_value(CompentRef id, std::string_view expression);
    void write(std::ostream& out) const;
    void write_printers(std::ostream& out, const FnNumbers& functions) const;
};
} // namespace islang::native_c
