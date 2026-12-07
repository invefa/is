#pragma once
#include "semnode.hpp"
#include "linkage.hpp"
#include <map>
#include <set>

namespace islang {
class Compctx;

using FnCaptures = std::map<CompentRef, std::set<CompentRef>>;

// Captures name region descriptions; each closure binds them to its live storage.
FnCaptures find_captures(const SemTree& entry, const Compctx& ctx,
                         std::span<const FnExport> exports = {},
                         std::set<CompentRef>* fn_values = nullptr);
std::set<CompentRef> referenced_regions(const SemTree& entry, const Compctx& ctx,
                                        bool include_local = false);
std::set<CompentRef> declared_regions(const SemTree& entry, const Compctx& ctx);
} // namespace islang
