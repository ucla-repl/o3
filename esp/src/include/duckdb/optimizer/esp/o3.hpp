//===----------------------------------------------------------------------===//
//                         DuckDB
//
// duckdb/optimizer/esp/o3.hpp
//
//
//===----------------------------------------------------------------------===//

#pragma once

#include "duckdb/optimizer/esp/hypergraph.hpp"

namespace duckdb {

//! One tree edge: the parent this child attaches to, and the join-key
//! equivalence class (vertex id) the attachment was made through. The vid
//! is what `fill()` reads to find each endpoint's `ColumnBinding` at the
//! edge in O(1) (via `Hyperedge::binding_per_vertex`).
struct TreeEdge {
	idx_t parent = 0;
	idx_t vid = 0;
	TreeEdge() = default;
	TreeEdge(idx_t parent_p, idx_t vid_p) : parent(parent_p), vid(vid_p) {
	}
};

//! Result of O3 (Algorithm 1): the size-first tree of one connected component.
struct O3Result {
	idx_t root = 0;
	bool has_root = false;
	//! child → (parent, vid): `parent(r')` of Algorithm 1. The vid carries
	//! the specific vertex the MCS pick traversed when claiming this child.
	unordered_map<idx_t, TreeEdge> parent_edge;
	//! parent → children, in insertion order from `parent_edge`: `children(r)`
	//! of Algorithm 2. Siblings are not sorted DESC by cardinality, since
	//! the backward stage (top-down pass) is order-insensitive.
	unordered_map<idx_t, vector<idx_t>> children;
};

//! O3 (Algorithm 1): sort the relations by size, then run maximum cardinality
//! search (MCS). Returns the size-first tree. Two adaptations vs. the base
//! algorithm:
//!   (1) outer/mark/delim edges contribute hyperedge-vertex incidence; the
//!       per-direction protect flags are consulted later when filling
//!       forward/backward edges (handled by the caller).
//!   (2) `estimated_cardinality` replaces the abstract "size" used for root
//!       selection, and the root is chosen protection-aware (Section 6). The
//!       DESC-by-cardinality sibling sort is omitted (see `children`).
O3Result RunO3(const Hypergraph &hg);

} // namespace duckdb
