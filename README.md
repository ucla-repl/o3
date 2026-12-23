# Optimal Optimization of Optimal Joins

Code and experiments for the paper
[*Optimal Optimization of Optimal Joins*](https://arxiv.org/abs/2612.27524v1).

The paper introduces **O₃**, a linear-time algorithm that constructs an optimal join
tree — the *size-first tree* — for semi-join planning, together with a log-linear
**Deepen** step that derives the *deep tree*, a **Leaf-Prune** step, and refinements
for null-protected joins. These are packaged as **ESP** (*Efficient Semi-join
Planner*), a drop-in semi-join planner. The evaluation compares against two
state-of-the-art baselines: **RPT+** (Qiao et al.) and **Adaptive LinDP** (ALinDP;
Birler et al.).

## Repository layout

Each folder corresponds to a part of the paper and carries its own README with build
and run instructions.

| Folder | Paper | Contents |
|--------|-------|----------|
| [`esp/`](esp/) | **§7 Implementation**, **§8.1** | **ESP** inside DuckDB's query optimizer: O₃, Deepen, Leaf-Prune, the handling of null-protected joins, and the construction of the predicate-transfer graph. §8.1 verifies that end-to-end performance on small queries (TPC-H, JOB, SQLStorm) is preserved. |
| [`large_queries_up_to_1k/`](large_queries_up_to_1k/) | **§8.2**, **§8.4** | Synthetic foreign-key join queries of 10–1,000 relations: semi-join **planning time** of ESP vs. RPT+ (§8.2) and total **query optimization (`EXPLAIN`) time** of ESP vs. RPT+ vs. stock DuckDB (§8.4). |
| [`extra_large_up_to_10M/`](extra_large_up_to_10M/) | **§8.3** | Planning **millions** of relations in one second: a stand-alone C++ implementation of O₃ against Adaptive LinDP. |

## Third-party code

This repository stores only our own code, plus two files of a third-party query
generator. The systems we build on are fetched at pinned commits by a `setup.sh` in the
respective folder; nothing is vendored.

| Used in | Third-party code | How it is obtained |
|---------|------------------|--------------------|
| `esp/` | **RPT+** (Qiao, Boncz, Zhang; PVLDB 2026), <https://github.com/embryo-labs/dynamic-predicate-transfer> @ `e5a5633f`, MIT — built on **DuckDB v1.3.0**, MIT | `esp/setup.sh` fetches it into `esp/duckdb/` and applies `esp/rpt_plus.patch`. |
| `extra_large_up_to_10M/` | **Adaptive LinDP** (Birler, Stoian, Neumann; BTW 2025), <https://github.com/umbra-db/adaptivelindp-btw2025> @ `5172cf8`, AGPL-3.0 | `extra_large_up_to_10M/setup.sh` fetches it into `extra_large_up_to_10M/adaptivelindp/` and applies a two-line portability patch. |
| `large_queries_up_to_1k/graphgen/` | `graphgen.cpp` and `Random.hpp`, the query generator of Thomas Neumann and Bernhard Radke, *Adaptive Optimization of Very Large Join Queries*, SIGMOD 2018, pp. 677–692, <https://doi.org/10.1145/3183713.3183733> | Included: `Random.hpp` unmodified, `graphgen.cpp` extended by us (foreign-key metadata, JSON and DOT output). |
