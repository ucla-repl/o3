#pragma once

#include "duckdb/optimizer/predicate_transfer/dag.hpp"
#include "duckdb/optimizer/predicate_transfer/table_operator_namager.hpp"
#include "duckdb/planner/logical_operator.hpp"

namespace duckdb {

//! ESP, the Efficient Semi-join Planner: the Phase 1 (semi-join planning) replacement for
//! predicate transfer. Builds the query hypergraph, runs O3 to get the size-first tree, then
//! Deepen + LeafPrune to get the deep tree. Emits the transfer DAG (`transfer_graph`)
//! and the per-node visit order (`transfer_order`) that the Phase 2 optimizer
//! (`PredicateTransferOptimizer::Optimize`) consumes. The public surface mirrors
//! `TransferGraphManager` so this class can be dropped in without touching Phase 2.
class ESP {
public:
	explicit ESP(ClientContext &context) : context(context), table_operator_manager(context) {
	}

	ClientContext &context;
	TableOperatorManager table_operator_manager;
	TransferGraph transfer_graph;
	vector<LogicalOperator *> transfer_order;

public:
	//! Walk `plan`, populate `transfer_graph` + `transfer_order` so they satisfy the
	//! Phase 2 input contract documented at the top of `Optimize`.
	bool Build(LogicalOperator &plan);

	//! Attach a `FilterPlan` to the in-edge of `node_idx` originating from `create_table`.
	//! Called by Phase 2; mirrors `TransferGraphManager::AddFilterPlan`.
	void AddFilterPlan(idx_t create_table, const shared_ptr<FilterPlan> &filter_plan, bool reverse);

	//! Dump the forward (deep) and backward (size-first) trees as
	//! `<name>_deep.csv` and `<name>_size_first.csv`. Same format as
	//! `TransferGraphManager::DumpTrees` so outputs can be diffed directly.
	void DumpTrees(const string &name);
};

} // namespace duckdb
