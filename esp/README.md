# ESP — the Efficient Semi-join Planner (§7, §8.1)

This folder holds **ESP** as described in *Optimal Optimization of Optimal Joins*:
**O₃** (Algorithm 1) with protection-aware root selection, **Deepen** (Algorithms 2
and 4), **Leaf-Prune** (Algorithm 3), and the handling of null-protected joins (§6).

ESP is built into the query optimizer of **RPT+** (Qiao, Boncz, and Zhang, *Robust
Predicate Transfer with Dynamic Execution*, PVLDB 19(6), 2026), which is itself built on
[DuckDB v1.3.0](https://github.com/duckdb/duckdb/tree/v1.3-ossivalis). ESP replaces
RPT+'s semi-join *planning*; the semi-join *execution* (Bloom-filter construction,
probing, runtime adaptivity) is RPT+'s, unchanged.

**Only the code written for ESP is stored here.** `setup.sh` fetches RPT+ at a pinned
commit and assembles the full DuckDB tree.

## Layout

| Path | Contents |
|------|----------|
| `src/optimizer/esp/`, `src/include/duckdb/optimizer/esp/` | The planner (new files, see the map below). |
| [`rpt_plus.patch`](rpt_plus.patch) | Our edits to seven RPT+ files (see [What the patch changes](#what-the-patch-changes)). |
| [`setup.sh`](setup.sh) | Fetches RPT+ @ `e5a5633f` into `./duckdb/`, copies the files above into it, applies the patch. |
| `scripts/` | Scripts for the §8.1 experiments (correctness checks, SQLStorm filtering, plotting). |
| `dump_trees.sh`, `dump_sqlstorm_trees.sh` | Helpers that dump join trees for TPC-H / JOB / SQLStorm queries. |
| `load_stackoverflow.sql`, [`sqlstorm.md`](sqlstorm.md) | SQLStorm (StackOverflow) setup and walkthrough. |
| `results/`, `logs/` | The measurements behind §8.1 (see [Results](#results)). |

## Build

Requires `git`, CMake, a C++ compiler, and (optionally) Ninja — the same as DuckDB.

```bash
./setup.sh                                # -> ./duckdb  (RPT+ @ e5a5633f + ESP)
cd duckdb
GEN=ninja BUILD_TPCH=1 make release       # or plain `make release`
./build/release/duckdb
```

ESP is the only semi-join planner in this tree; no build-time or runtime switch is
needed to select it. `./setup.sh <dest>` assembles the tree elsewhere; it refuses to
overwrite an existing directory. Everything below runs from the root of that tree
(`setup.sh` copies `scripts/`, the dump helpers and `load_stackoverflow.sql` into it).
For other build options see the
[DuckDB build guide](https://duckdb.org/docs/stable/dev/building/build_configuration.html).

### Example

```sql
-- 1. Setup data (5M rows per table)
CREATE TABLE A AS SELECT i AS id1, i AS id2 FROM range(1, 5000001) AS t(i);
CREATE TABLE B AS SELECT i AS id1, i AS id2 FROM range(1, 5000001) AS t(i);
CREATE TABLE C AS SELECT i AS id1, i AS id2 FROM range(1, 5000001) AS t(i);

-- 2. A 3-way join with a filter on every table
EXPLAIN ANALYZE
SELECT count(*)
FROM A JOIN B ON A.id1 = B.id1 JOIN C ON B.id1 = C.id1
WHERE A.id2 % 2 = 0
  AND B.id2 % 7 = 0
  AND C.id2 % 13 = 0;
```

The plan shows a **chain forward pass** (along the deep tree, a path through all three
tables that ends at `A`) followed by a **broadcast backward pass** (`A` → `B` and `C`,
along the size-first tree). `ESP_DUMP_NAME` (below) writes both trees to CSV.

## Code ↔ paper

| Paper | Code |
|-------|------|
| The ESP pipeline (§7): hypergraph → size-first tree → deep tree → transfer graph | `esp.{hpp,cpp}` — class `ESP`, `ESP::Build` |
| Query hypergraph; protection flags, exposure / absorption / protection scores, root candidates for null-protected joins (§6, Appendix B) | `hypergraph.{hpp,cpp}` — `Hypergraph`, `Hyperedge`, `JoinRecord` |
| **Algorithm 1**, O₃ → *size-first tree* | `o3.{hpp,cpp}` — `RunO3`, `O3Result` |
| **Algorithm 2 / 4**, (protection-aware) Deepen → *deep tree* | `deepen_prune.{hpp,cpp}` — `Deepen` |
| **Algorithm 3**, Leaf-Prune | `deepen_prune.{hpp,cpp}` — `LeafPrune` |

Variables follow the pseudocode: in `RunO3`, `marked` is the bucket array `#marked`,
`top` the watermark, `num_marked` the per-relation count of marked attributes, `v2e`
the map `f` from an attribute to its relations, and `parent_edge` / `children` the
tree (`parent(r)` / `children(r)`); in `Deepen`, `id`, `id_inv` and `max_vid` are
`id(x)`, `id⁻¹` and `maxVid`.

RPT+ names its two passes the *forward* and *backward* stage. The **deep tree** drives
the forward stage (the bottom-up pass) and the **size-first tree** drives the backward
stage (the top-down pass); RPT+ calls its own counterparts the deep forward tree and
the shallow backward tree.

### What the patch changes

`rpt_plus.patch` touches seven files of RPT+:

| File | Change |
|------|--------|
| `src/optimizer/CMakeLists.txt` | Adds the `esp` subdirectory to the build. |
| `src/include/duckdb/optimizer/predicate_transfer/predicate_transfer_optimizer.hpp` | Makes ESP the planner (`using GraphManager = ESP;`). |
| `src/optimizer/predicate_transfer/predicate_transfer_optimizer.cpp` | Times the planner (`g_last_build_us`), adds the `ESP_DUMP_NAME` tree dump and the `PT_ABORT_AFTER_BUILD` benchmark hook (stop right after planning; used in §8.2), and a debug-only check of the planner's output. |
| `src/optimizer/filter_combiner.cpp` | Suspends DuckDB's clique expansion (§7): an equivalence class of more than 8 columns emits a spanning set of equalities instead of all pairs. |
| `tools/shell/shell.cpp`, `tools/sqlite3_api_wrapper/sqlite3_api_wrapper.cpp` | The shell's `.timer` reports microseconds. |
| `scripts/run_benchmark.py` | Per-query timeout, skip-and-continue on errors, `--threads`, `--cpus`, `--set`, `--progress-file`. |

## Runtime environment variables

No rebuild needed; all are off by default.

| Variable | Effect |
|----------|--------|
| `ESP_DBG=1` | Dumps to `stderr` the hypergraph (attribute equivalence classes, per-table protection / exposure / absorption scores, pairwise protection at each attribute) and the size-first, deepened and pruned trees. Cost when unset: one `getenv` per planner call. |
| `ESP_PROTECT_ROOT=0` | Drops the (exposure-descending, protection-ascending) tie-breakers from the root-picking comparator, leaving cardinality only — RPT+'s "largest table wins" rule. Any other value, or unset, keeps them on. |
| `ESP_DUMP_NAME=<prefix>` | For each query, writes ESP's trees to `<prefix>_deep.csv` (deep tree, forward stage) and `<prefix>_size_first.csv` (size-first tree, backward stage), columns `source,target`. |
| `PT_ABORT_AFTER_BUILD=1` | Aborts the query right after semi-join planning (benchmark hook). |

```bash
# trace one query through ESP
ESP_DBG=1 ./build/release/duckdb mydb.duckdb < my_query.sql 2> esp_trace.log

# dump its two trees
ESP_DUMP_NAME=out_esp ./build/release/duckdb -readonly mydb.duckdb \
    -c "EXPLAIN $(sed 's/;[[:space:]]*$//' my_query.sql)" >/dev/null
# -> out_esp_deep.csv, out_esp_size_first.csv
```

`dump_trees.sh` and `dump_sqlstorm_trees.sh` loop over the TPC-H / JOB / SQLStorm
queries. As written they set `RPT_DUMP_NAME`, which this tree does not read (ESP's
hook reads `ESP_DUMP_NAME`); set `ESP_DUMP_NAME` in them to dump ESP's trees.

## Experiments (§8.1)

§8.1 runs TPC-H (SF 100), the Join Order Benchmark, and the SQLStorm DBA workload under
stock DuckDB v1.3.0, RPT+, and ESP, and reports the median of four runs per query.
RPT+'s benchmark instructions apply unchanged to this tree (see its `README.md` in
`./duckdb/`); [`sqlstorm.md`](sqlstorm.md) walks through SQLStorm. One run:

```bash
python3 -u scripts/run_benchmark.py --shell build/release/duckdb \
    --database <db> --queries <dir of .sql files> --nrun 4 \
    --progress-file results/<bench>_4runs/<bench>_esp.progress \
    > results/<bench>_4runs/<bench>_esp_4runs.txt
```

### Results

| Path | Contents |
|------|----------|
| `results/{tpch100,job,sqlstormDBA}_4runs/<bench>_{vanilla,rpt_plus,esp}_4runs.txt` | Raw output of `run_benchmark.py`, four timings per query. |
| `results/*_4runs/comparison.csv` | Per-query medians, columns `query,duckdb1.3,rpt_plus,esp` (`python3 results/make_comparison.py`). |
| `results/plot_speedup.py` | Builds the scatter plots, including `scatter_combined.pdf` (the figure of §8.1). |
| `results/tree_agreement/` | Per benchmark, whether ESP and RPT+ produce the same trees (`*_summary.csv`), and both systems' trees for every query where they differ (`mismatch/<query>/{esp,rpt}_*.csv`). |
| `logs/correctness.log` | Output of `scripts/run_correctness.py`: per-query comparison of the three systems' results on SQLStorm queries (a partial log: the first 1,755 of 8,677 queries). |

`results/make_comparison.py` and `results/plot_speedup.py` run directly from this
folder (they need no DuckDB tree; plotting needs `matplotlib` and `numpy`).

## Third-party code

RPT+ — <https://github.com/embryo-labs/dynamic-predicate-transfer>, commit
`e5a5633f31ee55769394dd0d916851a44a8e0e09`, MIT license — and, through it, DuckDB
v1.3.0 (MIT license). Neither is stored in this folder; `setup.sh` fetches RPT+ at that
commit into `./duckdb/` (git-ignored), where both stay under their own licenses.
