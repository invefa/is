#pragma once
#include "elaborate.hpp"
#include <set>

namespace islang {
class Elaborator {
    const syntax::Tree&                 tree;
    std::shared_ptr<const syntax::Tree> source;
    Entities&                           entities;
    std::set<EntityId>                  owned;

    struct Pending {
        syntax::Ref        definition;
        const Environment* environment;
        bool               active{};
    };

    std::map<EntityId, Pending> pending;

    struct FunctionBody {
        syntax::Ref definition;
        Environment environment;
    };

    std::map<EntityId, FunctionBody> pending_functions;

    Status complete_function(EntityId id);
    Status elaborate_function_body(EntityId id, const FunctionBody& body);

    Result<EntityId> space(const syntax::Block& block, Environment& local, SourceSpan span);

    Result<EntityId> complete_binding(EntityId slot, SourceSpan where);

    Result<EntityId> path(const syntax::Path& path, const Environment& env);

    Result<ValueUse> use(syntax::Ref ref, const Environment& env);

    Result<ValueUse> integer_operand(syntax::Ref ref, const Environment& env);

    ValueUse as_value(ValueUse use);

    enum class Access { normal, raw };
    enum class Admission { unowned, constructed_here };

    Result<EntityId> resolve_name(EntityId id, SourceSpan span);

    Result<EntityId> force(EntityId id, SourceSpan span);

    Result<EntityId> type_of_form(syntax::Ref ref, const Environment& env);

    Result<EntityId> entity(syntax::Ref ref, const Environment& env, Access access = Access::normal,
                            bool* constructed_region = nullptr);

    Result<EntityId> call_function(const syntax::Call& form, const Environment& env,
                                   SourceSpan span);

    Result<EntityId> conditional(const syntax::Conditional& form, const Environment& env,
                                 SourceSpan span);

    Result<EntityId> binary_expression(const syntax::Binary& form, const Environment& env);

    Result<EntityId> region(const syntax::Let& form, const Environment& env, SourceSpan span,
                            bool* constructed_region);

    Result<EntityId> array_type(const syntax::Subscript& form, const Environment& env);

    Result<EntityId> tuple_type(const syntax::Tuple& form, const Environment& env);

    Result<EntityId> function(const syntax::Function& form, const Environment& env, SourceSpan span,
                              bool defer_body = false);

    Result<EntityId> construct(const syntax::Block& block, Environment& local, SourceSpan span);

    Status import(const syntax::Import& item, Environment& local);

    static Diagnostic unsupported_member(SourceSpan span);

    Result<std::optional<ValueUse>> declaration(const syntax::Declaration& decl, Environment& env,
                                                Admission admission = Admission::unowned);

public:
    Elaborator(std::shared_ptr<const syntax::Tree> input, Entities& entities)
        : tree(*input), source(std::move(input)), entities(entities) {}

    Result<Scope> body(const syntax::Block& block, Environment& env);

private:
    Result<ValueUse> runtime_value(syntax::Ref ref, const Environment& env);
};
} // namespace islang
