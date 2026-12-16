#include "duckdb/optimizer/esp/deepen_prune.hpp"

#include "duckdb/planner/operator/logical_get.hpp"

#include <deque>
#include <queue>
#include <tuple>

namespace duckdb {

void Deepen(unordered_map<idx_t, TreeEdge> &parent_edge, const unordered_map<idx_t, vector<idx_t>> &children,
            idx_t root, const Hypergraph &hg, vector<idx_t> *visit_order) {
	// Walk children best-first instead of FIFO: `children` is no longer
	// sibling-sorted (see o3.cpp end-of-Build), so visit order is otherwise
	// arbitrary. Reattachment ("most-recently-visited node sharing a vertex")
	// is order-sensitive, so we drive it with a max-heap keyed on the
	// predicate-transfer value of each child.
	unordered_map<idx_t, idx_t> id;
	unordered_map<idx_t, idx_t> id_inv;
	auto cmp = [&hg](idx_t a, idx_t b) {
		const auto &ea = hg.edges.at(a);
		const auto &eb = hg.edges.at(b);
		// Both can absorb a BF → cardinality is primary; absorption is the
		// tiebreaker. Otherwise prefer the one that *can* absorb at all,
		// final tiebreak by cardinality.
		if (ea.absorption_score > 0 && eb.absorption_score > 0) {
			return std::tie(ea.cardinality, ea.absorption_score) <
			       std::tie(eb.cardinality, eb.absorption_score);
		}
		return std::tie(ea.absorption_score, ea.cardinality) <
		       std::tie(eb.absorption_score, eb.cardinality);
	};
	std::priority_queue<idx_t, vector<idx_t>, decltype(cmp)> pq(cmp);
	pq.push(root);
	idx_t idx = 1;
	while (!pq.empty()) {
		idx_t e = pq.top();
		pq.pop();
		if (visit_order) {
			visit_order->push_back(e); // Deepen visit order (root first); see header.
		}
		if (e != root) {
			idx_t max_vid = 0;
			idx_t best_v = 0;
			for (idx_t v : hg.edges.at(e).vertices) {
				auto it = id.find(v);
				if (it != id.end() && it->second > max_vid) {
					max_vid = it->second;
					best_v = v;
				}
			}
			parent_edge[e] = {id_inv.at(max_vid), best_v};
		}
		for (idx_t v : hg.edges.at(e).vertices) {
			id[v] = idx;
		}
		id_inv[idx] = e;
		idx++;
		auto it = children.find(e);
		if (it == children.end()) {
			continue;
		}
		// Only push a child `c` from which `e` (its parent in this BFS) can
		// actually receive a BF — i.e. `e` is not protected at the canonical
		// e↔c predicate. Same UF-lookup pattern as esp.cpp's
		// fill(); both calls are O(1) amortized. A suppressed `c` keeps its
		// size-first (O3) parent_edge entry and will be filtered again at forward-fill
		// time; skipping here just stops protected nodes from anchoring later
		// children's reattachment.
		for (idx_t c : it->second) {
			idx_t vid = parent_edge.at(c).vid;
			const ColumnBinding &eb = hg.edges.at(e).binding_per_vertex.at(vid).first;
			const ColumnBinding &cb = hg.edges.at(c).binding_per_vertex.at(vid).first;
			JoinProtectionFlags pf;
			if (!hg.ResolveProtection(eb, cb, pf)) {
				continue;
			}
			if (pf.left_protected) {
				continue;
			}
			pq.push(c);
		}
	}
}

void LeafPrune(unordered_map<idx_t, TreeEdge> &parent_edge, const Hypergraph &hg) {
	// Drop a no-filter leaf only when the leaf↔parent
	// edge is a PK-FK / FK-PK join. The PK-FK guard prevents over-pruning of
	// FK-side leaves whose Bloom filter would still narrow the parent.
	unordered_map<idx_t, idx_t> child_cnt;
	for (auto &kv : hg.edges) {
		child_cnt[kv.first] = 0;
	}
	for (auto &kv : parent_edge) {
		child_cnt[kv.second.parent]++;
	}

	auto has_filter = [&](idx_t t) {
		auto *op = hg.edges.at(t).op;
		if (op->type == LogicalOperatorType::LOGICAL_FILTER) {
			return true;
		}
		if (op->type == LogicalOperatorType::LOGICAL_GET) {
			return !op->Cast<LogicalGet>().table_filters.filters.empty();
		}
		return false;
	};

	// PK-FK join test; tables without catalog FK info
	// (parquet, CTE, …) are absent from `pk_fk_partners` → never pruned.
	auto is_pk_fk = [&](idx_t a, idx_t b) {
		auto it = hg.pk_fk_partners.find(a);
		return it != hg.pk_fk_partners.end() && it->second.count(b) > 0;
	};

	std::deque<idx_t> q;
	for (auto &kv : child_cnt) {
		if (kv.second == 0) {
			q.push_back(kv.first);
		}
	}
	while (!q.empty()) {
		idx_t e = q.front();
		q.pop_front();
		auto it = parent_edge.find(e);
		if (it == parent_edge.end()) {
			continue; // root or already pruned
		}
		if (has_filter(e)) {
			continue;
		}
		idx_t p = it->second.parent;
		if (!is_pk_fk(e, p)) {
			continue; // only PK-FK / FK-PK leaves are safe to drop
		}
		parent_edge.erase(it);
		if (--child_cnt[p] == 0) {
			q.push_back(p);
		}
	}
}

} // namespace duckdb
