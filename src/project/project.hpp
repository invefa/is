#pragma once
#include "semantic/entity.hpp"
#include "vm/vm.hpp"
#include <map>

namespace islang {
class Projector {
    Program program;
    struct Local { std::int32_t slot; bool initialized; };
    std::map<Id, Local> locals;
public:
    std::optional<Diagnostic> declare_region(Id id, const std::vector<Entity>& entities, SourceSpan span);
    std::optional<Diagnostic> write(Id id, const std::vector<Entity>& entities, SourceSpan span);
    std::optional<Diagnostic> value(ValueUse use, const std::vector<Entity>& entities);
    void discard(SourceSpan span);
    Program finish(bool has_value, SourceSpan span);
};
}
