# processing_n1000_00 — answering the n1000_00 count(*) query in linear time

`one_load/n1000_00/query.sql` (the 1,000-relation seed-0 query of the benchmark) is an
alpha-acyclic `SELECT count(*)` over 1000 relations (999 single-equality joins). Given a join tree —
`size_first_tree_n1000_00.txt`, 999 edges `child -> parent (vid=Vxx)`, root `r842` —
the exact count is computable in one bottom-up pass (Yannakakis-style count
aggregation): each node's tuple weight is the product, over its children, of the child's
aggregated count for the shared join value; the root's weight sum is the answer.
Runtime is linear in the database size (10^6 tuples), up to big-integer arithmetic:
the exact count here is astronomically large (analytic estimate ≈ **10^712**, from
log10 E[count] = 3 + Σ_edges (3 + log10(min(D1,D2)/(D1·D2)))), so weights are exact
big integers — int64/hugeint/double all overflow.

## Files

| File | Purpose |
|------|---------|
| `yannakakis_count.cpp` | the processor — single file, C++17, no dependencies |
| `export_csvs.sh` | dump tables `r0..r(N-1)` from a DuckDB DB (or a setup.sql build) to per-table CSVs |
| `verify_count.py` | independent Python reimplementation (its own parser/union-find, Python bigints) |
| `ground_truth_small.sh` | row-scaled small-instance check: C++ == DuckDB direct execution == Python |
| `size_first_tree_n1000_00.txt` | the join tree (input, pre-existing): the size-first tree O₃ builds for this query |

## Runbook

From this directory:

```bash
# 1. Export the data the benchmarks actually query (read-only on the DB; ~1000 CSVs, ~16 MB)
./export_csvs.sh -b ../../esp/duckdb/build/release/duckdb \
    -d ../generated_databases/n5000_00.duckdb -o data -n 1000

# 2. Compile
clang++ -O2 -std=c++17 -o yannakakis_count yannakakis_count.cpp

# 3. Answer the query
./yannakakis_count ../one_load/n1000_00/query.sql \
    size_first_tree_n1000_00.txt data
#   -> prints COUNT=<exact integer>, digit count, timings

# 4. Cross-check with the independent Python implementation (same inputs; slower)
python3 verify_count.py ../one_load/n1000_00/query.sql \
    size_first_tree_n1000_00.txt data
#   -> its COUNT= line must be byte-identical to step 3's

# 5. Ground truth vs DuckDB on row-scaled small instances (validates the algorithm
#    itself against DuckDB's executor; full-size is infeasible for DuckDB — even
#    n010_00 at 1000 rows/table joins to ~3e11 output rows). This step reads the
#    per-size files in ../generated_sql/, which are not stored: create them first.
( cd .. && graphgen/generate_all.sh "10 20" "0 1" && python3 sql_synthesis/gen_all_sql.py )
./ground_truth_small.sh n010_00 300
./ground_truth_small.sh n010_01 300
./ground_truth_small.sh n020_00 100
```

A data-free sanity check (parses query + tree, validates, no CSVs needed):

```bash
./yannakakis_count ../one_load/n1000_00/query.sql \
    size_first_tree_n1000_00.txt --validate-only
```

## What the program verifies before counting

It does **not** trust the tree file. It re-derives the join variables from `query.sql`
(union-find over the 999 column equalities → 89 equivalence classes) and checks:

- tree nodes == query relations, single root, connected;
- every tree edge's endpoint bags share **exactly one** variable (that variable's
  columns are the edge's join key on each side);
- the **running intersection property** (each variable's relations form a connected
  subtree) — the precondition making bottom-up aggregation exact;
- the file's `vid` labels map 1-to-1 onto the derived variables (cross-check only).

Any violation aborts with a message; a wrong tree cannot silently produce a count.

## Data provenance

Two candidate "underlying databases" exist and they **differ**:

1. **`generated_databases/n5000_00.duckdb` (used here).** The benchmark harness runs
   every query size, including n1000_00, against this shared DB
   (`one_load/n1000_00/query.sql`; the query references tables `r0..r999`, and the
   per-size setup files are prefixes of each other's table lists: n010 ⊂ n1000 ⊂
   n5000). So its `r0..r999` are exactly the tables the n1000_00 benchmark queries —
   counts computed on this export are directly comparable to any DuckDB execution
   measurement.
2. **A fresh build from `generated_sql/n1000_00/setup.sql`** (`export_csvs.sh -s ...`;
   `generated_sql/` is not stored, see the parent README for how to regenerate it).
   This does *not* reproduce (1): `one_load/load_db.py` loaded the DB in 250-table
   batches with `setseed(0.42)` only in the first batch, and DuckDB's `random()`
   stream is version-dependent besides. For the same reason two loads of (1) hold
   different rows in every table after the first 250, so the exact count can differ
   from load to load.

The tool itself is agnostic — it counts whatever CSVs it is given.

## Notes

- Values in column `aD` are uniform over [1, D] *inclusive* (DuckDB's double→BIGINT
  cast rounds); the tool sizes its per-value count tables by observed max, never by
  parsing column names.
- Expected cost: ~10^6 big-integer multiplications on numbers of ≤ ~80 limbs
  (schoolbook); the full n1000_00 run should take on the order of seconds, dominated
  by bignum arithmetic near the root — the data pass itself is linear.
- `--tree-from-query` uses the query graph itself as the join tree (for these
  generated fk-tree queries the query graph is a tree; the same validation still runs).
  This is what `ground_truth_small.sh` uses, since a size-first tree file only exists for n1000_00.
