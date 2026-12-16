//===----------------------------------------------------------------------===//
//                         DuckDB
//
// duckdb/optimizer/esp/hypergraph.hpp
//
//
//===----------------------------------------------------------------------===//

#pragma once

#include "duckdb/optimizer/predicate_transfer/table_operator_namager.hpp"
#include "duckdb/optimizer/predicate_transfer/transfer_graph_manager.hpp"
#include "duckdb/planner/column_binding.hpp"
#include "duckdb/planner/logical_operator.hpp"

#include <utility>

namespace duckdb {

//! Per-side protection flags for a single canonical join predicate. Names
//! follow the `JoinRecord` convention: `left_protected` corresponds to the
//! `left_binding` side of the (ordered) key, `right_protected` to the right.
struct JoinProtectionFlags {
	bool left_protected = false;
	bool right_protected = false;
};

//! Hash for an *ordered* pair of column bindings. Used as the key of
//! `Hypergraph::canonical_join_protections_`. Order is meaningful: the map
//! stores each direct JR exactly once in its original (left, right)
//! orientation; `LookupCanonicalProtection` probes both orientations at
//! query time. Mirrors the xor+shift pattern of `ColumnBindingHashFunc`.
struct BindingPairHash {
	size_t operator()(const std::pair<ColumnBinding, ColumnBinding> &p) const {
		ColumnBindingHashFunc h;
		return h(p.first) ^ (h(p.second) << 1);
	}
};

//! One = join condition between two tables. Mirrors the per-condition record
//! built in transfer_graph_manager.cpp::ExtractEdgesInfo. (1) Outer/mark/delim
//! joins are kept here with `protect_left`/`protect_right` set, instead of
//! being excluded — the edge still exists, just one direction is blocked.
struct JoinRecord {
	idx_t left_table = 0;
	idx_t right_table = 0;
	ColumnBinding left_binding;
	ColumnBinding right_binding;
	LogicalType return_type;
	bool protect_left = false;
	bool protect_right = false;
};

//! One hyperedge per table. `vertices` are join-key equivalence-class ids
//! (transitive closure of `=` between bindings). This is the MCS input
//! hypergraph `h`.
struct Hyperedge {
	idx_t table_idx = 0;
	LogicalOperator *op = nullptr;
	idx_t cardinality = 0;
	//! Per-table BF-flow counters, summed over the JoinRecords incident to
	//! this table. "Preserved" means the table is the side of an outer/
	//! mark/delim join whose rows must survive even without a match (so a
	//! BF aimed at it would drop rows we must keep). Each incident JR is
	//! classified by what BF traffic it permits at this endpoint:
	//!   - protection_score: this table wants to BF out, but the *other*
	//!     side is preserved — outflow blocked.
	//!   - exposure_score:   this table can BF out — the other side is
	//!     filterable. (Complement of protection_score; per JR exactly
	//!     one of the two increments, so their sum = this table's degree
	//!     in `joins`.)
	//!   - absorption_score: this table can be filtered by a BF from the
	//!     other side — i.e. this side itself is not preserved.
	//!     Independent of exposure: an INNER JR increments both endpoints'
	//!     absorption and exposure; an OUTER JR increments neither.
	idx_t protection_score = 0;
	idx_t exposure_score = 0;
	idx_t absorption_score = 0;
	unordered_set<idx_t> vertices;
	//! Representative `(ColumnBinding, LogicalType)` this table uses at each
	//! of its vertices. Populated in `Build` next to `vertices`. Last-write-
	//! wins on collision is safe: a collision means two of this table's
	//! bindings already share a vid, which only happens when they are in the
	//! same `=` equivalence class — i.e. semantically equal in the result
	//! set, so either binding yields the same BF. Composite-key joins (e.g.
	//! `A.x = B.y AND A.w = B.z`) produce *different* vids and hence
	//! co-exist here without overwrite; `fill()` iterates shared vids to
	//! emit all keys into a single GraphEdge.
	unordered_map<idx_t, std::pair<ColumnBinding, LogicalType>> binding_per_vertex;
	//! (2) Only filtered/intermediate tables qualify as the O3 root (root candidate, Section 6) — mirrors
	//! `LargestRootUpdated` in transfer_graph_manager.cpp.
	bool root_candidate = false;
};

//! Builds the query hypergraph used by O3, with the protection flags and the
//! exposure / protection / absorption scores of Section 6 (see also Appendix B).
//! Reuses `TableOperatorManager` for plan
//! walking and column-binding renaming.
class Hypergraph {
public:
	Hypergraph(ClientContext &context, TableOperatorManager &tom)
	    : context(context), table_operator_manager(tom) {
	}

	ClientContext &context;
	TableOperatorManager &table_operator_manager;

	unordered_map<idx_t, Hyperedge> edges;
	vector<JoinRecord> joins;
	//! For each table, the other tables it shares a PK-FK relationship with.
	//! Populated from the catalog in `Build`. Tables without catalog info
	//! (parquet scans, CTEs, …) simply don't appear → safe / conservative.
	//! Used by `LeafPrune`'s PK-FK join guard.
	unordered_map<idx_t, unordered_set<idx_t>> pk_fk_partners;

	//! Walk `plan`, extract tables + = joins, classify root candidates,
	//! and populate `pk_fk_partners` from foreign-key constraints.
	bool Build(LogicalOperator &plan);

	//! Canonical root of `b`'s unprotected-only equivalence class — the
	//! transitive closure of equi-join bindings linked by joins whose
	//! neither side is protected (no LEFT/RIGHT/OUTER/MARK/DELIM). Two
	//! bindings are in the same unprotected group iff they share a root.
	//! Bindings never seen in an unprotected equi-join return themselves
	//! (each is its own singleton). O(1) amortized — backed by the flat
	//! map `unprotected_root_of_` populated at the end of `Build`.
	ColumnBinding FindUnprotectedRoot(const ColumnBinding &b) const;

	//! Inferred protection between two bindings via the canonical-predicate
	//! hashmap. Returns true and fills `out` iff some direct JR exists
	//! whose canonicalized endpoints match the canonicalized (a, b) in
	//! either orientation. When true, `out.left_protected` always refers
	//! to `a`'s side and `out.right_protected` to `b`'s side — the
	//! implementation swaps flags internally if the match is on the
	//! reverse orientation. O(1) amortized (≤2 hash probes).
	bool LookupCanonicalProtection(const ColumnBinding &a, const ColumnBinding &b,
	                               JoinProtectionFlags &out) const;

	//! Resolves protection between two bindings that share an all-joins
	//! vertex — the common case for tree-edge filling. Three outcomes:
	//!   - same unprotected group → returns true, `out = {false, false}`
	//!     (BF flows both ways unconditionally).
	//!   - direct canonical JR    → returns true, `out` = its flags with
	//!     `left_protected` on `a`'s side, `right_protected` on `b`'s.
	//!   - transitive-only via all-joins UF, no direct JR evidence →
	//!     returns false; caller should conservatively skip the key.
	//! Folds the two-step `FindUnprotectedRoot` + `LookupCanonicalProtection`
	//! pattern used at the fill / Deepen sites and pays the UF lookup once.
	bool ResolveProtection(const ColumnBinding &a, const ColumnBinding &b, JoinProtectionFlags &out) const;

private:
	//! Flat per-binding root, populated at the end of `Build` by flattening
	//! the unprotected-only union-find. Absent keys denote singletons
	//! (binding wasn't touched by any unprotected equi-join).
	unordered_map<ColumnBinding, ColumnBinding, ColumnBindingHashFunc> unprotected_root_of_;

	//! Canonical-predicate table. One entry per direct JR, keyed by
	//! (FindUnprotectedRoot(left_binding), FindUnprotectedRoot(right_binding)).
	//! The key preserves the JR's original left/right orientation, and the
	//! value's `left_protected`/`right_protected` follow the same
	//! convention. Reverse-orientation lookups are handled at query time
	//! (`LookupCanonicalProtection` does a second probe with swapped
	//! flags), so the map stores each predicate exactly once. If multiple
	//! direct JRs canonicalize to the same key (e.g. two LEFT joins
	//! through different unprotected-group-mates), per-side flags are
	//! OR-merged — conservative: any direct evidence that a side is
	//! protected wins. Self-loop entries (root_a == root_b) are skipped:
	//! they'd come from joins entirely inside one unprotected group and
	//! carry no cross-group protection information.
	unordered_map<std::pair<ColumnBinding, ColumnBinding>, JoinProtectionFlags, BindingPairHash>
	    canonical_join_protections_;
};

} // namespace duckdb
