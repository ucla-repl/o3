#include "duckdb/optimizer/esp/esp.hpp"

#include "duckdb/optimizer/esp/deepen_prune.hpp"
#include "duckdb/optimizer/esp/o3.hpp"

#include <algorithm>
#include <deque>
#include <fstream>

// For the ESP_DBG-gated diagnostic dumps below. Negligible cost when disabled
// (one getenv per fill() / per-component); see README for the env-var contract.
#include <cstdlib>
#include <iostream>

namespace duckdb {

namespace {
// Mirrors transfer_graph_manager.cpp::GetTableName so the two dump outputs
// are byte-identical when the trees agree.
string DumpName(LogicalOperator *op) {
	if (!op) {
		return "?";
	}
	auto params = op->ParamsToString();
	return params.contains("Table") ? params.at("Table") : "Unknown";
}
} // namespace

bool ESP::Build(LogicalOperator &plan) {
	Hypergraph hg(context, table_operator_manager);
	if (!hg.Build(plan)) {
		return false;
	}

	// For a tree edge (child, parent) traversed at `primary_vid`, emit a
	// GraphEdge in the requested stage. `child` plays the "small" role,
	// `parent` plays the "large" role — both parent_edge and deep_parent_edge encode
	// this; no cardinality-based swap is needed. Cost per call: O(k) where
	// k is the number of join-key columns shared by child and parent
	// (k=1 for normal joins, k=2-3 for composite keys).
	auto fill = [&](idx_t child, idx_t parent, idx_t primary_vid, bool forward) {
		vector<ColumnBinding> child_bs;
		vector<ColumnBinding> parent_bs;
		vector<LogicalType> types;

		// Try to include the (child, parent) key pair at vertex v in the
		// current stage. Returns true when the key is appended.
		auto try_vid = [&](idx_t v) -> bool {
			const auto &ce = hg.edges.at(child).binding_per_vertex.at(v);
			const auto &pe = hg.edges.at(parent).binding_per_vertex.at(v);
			ColumnBinding cb = ce.first;
			ColumnBinding pb = pe.first;
			const LogicalType &type = ce.second; // both sides of `=` share type

			// pf.left → first arg (cb, child); pf.right → second arg (pb, parent).
			// `false` return = transitive-only via the all-joins UF with no direct
			// canonical evidence — conservatively skip this key.
			JoinProtectionFlags pf;
			if (!hg.ResolveProtection(cb, pb, pf)) {
				return false;
			}

			// Same convention as transfer_graph_manager.cpp:929-945:
			//   forward  (child→parent) blocked iff parent is protected.
			//   backward (parent→child) blocked iff child  is protected.
			bool blocks = forward ? pf.right_protected : pf.left_protected;
			if (blocks) {
				return false;
			}

			child_bs.push_back(cb);
			parent_bs.push_back(pb);
			types.push_back(type);
			return true;
		};

		// O3/Deepen attached `primary_vid` to this tree edge; if even that
		// key is blocked for this stage, emit nothing.
		if (!try_vid(primary_vid)) {
			return;
		}

		// Multi-key enrichment: every OTHER vertex shared by child and parent
		// contributes additional column(s) to the same Add(). Loop bound is
		// the smaller table's vertex count (a small schema-bound constant).
		const auto &cverts = hg.edges.at(child).vertices;
		const auto &pverts = hg.edges.at(parent).vertices;
		const auto &small_verts = (cverts.size() <= pverts.size()) ? cverts : pverts;
		const auto &big_verts = (cverts.size() <= pverts.size()) ? pverts : cverts;
		for (idx_t v : small_verts) {
			if (v == primary_vid) {
				continue;
			}
			if (!big_verts.count(v)) {
				continue;
			}
			try_vid(v); // best-effort; ignore blocked keys
		}

		if (std::getenv("ESP_DBG")) {
			std::cerr << "[ESP_DBG] fill(stage=" << (forward ? "deep      " : "size-first")
			          << ") child=" << DumpName(hg.edges.at(child).op) << "(card="
			          << hg.edges.at(child).cardinality << ") parent=" << DumpName(hg.edges.at(parent).op)
			          << "(card=" << hg.edges.at(parent).cardinality << ") primary_v=V" << primary_vid
			          << " keys=" << child_bs.size() << " => EMIT\n";
		}

		if (forward) {
			transfer_graph[child]->Add(parent, child_bs, parent_bs, types, true, false);
			transfer_graph[parent]->Add(child, child_bs, parent_bs, types, true, true);
		} else {
			transfer_graph[child]->Add(parent, child_bs, parent_bs, types, false, true);
			transfer_graph[parent]->Add(child, child_bs, parent_bs, types, false, false);
		}
	};

	// Priority decreases monotonically across all components — mirrors the
	// effect of RPT+'s shrinking table_operators.size() in CreateTransferPlanUpdated's
	// while-loop (transfer_graph_manager.cpp:740-746).
	int32_t prio = static_cast<int32_t>(hg.edges.size()) - 1;

	// One iteration per connected component. RunO3 picks the largest
	// filtered/intermediate root_candidate over the current hg.edges; after
	// processing a component we erase its tables (and any joins it
	// participates in) so the next iteration picks a root from a different
	// component. Mirrors transfer_graph_manager.cpp's per-component loop.
	while (!hg.edges.empty()) {
		auto o3 = RunO3(hg);
		if (!o3.has_root) {
			break; // defensive — RunO3 only fails on empty hg.edges
		}

		// --- Diagnostic dump — set ESP_DBG=1 to print the size-first tree built by O3
		// (child -> parent edges) for the current component.
		if (std::getenv("ESP_DBG")) {
			auto edge_name = [&](idx_t t) {
				return DumpName(hg.edges.at(t).op) + "(t" + std::to_string(t) + ")";
			};
			std::cerr << "[ESP_DBG] o3.parent_edge (child -> parent), root="
			          << edge_name(o3.root) << ":\n";
			for (auto &kv : o3.parent_edge) {
				std::cerr << "[ESP_DBG]   " << edge_name(kv.first)
				          << " -> " << edge_name(kv.second.parent)
				          << " (vid=V" << kv.second.vid << ")\n";
			}
		}

		// Deep tree (drives RPT+'s forward stage, i.e. the bottom-up pass) = the size-first
		// tree after Deepen + LeafPrune (linear chain, no-filter leaves dropped).
		// Capture Deepen's visit order BEFORE LeafPrune (LeafPrune only trims which forward edges
		// are emitted, never the set of nodes) to drive transfer_order below.
		auto deep_parent_edge = o3.parent_edge;
		vector<idx_t> deepen_order;
		Deepen(deep_parent_edge, o3.children, o3.root, hg, &deepen_order);
		LeafPrune(deep_parent_edge, hg);

		if (std::getenv("ESP_DBG")) {
			auto edge_name = [&](idx_t t) {
				return DumpName(hg.edges.at(t).op) + "(t" + std::to_string(t) + ")";
			};
			std::cerr << "[ESP_DBG] deep_parent_edge after Deepen+LeafPrune (child -> parent), root="
			          << edge_name(o3.root) << ":\n";
			for (auto &kv : deep_parent_edge) {
				std::cerr << "[ESP_DBG]   " << edge_name(kv.first)
				          << " -> " << edge_name(kv.second.parent)
				          << " (vid=V" << kv.second.vid << ")\n";
			}
		}

		// BFS from root over children: records component membership (for the
		// cleanup below) and a FIFO `bfs_order` used only as the deterministic
		// completion order for any node Deepen skipped (protected-suppressed
		// children are never popped). GraphNodes are created afterwards, in the
		// Deepen visit order.
		unordered_set<idx_t> component;
		vector<idx_t> bfs_order;
		{
			std::deque<idx_t> q;
			q.push_back(o3.root);
			component.insert(o3.root);
			while (!q.empty()) {
				idx_t e = q.front();
				q.pop_front();
				bfs_order.push_back(e);
				auto it = o3.children.find(e);
				if (it == o3.children.end()) {
					continue;
				}
				for (idx_t c : it->second) {
					if (component.insert(c).second) {
						q.push_back(c);
					}
				}
			}
		}

		// transfer_order (and GraphNode priorities) follow Deepen's traversal order:
		// it places every deepened forward parent before its child AND every size-first
		// parent before its child, so the single-pass wiring in Phase 2 orphans no
		// forward or backward Bloom filter. Append any node Deepen skipped.
		unordered_set<idx_t> placed;
		auto emit = [&](idx_t e) {
			if (component.count(e) && placed.insert(e).second) {
				transfer_graph[e] = make_uniq<GraphNode>(e, prio--);
				transfer_order.push_back(hg.edges.at(e).op);
			}
		};
		for (idx_t e : deepen_order) {
			emit(e);
		}
		for (idx_t e : bfs_order) {
			emit(e); // deterministic completion for protected-suppressed nodes
		}

		// Backward stage (top-down pass): the bushy size-first tree (parent → child = large → small).
		for (auto &kv : o3.parent_edge) {
			fill(kv.first, kv.second.parent, kv.second.vid, false);
		}
		// Forward stage (bottom-up pass): the deep tree (child → parent = small → large).
		for (auto &kv : deep_parent_edge) {
			fill(kv.first, kv.second.parent, kv.second.vid, true);
		}

		// Drop this component so the next RunO3 picks a fresh root.
		// (hg.joins is no longer iterated by fill — no need to shrink it.)
		for (idx_t t : component) {
			hg.edges.erase(t);
		}
	}

	return true;
}

void ESP::AddFilterPlan(idx_t create_table, const shared_ptr<FilterPlan> &filter_plan, bool reverse) {
	// Mirrors TransferGraphManager::AddFilterPlan.
	bool is_forward = !reverse;
	D_ASSERT(!filter_plan->apply.empty());
	auto node_idx = filter_plan->apply[0].table_index;
	transfer_graph[node_idx]->Add(create_table, filter_plan, is_forward, true);
}

void ESP::DumpTrees(const string &name) {
	// Mirrors TransferGraphManager::DumpTrees: forward = "deep", backward = "size-first"
	// (RPT+ calls its backward tree "shallow").
	auto qualified = [&](idx_t id) {
		return DumpName(table_operator_manager.GetTableOperator(id)) + "(t" + std::to_string(id) + ")";
	};
	std::ofstream deep(name + "_deep.csv");
	std::ofstream size_first(name + "_size_first.csv");
	deep << "source,target\n";
	size_first << "source,target\n";
	for (auto *op : transfer_order) {
		idx_t id = TableOperatorManager::GetScalarTableIndex(op);
		auto &node = transfer_graph[id];
		auto src = qualified(id);
		for (auto &e : node->forward_stage_edges.out) {
			deep << src << "," << qualified(e->destination) << "\n";
		}
		for (auto &e : node->backward_stage_edges.out) {
			size_first << src << "," << qualified(e->destination) << "\n";
		}
	}
}

} // namespace duckdb
