//===----------------------------------------------------------------------===//
//                         DuckDB
//
// duckdb/optimizer/esp/deepen_prune.hpp
//
//
//===----------------------------------------------------------------------===//

#pragma once

#include "duckdb/optimizer/esp/o3.hpp"

namespace duckdb {

//! Deepen (Algorithm 2; protection-aware as in Algorithm 4): reshape the bushy
//! size-first tree produced by O3 into the deep tree.
//! Mutates `parent_edge` in place; reads `children` for the best-first order.
//! If `visit_order` is non-null, records the order nodes are popped (root
//! first). That order places every reattached (deepened) parent before its
//! child AND every size-first parent before its child, so it is a valid
//! transfer_order for both stages. Protected-suppressed children are never
//! popped, so they are absent here and must be appended by the caller.
void Deepen(unordered_map<idx_t, TreeEdge> &parent_edge, const unordered_map<idx_t, vector<idx_t>> &children,
            idx_t root, const Hypergraph &hg, vector<idx_t> *visit_order = nullptr);

//! Leaf-Prune (Algorithm 3): repeatedly remove a leaf that carries no
//! base-table filter and joins its parent on a PK-FK / FK-PK edge, until no
//! such leaf remains. The PK-FK test reads `Hypergraph::pk_fk_partners`;
//! tables without catalog FK info are never pruned.
void LeafPrune(unordered_map<idx_t, TreeEdge> &parent_edge, const Hypergraph &hg);

} // namespace duckdb
