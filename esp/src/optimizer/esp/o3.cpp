#include "duckdb/optimizer/esp/o3.hpp"

#include <algorithm> // radix sort is NOT in place yet, now using std::sort
#include <cstdlib>
#include <deque>
#include <iostream>
#include <limits>

namespace duckdb {

O3Result RunO3(const Hypergraph &hg) {
	O3Result out;
	if (hg.edges.empty()) {
		return out;
	}

	// v2e: vertex → tables incident on it, sorted ASC by cardinality.
	// (`f` of Algorithm 1; MCS preprocessing.)
	unordered_map<idx_t, vector<idx_t>> v2e;
	for (auto &kv : hg.edges) {
		for (idx_t v : kv.second.vertices) {
			v2e[v].push_back(kv.first);
		}
	}
	auto card = [&](idx_t t) { return hg.edges.at(t).cardinality; };
	for (auto &kv : v2e) {
		std::sort(kv.second.begin(), kv.second.end(), [&](idx_t a, idx_t b) { return card(a) < card(b); });
	}

	// (2) Root: cardinality DESC primary, with (exposure DESC, protection ASC)
	// as tiebreakers. Filtered/intermediate pool first, fall back to edges
	// satisfying the exposure prerequisite. `ESP_PROTECT_ROOT=0` drops the
	// two tiebreakers, leaving cardinality-only.
	// Both callers gate on exposure_score >= 1 before invoking `better`, so
	// the comparator can assume both sides are broadcasters.
	const char *prot_env = std::getenv("ESP_PROTECT_ROOT");
	bool use_pe = !(prot_env && prot_env[0] == '0' && prot_env[1] == '\0');
	auto better = [&](idx_t cand, idx_t cur) {
		if (cur == std::numeric_limits<idx_t>::max()) {
			return true;
		}
		auto &c = hg.edges.at(cand);
		auto &r = hg.edges.at(cur);
		// Primary: prefer the larger table.
		if (c.cardinality != r.cardinality) {
			return c.cardinality > r.cardinality;
		}
		if (!use_pe) {
			return false;
		}
		// Tiebreak 1: prefer the candidate that can BF out to more neighbors.
		if (c.exposure_score != r.exposure_score) {
			return c.exposure_score > r.exposure_score;
		}
		// Tiebreak 2: prefer the less-protected (freer outflow) candidate.
		return c.protection_score < r.protection_score;
	};
	idx_t root = std::numeric_limits<idx_t>::max();
	for (auto &kv : hg.edges) {
		if (kv.second.root_candidate && better(kv.first, root)) {
			root = kv.first;
		}
	}
	if (root == std::numeric_limits<idx_t>::max()) {
		// Fallback still requires the exposure prerequisite: a root with no
		// unprotected outgoing edge can't broadcast a BF anywhere, so it's
		// useless even if it's the only thing left.
		for (auto &kv : hg.edges) {
			if (kv.second.exposure_score >= 1 && better(kv.first, root)) {
				root = kv.first;
			}
		}
	}
	if (root == std::numeric_limits<idx_t>::max()) {
		// Nothing in this component can broadcast a BF (every edge has
		// exposure_score == 0, e.g. only FULL OUTER joins). Signal "no root"
		// so the ESP consumer breaks out of its per-component loop instead of
		// crashing in `pick(root)` / `hg.edges.at(root)` below.
		out.has_root = false;
		return out;
	}
	out.root = root;
	out.has_root = true;

	// MCS bucket array (`#marked` of Algorithm 1): bucket k holds tables with k marked vertices.
	// (MCS main loop, non-active-sorting variant.)
	idx_t nV = v2e.size();
	vector<std::deque<idx_t>> marked(nV + 1);
	unordered_map<idx_t, idx_t> num_marked;
	unordered_set<idx_t> processed, marked_vertices;
	// Watermark (`top` of Algorithm 1): index of the highest bucket known to (possibly) hold a fresh entry.
	// Kept as `idx_t` (vs. signed `int`) to avoid -Wsign-conversion warnings;
	// the `top == 0` exit check below replaces what used to be `top < 0`.
	idx_t top = 0;

	auto pick = [&](idx_t e) {
		processed.insert(e);
		for (idx_t v : hg.edges.at(e).vertices) {
			if (marked_vertices.count(v)) {
				continue;
			}
			// Walk neighbors of v in DESC cardinality (stored ASC, so reverse).
			auto &lst = v2e.at(v);
			for (auto it = lst.rbegin(); it != lst.rend(); ++it) {
				idx_t s = *it;
				if (processed.count(s)) {
					continue;
				}
				out.parent_edge[s] = {e, v}; // MCS: latest claimer wins; vid lets fill() find the column in O(1)
				idx_t k = ++num_marked[s];
				if (k < hg.edges.at(s).vertices.size()) {
					marked[k].push_front(s);
					// Raise top so the outer scan revisits this higher bucket.
					if (k > top) {
						top = k;
					}
				}
			}
			marked_vertices.insert(v);
		}
	};
	pick(root);

	// Scan from the highest non-empty bucket downward, picking one fresh
	// entry each iteration. `top` always points at a real bucket index
	// (no negative sentinel); we exit when bucket 0 is also empty.
	while (true) {
		// Drain stale (already-picked) entries off the back of the top bucket.
		while (!marked[top].empty() && processed.count(marked[top].back())) {
			marked[top].pop_back();
		}
		// Top bucket exhausted — drop down to the next, or exit if at 0.
		if (marked[top].empty()) {
			if (top == 0) {
				break;
			}
			--top;
			continue;
		}
		// Found a fresh entry; pick it (which may raise top again).
		idx_t e = marked[top].back();
		marked[top].pop_back();
		pick(e);
	}

	// Build children. Siblings left unsorted: the backward stage iterates
	// o3.parent_edge (unordered) and is order-insensitive, so a final DESC-by-cardinality
	// sibling sort is unnecessary here.
	for (auto &kv : out.parent_edge) {
		out.children[kv.second.parent].push_back(kv.first);
	}

	// --- Diagnostic dump — set ESP_DBG=1 to print the size-first tree (O3 parent_edge) by table name.
	if (std::getenv("ESP_DBG")) {
		auto name = [&](idx_t e) -> string {
			auto *op = hg.edges.at(e).op;
			if (!op) {
				return std::to_string(e);
			}
			auto params = op->ParamsToString();
			return params.contains("Table") ? params.at("Table") : std::to_string(e);
		};
		std::cerr << "[ESP_DBG] === O3 parent_edge (child -> parent), root=" << name(out.root) << " ===\n";
		for (auto &kv : out.parent_edge) {
			std::cerr << "[ESP_DBG]   " << name(kv.first) << " -> " << name(kv.second.parent) << " (vid=V"
			          << kv.second.vid << ")\n";
		}
	}

	return out;
}

} // namespace duckdb
