#include "duckdb/optimizer/esp/hypergraph.hpp"

#include "duckdb/catalog/catalog_entry/table_catalog_entry.hpp"
#include "duckdb/parser/constraints/foreign_key_constraint.hpp"
#include "duckdb/planner/expression/bound_columnref_expression.hpp"
#include "duckdb/planner/operator/logical_comparison_join.hpp"
#include "duckdb/planner/operator/logical_get.hpp"

// For the ESP_DBG-gated diagnostic dumps below. Negligible cost when disabled
// (one getenv per Build call); see README for the env-var contract.
#include <cstdlib>
#include <iostream>

namespace duckdb {

namespace {

struct CBHash {
	size_t operator()(const ColumnBinding &b) const {
		return std::hash<uint64_t> {}(b.table_index) ^ (std::hash<uint64_t> {}(b.column_index) << 1);
	}
};

//! Tiny union-find on column bindings. Mirrors UnionBindings/FindBindingRoot
//! in transfer_graph_manager.cpp, but unified across all join types — outer
//! joins still merge equivalence classes, since they join on the same key.
//! The per-direction protect flag on the JoinRecord governs BF flow, not the
//! hypergraph connectivity.
struct UF {
	unordered_map<ColumnBinding, ColumnBinding, CBHash> parent;
	ColumnBinding Find(const ColumnBinding &b) {
		auto it = parent.find(b);
		if (it == parent.end()) {
			parent[b] = b;
			return b;
		}
		if (it->second == b) {
			return b;
		}
		ColumnBinding r = Find(it->second);
		parent[b] = r;
		return r;
	}
	void Unite(const ColumnBinding &a, const ColumnBinding &b) {
		ColumnBinding ra = Find(a);
		ColumnBinding rb = Find(b);
		if (!(ra == rb)) {
			parent[rb] = ra;
		}
	}
};

} // namespace

bool Hypergraph::Build(LogicalOperator &plan) {
	auto join_ops = table_operator_manager.ExtractOperators(plan);
	if (table_operator_manager.table_operators.size() < 2) {
		return false;
	}

	// 1. One Hyperedge per table.
	for (auto &p : table_operator_manager.table_operators) {
		auto &h = edges[p.first];
		h.table_idx = p.first;
		h.op = p.second;
		h.cardinality = p.second->estimated_cardinality;
	}

	// 2. Walk = join conditions, build JoinRecords with protect flags.
	UF uf;
	// Second union-find restricted to *unprotected* equi-joins. Unlike the
	// all-types `uf` above, this one only unites bindings whose join has
	// neither side null-protected (no LEFT/RIGHT/OUTER/MARK/DELIM). Mirrors
	// the `if (!edge->protect_left && !edge->protect_right) UnionBindings(...)`
	// gate in transfer_graph_manager.cpp's ExtractEdgesInfo. Local to Build();
	// its result is materialized below into `unprotected_root_of_`.
	UF unprotected_group_uf;
	for (auto &join_ref : join_ops) {
		auto &join = join_ref.get();
		if (join.type != LogicalOperatorType::LOGICAL_COMPARISON_JOIN &&
		    join.type != LogicalOperatorType::LOGICAL_DELIM_JOIN) {
			continue;
		}
		auto &cj = join.Cast<LogicalComparisonJoin>();
		for (auto &cond : cj.conditions) {
			if (cond.comparison != ExpressionType::COMPARE_EQUAL ||
			    cond.left->type != ExpressionType::BOUND_COLUMN_REF ||
			    cond.right->type != ExpressionType::BOUND_COLUMN_REF) {
				continue;
			}
			auto lb = table_operator_manager.GetRenaming(cond.left->Cast<BoundColumnRefExpression>().binding);
			auto rb = table_operator_manager.GetRenaming(cond.right->Cast<BoundColumnRefExpression>().binding);
			if (!table_operator_manager.GetTableOperator(lb.table_index) ||
			    !table_operator_manager.GetTableOperator(rb.table_index)) {
				continue;
			}

			JoinRecord r;
			r.left_table = lb.table_index;
			r.right_table = rb.table_index;
			r.left_binding = lb;
			r.right_binding = rb;
			r.return_type = cond.left->return_type;

			// (1) Outer/mark/delim — set per-direction protect flags, keep the edge.
			if (cj.type == LogicalOperatorType::LOGICAL_COMPARISON_JOIN) {
				switch (cj.join_type) {
				case JoinType::LEFT:
					r.protect_left = true;
					break;
				case JoinType::RIGHT:
					r.protect_right = true;
					break;
				case JoinType::OUTER:
					r.protect_left = true;
					r.protect_right = true;
					break;
				case JoinType::MARK:
					r.protect_right = true;
					break;
				case JoinType::INNER:
				case JoinType::SEMI:
				case JoinType::RIGHT_SEMI:
					break;
				default:
					continue;
				}
			} else {
				if (cj.delim_flipped == 0) {
					r.protect_left = true;
				} else {
					r.protect_right = true;
				}
			}

			// --- Diagnostic dump — set ESP_DBG=1 to print every
			// JoinRecord's table/type/protect-flag origin to stderr.
			if (std::getenv("ESP_DBG")) {
				auto name_of = [&](idx_t id) {
					auto *op = table_operator_manager.GetTableOperator(id);
					if (!op) return std::string("?");
					auto params = op->ParamsToString();
					return params.contains("Table") ? params.at("Table") : std::string("Unknown");
				};
				const char *jt_name = "?";
				switch (cj.join_type) {
				case JoinType::INNER: jt_name = "INNER"; break;
				case JoinType::LEFT: jt_name = "LEFT"; break;
				case JoinType::RIGHT: jt_name = "RIGHT"; break;
				case JoinType::SEMI: jt_name = "SEMI"; break;
				case JoinType::RIGHT_SEMI: jt_name = "RIGHT_SEMI"; break;
				case JoinType::MARK: jt_name = "MARK"; break;
				default: jt_name = "OTHER"; break;
				}
				std::cerr << "[HG_DBG] JoinRecord: JR.left=" << name_of(r.left_table)
				          << " JR.right=" << name_of(r.right_table)
				          << " join_type=" << jt_name
				          << " op_type=" << (cj.type == LogicalOperatorType::LOGICAL_DELIM_JOIN ? "DELIM" : "COMP")
				          << " protect_left=" << r.protect_left
				          << " protect_right=" << r.protect_right << "\n";
			}
			if (r.protect_left) {
				edges[r.right_table].protection_score++;
			} else {
				edges[r.right_table].exposure_score++;
			}
			if (r.protect_right) {
				edges[r.left_table].protection_score++;
			} else {
				edges[r.left_table].exposure_score++;
			}
			// Absorption: this endpoint can be filtered by the other side's BF
			// iff this endpoint itself is not preserved.
			if (!r.protect_left) {
				edges[r.left_table].absorption_score++;
			}
			if (!r.protect_right) {
				edges[r.right_table].absorption_score++;
			}
			joins.push_back(r);
			uf.Unite(lb, rb);
			// Same key, but only when the join itself leaves both sides BF-eligible.
			// This populates the unprotected-only equivalence classes used by
			// FindUnprotectedRoot / LookupCanonicalProtection.
			if (!r.protect_left && !r.protect_right) {
				unprotected_group_uf.Unite(lb, rb);
			}
		}
	}
	if (joins.empty()) {
		return false;
	}

	// 2b. Materialize each binding's unprotected-group root once, so subsequent
	// FindUnprotectedRoot calls avoid UF traversal. Path compression inside
	// `Find` keeps each call amortized O(α(n)); the whole pass is O(B · α)
	// where B ≤ 2 * |joins|.
	for (auto &kv : unprotected_group_uf.parent) {
		unprotected_root_of_[kv.first] = unprotected_group_uf.Find(kv.first);
	}

	// 2c. Canonicalize each direct JR's endpoints to their unprotected-group
	// roots and record per-side protection at that canonical pair, in the
	// JR's own (left, right) orientation. Reverse-orientation lookups are
	// handled by `LookupCanonicalProtection` at query time, so we only store
	// one entry per JR. OR-merge on collision: any direct evidence that a
	// side is protected wins.
	for (auto &r : joins) {
		ColumnBinding rl = FindUnprotectedRoot(r.left_binding);
		ColumnBinding rr = FindUnprotectedRoot(r.right_binding);
		if (rl == rr) {
			// Self-loop — join entirely inside one unprotected group;
			// carries no cross-group protection info worth indexing.
			continue;
		}
		auto &flags = canonical_join_protections_[{rl, rr}];
		flags.left_protected = flags.left_protected || r.protect_left;
		flags.right_protected = flags.right_protected || r.protect_right;
	}

	// 3. Assign each equivalence class a vertex id; populate per-table vertex sets.
	unordered_map<ColumnBinding, idx_t, CBHash> root_to_vid;
	auto vid = [&](const ColumnBinding &b) -> idx_t {
		ColumnBinding root = uf.Find(b);
		auto it = root_to_vid.find(root);
		if (it != root_to_vid.end()) {
			return it->second;
		}
		idx_t v = root_to_vid.size();
		root_to_vid[root] = v;
		return v;
	};
	for (auto &j : joins) {
		idx_t lv = vid(j.left_binding);
		idx_t rv = vid(j.right_binding);
		edges[j.left_table].vertices.insert(lv);
		edges[j.right_table].vertices.insert(rv);
		// Record the binding/type this table uses at each vid so fill() can
		// look them up in O(1) without rescanning hg.joins.
		edges[j.left_table].binding_per_vertex[lv] = {j.left_binding, j.return_type};
		edges[j.right_table].binding_per_vertex[rv] = {j.right_binding, j.return_type};
	}

	// 4. Mark root candidates. The `prerequisite` gate must hold; on top of
	//    that, ANY of (a)/(b)/(c) qualifies the table. O3 then picks the
	//    cheapest under the comparator.
	for (auto &kv : edges) {
		auto &h = kv.second;

		// (prerequisite) Must have ≥1 explicit join with an unprotected other
		// side (i.e. somewhere to broadcast a BF). Without this, (a)/(b)/(c)
		// are wasted — the BF can't flow anywhere.
		if (h.exposure_score < 1) {
			continue;
		}

		// (a) Explicit LOGICAL_FILTER above the scan: rows already trimmed,
		//     so building a BF here is cheap and selective.
		if (h.op->type == LogicalOperatorType::LOGICAL_FILTER) {
			h.root_candidate = true;
		// (b) Pushdown filter on the scan itself (LOGICAL_GET with table_filters):
		//     same trim effect as (a), just expressed at the scan.
		} else if (h.op->type == LogicalOperatorType::LOGICAL_GET) {
			auto &g = h.op->Cast<LogicalGet>();
			if (!g.table_filters.filters.empty()) {
				h.root_candidate = true;
			}
		}
		// (c) Intermediate / star center: touches ≥2 distinct join-key
		//     equivalence classes, so a BF here can reach multiple subtrees.
		if (h.vertices.size() > 1) {
			h.root_candidate = true;
		}
	}

	// 5. PK-FK lookup. For each LOGICAL_GET that maps to a real catalog table,
	//    walk its FOREIGN_KEY constraints and record bidirectional partnerships
	//    in `pk_fk_partners`. Cost is O(n + F) where F = total FKs across the
	//    involved tables — all in-memory, no DB query. Consumed by `LeafPrune`'s
	//    PK-FK join test (`is_pk_fk`).
	unordered_map<string, idx_t> qualified_to_idx;
	auto qualify = [](const string &schema, const string &name) { return schema + "." + name; };
	for (auto &kv : edges) {
		if (kv.second.op->type != LogicalOperatorType::LOGICAL_GET) {
			continue;
		}
		auto entry = kv.second.op->Cast<LogicalGet>().GetTable();
		if (!entry) {
			continue; // not a catalog-backed scan (parquet, CTE, …)
		}
		qualified_to_idx[qualify(entry->ParentSchema().name, entry->name)] = kv.first;
	}
	for (auto &kv : edges) {
		if (kv.second.op->type != LogicalOperatorType::LOGICAL_GET) {
			continue;
		}
		auto entry = kv.second.op->Cast<LogicalGet>().GetTable();
		if (!entry) {
			continue;
		}
		// FK constraints live on the FK-side table; `info.table` names the PK-side table.
		for (auto &c : entry->GetConstraints()) {
			if (c->type != ConstraintType::FOREIGN_KEY) {
				continue;
			}
			auto &fk = c->Cast<ForeignKeyConstraint>();
			auto it = qualified_to_idx.find(qualify(fk.info.schema, fk.info.table));
			if (it == qualified_to_idx.end()) {
				continue; // referenced table isn't in this query
			}
			pk_fk_partners[kv.first].insert(it->second);
			pk_fk_partners[it->second].insert(kv.first);
		}
	}

	// --- Diagnostic dump — set ESP_DBG=1 to print the final hypergraph
	// structure: vertex equivalence classes (which join attributes are
	// treated as the same vertex), and hyperedges with their vertex sets.
	if (std::getenv("ESP_DBG")) {
		auto name_of = [&](idx_t id) {
			auto *op = table_operator_manager.GetTableOperator(id);
			if (!op) return std::string("?");
			auto params = op->ParamsToString();
			return params.contains("Table") ? params.at("Table") : std::string("Unknown");
		};
		// Resolve a binding's projected column to its catalog column name.
		// Only LogicalGet-backed operators carry the column-id mapping; for
		// anything else (subquery, CTE, etc.) we fall back to col<N>.
		auto col_name_of = [&](const ColumnBinding &b) {
			auto *op = table_operator_manager.GetTableOperator(b.table_index);
			if (op && op->type == LogicalOperatorType::LOGICAL_GET) {
				auto &g = op->Cast<LogicalGet>();
				auto &ids = g.GetColumnIds();
				if (b.column_index < ids.size()) {
					return g.GetColumnName(ids[b.column_index]);
				}
			}
			return "col" + std::to_string(b.column_index);
		};
		// Reverse the union-find: gather every binding seen, grouped by vid.
		unordered_map<idx_t, vector<ColumnBinding>> vid_to_bindings;
		for (auto &kv : uf.parent) {
			ColumnBinding root = uf.Find(kv.first);
			auto rit = root_to_vid.find(root);
			if (rit == root_to_vid.end()) {
				continue;
			}
			vid_to_bindings[rit->second].push_back(kv.first);
		}
		std::cerr << "[HG_DBG] === Hypergraph dump ===\n";
		std::cerr << "[HG_DBG] Vertices (each is one join-key equivalence class; bindings inside are the same vertex):\n";
		for (auto &kv : vid_to_bindings) {
			std::cerr << "[HG_DBG]   V" << kv.first << " = {";
			bool first = true;
			for (auto &b : kv.second) {
				if (!first) std::cerr << ", ";
				std::cerr << name_of(b.table_index) << "(t" << b.table_index
				          << ")." << col_name_of(b);
				first = false;
			}
			std::cerr << "}\n";
		}
		std::cerr << "[HG_DBG] Hyperedges (one per table) and the vertices they touch:\n";
		for (auto &kv : edges) {
			auto &h = kv.second;
			std::cerr << "[HG_DBG]   edge[" << name_of(h.table_idx)
			          << " t" << h.table_idx
			          << " card=" << h.cardinality
			          << " prot=" << h.protection_score
			          << " exp=" << h.exposure_score
			          << " abs=" << h.absorption_score
			          << " root_candidate=" << h.root_candidate
			          << "] vertices={";
			bool first = true;
			for (auto v : h.vertices) {
				if (!first) std::cerr << ", ";
				std::cerr << "V" << v;
				first = false;
			}
			std::cerr << "}\n";
		}
		// Per-vertex pairwise protection: for each vertex, list every
		// unordered pair of tables that touch it and report whether a direct
		// JoinRecord exists between them (and which side is protected). Pairs
		// without a direct JR are connected only transitively through the
		// equivalence class.
		auto tab_label = [&](idx_t id) {
			return name_of(id) + "(t" + std::to_string(id) + ")";
		};
		auto lookup_vid = [&](const ColumnBinding &b) -> idx_t {
			ColumnBinding root = uf.Find(b);
			auto it = root_to_vid.find(root);
			return it == root_to_vid.end() ? idx_t(-1) : it->second;
		};
		unordered_map<idx_t, vector<const JoinRecord *>> vid_to_joins;
		for (auto &r : joins) {
			idx_t v = lookup_vid(r.left_binding);
			if (v != idx_t(-1)) {
				vid_to_joins[v].push_back(&r);
			}
		}
		unordered_map<idx_t, vector<idx_t>> vid_to_tables;
		for (auto &kv : edges) {
			for (auto v : kv.second.vertices) {
				vid_to_tables[v].push_back(kv.first);
			}
		}
		std::cerr << "[HG_DBG] Pairwise protection at each vertex:\n";
		for (auto &kv : vid_to_tables) {
			idx_t v = kv.first;
			auto &tabs = kv.second;
			if (tabs.size() < 2) {
				continue;
			}
			std::cerr << "[HG_DBG]   V" << v << ":\n";
			for (size_t i = 0; i < tabs.size(); i++) {
				for (size_t j = i + 1; j < tabs.size(); j++) {
					idx_t a = tabs[i];
					idx_t b = tabs[j];
					const JoinRecord *found = nullptr;
					for (auto *r : vid_to_joins[v]) {
						if ((r->left_table == a && r->right_table == b) ||
						    (r->left_table == b && r->right_table == a)) {
							found = r;
							break;
						}
					}
					std::cerr << "[HG_DBG]     " << tab_label(a) << " <-> " << tab_label(b) << ": ";
					if (!found) {
						// No direct JR at this vertex — try canonical-predicate inference.
						// Recover each table's binding at vertex v by scanning any JR
						// in vid_to_joins[v] that mentions the table.
						ColumnBinding a_binding;
						ColumnBinding b_binding;
						bool got_a = false;
						bool got_b = false;
						for (auto *r : vid_to_joins[v]) {
							if (!got_a) {
								if (r->left_table == a) {
									a_binding = r->left_binding;
									got_a = true;
								} else if (r->right_table == a) {
									a_binding = r->right_binding;
									got_a = true;
								}
							}
							if (!got_b) {
								if (r->left_table == b) {
									b_binding = r->left_binding;
									got_b = true;
								} else if (r->right_table == b) {
									b_binding = r->right_binding;
									got_b = true;
								}
							}
							if (got_a && got_b) {
								break;
							}
						}
						JoinProtectionFlags pf;
						if (got_a && got_b && LookupCanonicalProtection(a_binding, b_binding, pf)) {
							if (pf.left_protected && pf.right_protected) {
								std::cerr << "both protected (inferred via canonical predicate)\n";
							} else if (pf.left_protected) {
								std::cerr << "protect " << tab_label(a)
								          << " (inferred via canonical predicate)\n";
							} else if (pf.right_protected) {
								std::cerr << "protect " << tab_label(b)
								          << " (inferred via canonical predicate)\n";
							} else {
								std::cerr << "neither protected (inferred via canonical predicate)\n";
							}
							continue;
						}
						std::cerr << "no direct predicate (transitive via V" << v << ")\n";
						continue;
					}
					bool a_is_left = (found->left_table == a);
					bool prot_a = a_is_left ? found->protect_left : found->protect_right;
					bool prot_b = a_is_left ? found->protect_right : found->protect_left;
					if (prot_a && prot_b) {
						std::cerr << "both protected\n";
					} else if (prot_a) {
						std::cerr << "protect " << tab_label(a) << "\n";
					} else if (prot_b) {
						std::cerr << "protect " << tab_label(b) << "\n";
					} else {
						std::cerr << "neither protected\n";
					}
				}
			}
		}
		std::cerr << "[HG_DBG] === end ===\n";
	}

	return true;
}

ColumnBinding Hypergraph::FindUnprotectedRoot(const ColumnBinding &b) const {
	auto it = unprotected_root_of_.find(b);
	return it == unprotected_root_of_.end() ? b : it->second;
}

bool Hypergraph::LookupCanonicalProtection(const ColumnBinding &a, const ColumnBinding &b,
                                           JoinProtectionFlags &out) const {
	// Normalize both bindings to their unprotected-group root, then probe
	// the canonical-predicate hashmap. Try forward orientation first
	// (caller's a → key.first); on miss, try the reverse and swap flags.
	ColumnBinding ra = FindUnprotectedRoot(a);
	ColumnBinding rb = FindUnprotectedRoot(b);
	if (ra == rb) {
		// Same unprotected group → no cross-group protection to infer.
		return false;
	}
	auto it = canonical_join_protections_.find({ra, rb});
	if (it != canonical_join_protections_.end()) {
		out = it->second;
		return true;
	}
	it = canonical_join_protections_.find({rb, ra});
	if (it != canonical_join_protections_.end()) {
		// Stored in reverse orientation — swap so caller's a still maps to
		// out.left_protected.
		out.left_protected = it->second.right_protected;
		out.right_protected = it->second.left_protected;
		return true;
	}
	return false;
}

bool Hypergraph::ResolveProtection(const ColumnBinding &a, const ColumnBinding &b, JoinProtectionFlags &out) const {
	ColumnBinding ra = FindUnprotectedRoot(a);
	ColumnBinding rb = FindUnprotectedRoot(b);
	if (ra == rb) {
		out.left_protected = false;
		out.right_protected = false;
		return true;
	}
	auto it = canonical_join_protections_.find({ra, rb});
	if (it != canonical_join_protections_.end()) {
		out = it->second;
		return true;
	}
	it = canonical_join_protections_.find({rb, ra});
	if (it != canonical_join_protections_.end()) {
		out.left_protected = it->second.right_protected;
		out.right_protected = it->second.left_protected;
		return true;
	}
	return false;
}

} // namespace duckdb
