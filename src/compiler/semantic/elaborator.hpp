#pragma once
#include "elaborate.hpp"
#include <set>

namespace islang {
class Elaborator {
    const parser::Parsent&                 parsent;
    std::shared_ptr<const parser::Parsent> source;
    Compctx&                               ctx;
    std::set<CompentRef>                   owned;

    struct Pending {
        parser::ParsentRef     definition;
        const semantic::Scope* environment;
        bool                   active{};
    };

    std::map<CompentRef, Pending> pending;

    struct FunctionBody {
        parser::ParsentRef definition;
        semantic::Scope    environment;
    };

    std::map<CompentRef, FunctionBody> pending_functions;

    Status complete_function(CompentRef id);
    Status elaborate_function_body(CompentRef id, const FunctionBody& body);

    Result<CompentRef> space(const parser::Scope& block, semantic::Scope& local, Span span);

    Result<CompentRef> complete_binding(CompentRef slot, Span where);

    Result<CompentRef> path(const parser::Path& path, const semantic::Scope& env);

    Result<EntRef> use(parser::ParsentRef ref, const semantic::Scope& env);

    Result<EntRef> integer_operand(parser::ParsentRef ref, const semantic::Scope& env);

    EntRef as_value(EntRef use);

    enum class Access { normal, raw };
    enum class Admission { unowned, constructed_here };

    Result<CompentRef> resolve_name(CompentRef id, Span span);

    Result<CompentRef> force(CompentRef id, Span span);

    Result<CompentRef> elaborate_type(parser::ParsentRef ref, const semantic::Scope& env);

    Result<CompentRef> elaborate_compent(parser::ParsentRef ref, const semantic::Scope& env,
                                         Access access             = Access::normal,
                                         bool*  constructed_region = nullptr);

    Result<CompentRef> call_function(const parser::FnCall& form, const semantic::Scope& env,
                                     Span span);

    Result<CompentRef> conditional(const parser::Conditional& form, const semantic::Scope& env,
                                   Span span);

    Result<CompentRef> binary_expression(const parser::Binary& form, const semantic::Scope& env);

    Result<CompentRef> region(const parser::Let& form, const semantic::Scope& env, Span span,
                              bool* constructed_region);

    Result<CompentRef> array_type(const parser::Subscript& form, const semantic::Scope& env);

    Result<CompentRef> tuple_type(const parser::Tuple& form, const semantic::Scope& env);

    Result<CompentRef> function(const parser::Fn& form, const semantic::Scope& env, Span span,
                                bool defer_body = false);

    Result<CompentRef> construct(const parser::Scope& block, semantic::Scope& local, Span span);

    Status import(const parser::Import& item, semantic::Scope& local);

    static Diag invalid_struct_statement(Span span);

    Result<std::optional<EntRef>> declaration(const parser::Declaration& decl, semantic::Scope& env,
                                              Admission admission = Admission::unowned);

public:
    Elaborator(std::shared_ptr<const parser::Parsent> input, Compctx& ctx)
        : parsent(*input), source(std::move(input)), ctx(ctx) {}

    Result<SemTree> body(const parser::Scope& block, semantic::Scope& env);

private:
    Result<EntRef> runtime_value(parser::ParsentRef ref, const semantic::Scope& env);
};
} // namespace islang
