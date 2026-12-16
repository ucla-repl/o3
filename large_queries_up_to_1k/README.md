# Semi-join planning on large queries (§8.2, §8.4)

Benchmark harness for semi-join planning on very large join queries. It
generates synthetic foreign-key join queries (following Neumann & Radke,
SIGMOD'18; see [Third-party code](#third-party-code)), loads a single shared
database per seed, and times DuckDB query planning under three variants:

- **vanilla** — stock DuckDB v1.3.0 (baseline; no predicate-transfer phase).
- **rpt+** — RPT+, the robust-predicate-transfer optimizer.
- **esp** — **ESP** (*Efficient Semi-join Planner*), our planner ([`../esp/`](../esp/)).

For each query size it separately measures the isolated semi-join planning time
(the `Build()` function, via `g_last_build_us`) and the full `EXPLAIN` planning
time:

| Paper | Measurement | Raw results | Figure |
|-------|-------------|-------------|--------|
| **§8.2** *Semi-join Planning Scales Log-Linearly* | `Build()` time, ESP vs. RPT+ | `results/one_load/text/one_load_build_{rptplus,esp}_s00.txt` | `results/one_load/images/build_median.pdf` (`plot/plot_build_median.py`) |
| **§8.4** *What Limits Query Optimization* | `EXPLAIN` time, all three | `results/one_load/text/one_load_explain_{vanilla,rptplus,esp}_s00.txt` | `results/one_load/images/explain_median.pdf` (`plot/plot_explain_median.py`) |

The paper reports sizes 10–1,000 relations for seed 0 (median of four runs); the
committed queries (`one_load/`) go up to 5,000 relations and cover seeds 0–10.
`plot/plot_scaling.py` additionally aggregates over several seeds (mean + spread)
and plots speedups over a baseline.

For *how* the queries and their data are designed (tree shape, domain-named
attributes, the FK/FK simplification, the 1,000-row data model, BFS join order,
and the one-load scheme), see [design.md](design.md).

## Prerequisites

1. Three DuckDB trees built in release mode. The defaults below place them next
   to this folder — any location works via the `*_REPO` env vars.

   ```
   <repository root>/
     large_queries_up_to_1k/   <- this folder
     esp/duckdb/               <- ESP              (ESP_REPO; created by ../esp/setup.sh)
     rpt+/                     <- RPT+ baseline    (RPT_REPO)
     duckdb1.3/                <- stock DuckDB     (VANILLA_REPO)
   ```

2. **Build instrumentation (required for Build() timing).** `libduckdb` must
   export `g_last_build_us` and honor `PT_ABORT_AFTER_BUILD`. The ESP tree
   already does (it is part of `../esp/rpt_plus.patch`); the RPT+ baseline needs
   the small patch below. Without it, RPT+ Build() times are unavailable.
   `vanilla` is left untouched. See
   [Build instrumentation](#build-instrumentation).

3. Build each tree:

   ```bash
   ( cd ../esp && ./setup.sh && cd duckdb && make release )   # ESP
   ( cd ../rpt+ && make release )                             # RPT+ (after patching)
   ( cd ../duckdb1.3 && make release )                        # stock DuckDB
   ```

4. Python 3 with `matplotlib` and `numpy`; a C++17 compiler and CMake; `g++`
   (for graphgen); GNU `timeout` and `nproc` (coreutils); bash ≥ 4.

The scripts target Linux, where the paper's experiments ran. They also run on
macOS with two adjustments, neither of which needs a source change: a bash ≥ 4 on
the `PATH` (the system bash 3.2 lacks `mapfile`), and
`LDFLAGS=-Wl,-U,_g_last_build_us` in the environment when the harness is compiled,
because Apple's linker otherwise rejects the weak `g_last_build_us` reference
against stock DuckDB.

## Quick start

One command runs the whole experiment (setup → benchmark all three variants →
plot) on the committed queries in `one_load/` (no query generation needed):

```bash
SEEDS=0 ./reproduce_experiment.sh        # seed 0 only: the runs behind the paper's figures
./reproduce_experiment.sh                # seeds 0-10
python3 plot/plot_build_median.py        # -> results/one_load/images/build_median.pdf   (§8.2)
python3 plot/plot_explain_median.py      # -> results/one_load/images/explain_median.pdf (§8.4)
```

Flags:
- `--regen` — rebuild each seed's queries from scratch (graphgen → SQL →
  one-load) instead of using the committed ones. This **overwrites** the files in
  `one_load/`, and graphgen's output is platform-dependent (see
  [Seeds and reproducibility](#seeds-and-reproducibility)); leave it off to
  reproduce the paper's numbers. Needed only for seeds above 10.
- `--force` — rebuild each n=5000 database even if it already exists.
- `--max-size N` — cap benchmarked sizes at ≤ N tables (default: 1000).

### Parameters (env overrides)

All defaults are relative to this folder's location — nothing machine-specific is
hardcoded. Override any of them for different layouts or tuning:

| Var | Default | Meaning |
|-----|---------|---------|
| `RPT_REPO` | `../rpt+` | RPT+ baseline repo location |
| `ESP_REPO` | `../esp/duckdb` | ESP DuckDB tree (created by `../esp/setup.sh`) |
| `VANILLA_REPO` | `../duckdb1.3` | stock DuckDB repo location |
| `DUCKDB_BUILD` | `build/release` | build subdir within each repo |
| `SEEDS` | `0 1 … 10` | seeds to run |
| `THREADS` | `1` | DuckDB `threads` (planning is single-threaded regardless) |
| `BENCH_TIMEOUT` | `1800` | per-repeat wall budget, seconds (safety net; each benchmark process is killed after repeats × this) |

```bash
SEEDS="0 1 2" BENCH_TIMEOUT=30 RPT_REPO=../builds/rpt+ ./reproduce_experiment.sh --regen --max-size 100
```

Console output is tee'd to `logs/reproduce_<timestamp>.log`. Each seed's
n=5000 database is ≈1.27 GB — running all 11 seeds needs ample disk.

Outputs land in `results/`:
- `one_load/text/one_load_build_{rptplus,esp}_sSS.txt` — per-seed **Build()** timings (Part 1).
- `one_load/text/one_load_explain_{vanilla,rptplus,esp}_sSS.txt` — per-seed **EXPLAIN** timings (Part 2).
- `one_load/images/one_load_{explain,build,speedup_explain,speedup_build}.png` — figures
  (aggregated over all seeds, mean + spread).

The committed results cover seed 0 (`*_s00.txt`). The committed PNGs under
`results/*/images/` are exploratory plots rendered before ESP got its name; their
legends still read `jtc` / `JTC`, which is ESP. The paper's figures are the two PDFs.

## Methodology

- **Two separate passes; repeats = 4; every run recorded.** The main experiment
  runs as two independent passes, each writing every individual run to its file:
  - **Part 1 — Build() timing** (`run_build.sh --phase build`): **rpt+ and esp
    only**, ascending by size up to the cap (default 1000 tables). Each run
    sets `PT_ABORT_AFTER_BUILD` so the optimizer throws right after `Build()`,
    isolating its duration and skipping the rest of planning (so Build() is
    cheap and measurable even on queries far too large to fully EXPLAIN). Lines
    are `metric=build … build_runs=[…]`. When all runs at a size fail (a
    `TIMEOUT` before reaching `Build()`, or an error) that variant has hit its
    Build() ceiling and the ascending sweep **stops**.
  - **Part 2 — EXPLAIN timing** (`run_explain.sh --phase explain`): **all three
    variants** (vanilla, rpt+, esp), ascending by size up to the same cap.
    The harness is all-or-nothing per size, so when every repeat
    at a size fails (a `TIMEOUT` or error) that variant has hit its ceiling and
    the sweep **stops**. Lines are `metric=explain … runs=[…]`.
  `Build()` (predicate transfer graph construction) runs as part of the
  optimizer, so it is measurable via the build-abort above; the EXPLAIN pass
  measures the whole plan wall (Build() included).
- **`threads=1`** by default: DuckDB planning/optimization is single-threaded,
  so EXPLAIN time doesn't change with more threads (they only speed up
  execution). `max_expression_depth=100000` is a stack-depth safety limit
  (default 1000), not a performance knob.
- **Per-repeat timeout (safety net, not a measurement cutoff).** Each query runs
  as its own process wrapped in `timeout -k 5 $((REPEATS × BENCH_TIMEOUT))s` — a
  real **SIGKILL**. (DuckDB's optimizer does not poll interrupts, so an in-process
  cancel cannot bound a slow EXPLAIN; only killing the process does.) The default
  budget of 1800 s **per repeat** is far above any observed planning time at
  sizes ≤ 1000, so in practice every size completes; the cap exists to bound a
  genuine hang, and a `TIMEOUT` row (dropped from plots) means a single run
  exceeded the per-repeat budget. Re-opening the ~1.3 GB DB per process
  is cheap — DuckDB opens persistent files lazily (~0.2 s).

## Seeds and reproducibility

A *seed* fixes the entire random query set. For a seed `SS`, the pipeline builds
a single n=5000 database (`generated_databases/n5000_SS.duckdb`) from that seed's
schema and rewrites every query size (10–5000) onto it — so all sizes for a seed
share one DB load.

**What is stored.** Only what the benchmarks read: for seeds 0–10,
`one_load/setup_SS.sql` (the 5,000-table schema and data generator) and
`one_load/nXXXX_SS/query.sql` (one query per size), plus the results for seed 0.
These are the exact queries behind the paper's figures. The intermediate outputs
of the generator — `generated_queries_json/`, `generated_join_trees/`,
`generated_sql/` — are **not stored**; the code that produces them is
(`graphgen/`, `sql_synthesis/`, `one_load/generate_one_load.py`), and
`--regen` or [stages 1–3](#stage-by-stage-manual) recreate them for any seed.

**What regeneration reproduces.**

- *Stages 2 and 3 (SQL synthesis, one-load rewriting) are exact.* From a given
  graphgen JSON they produce the same SQL byte for byte on any platform. For
  seeds 0–10, `generated_sql/nXXXX_SS/query.sql` is byte-identical to
  `one_load/nXXXX_SS/query.sql`, and `generated_sql/nXXXX_SS/setup.sql` is the
  `setseed` line followed by the first `XXXX` `CREATE TABLE` statements of
  `one_load/setup_SS.sql` — so nothing the experiments read was lost by not
  storing `generated_sql/`.
- *Stage 1 (graphgen) is deterministic on a given machine but depends on the
  platform's floating point* (its scale factor is computed in `long double`, and
  its Zipf sampler calls `pow`). The committed queries were generated on x86-64
  Linux. On another platform some queries can come out different — equally valid
  draws from the same distribution. For example, on arm64 macOS a regenerated
  seed 0 reproduces `one_load/setup_00.sql` and the queries with 10–800 relations
  byte for byte, while the queries with 900–5,000 relations join the same pairs
  of tables but pick a different attribute on some joins (1 of the 999 joins at
  1,000 relations, 53 of 899 at 900).

To see what your platform reproduces, regenerate a seed and compare with the
committed files:

```bash
graphgen/generate_all.sh "" 0                                    # stage 1
python3 sql_synthesis/gen_all_sql.py generated_queries_json/fk-tree-*-00.json   # stage 2
python3 one_load/generate_one_load.py --seed 0                   # stage 3
git status --short one_load      # no output = identical to the committed queries
git checkout -- one_load         # restore the committed queries
```

**The database rows are random.** `one_load/load_db.py` seeds DuckDB's `random()`
only for its first batch of 250 tables, so the row values of the remaining tables
differ from load to load. The schema, the value domains and the table sizes
(exactly 1,000 rows each) are always the same, and the experiments here measure
planning time only — no query is executed.

## How the pipeline works (one-load model)

All query sizes are benchmarked against a **single n=5000 database** per seed.
Each size's query is rewritten to reference tables of that shared schema, so the
DB is loaded once instead of once per size.

```
graphgen/graphgen.cpp ─compile─▶ graphgen/build/graphgen
   └─ generate.sh <size> <seed> ─▶ generated_queries_json/fk-tree-SSSS-II.json   (regenerated, gitignored)
                                   generated_join_trees/tree-SSSS-II.dot         (regenerated, gitignored)
sql_synthesis/gen_all_sql.py ───▶ generated_sql/nSSS_II/{setup.sql,query.sql}    (regenerated, gitignored)
one_load/generate_one_load.py ──▶ one_load/setup_II.sql + one_load/nSSS_II/query.sql (committed, seeds 0–10)
one_load/load_db.py ────────────▶ generated_databases/n5000_II.duckdb            (gitignored)
benchmark/compile.sh <name> <build> ▶ benchmark/build_{vanilla,rptplus,esp}/run_benchmarks
one_load/run_build.sh ──────────▶ results/one_load/text/one_load_build_{rptplus,esp}_sII.txt        (Part 1)
one_load/run_explain.sh ────────▶ results/one_load/text/one_load_explain_{vanilla,rptplus,esp}_sII.txt (Part 2)
plot/plot_scaling.py ───────────▶ results/one_load/images/one_load_*.png
plot/plot_{build,explain}_median.py ▶ results/one_load/images/{build,explain}_median.pdf      (paper figures)
```

(`II` = the two-digit seed.) The harness is compiled **once per variant**;
`compile.sh <name> <build-location>` puts each variant's binaries in
`build_<name>/`.

## Build instrumentation

The ESP tree needs nothing: `../esp/rpt_plus.patch` already defines
`g_last_build_us`, times `Build()`, and adds the `PT_ABORT_AFTER_BUILD` hook.
Apply this minimal patch to the **RPT+ baseline**, in
`src/optimizer/predicate_transfer/predicate_transfer_optimizer.cpp`, then
`make release`. It defines `g_last_build_us`, times `Build()`, and adds the
`PT_ABORT_AFTER_BUILD` benchmark hook.

Near the includes:

```cpp
#include <chrono>
#include <cstdlib>
#include "duckdb/common/exception.hpp"
```

At file scope before `namespace duckdb {`:

```cpp
long long g_last_build_us = 0;
```

In `PredicateTransferOptimizer::PreOptimize`, time the `graph_manager.Build(*plan)`
call and add the abort hook before `return plan;`:

```cpp
using clock = std::chrono::steady_clock;
auto t0 = clock::now();
graph_manager.Build(*plan);
g_last_build_us = std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - t0).count();
if (std::getenv("PT_ABORT_AFTER_BUILD"))
    throw InvalidInputException("predicate_transfer_build_only_abort");
```

The harness declares `g_last_build_us` as a **weak** reference, so the same
binary also links against `vanilla` (unresolved ⇒ treated as 0 µs and excluded
from build plots).

## Stage-by-stage (manual)

`./reproduce_experiment.sh` runs all of this end to end; the stages below are the
same pipeline broken out with **expected output** so you can run or debug it
piecewise. Run from `large_queries_up_to_1k/`. Stages 1–3 are only needed to
regenerate a seed's queries — skip them to use the committed queries in `one_load/`
(seeds 0–10) and start at stage 4.

### Summary

| # | Stage | Command | Produces |
|---|-------|---------|----------|
| 0 | Build the three trees | `make release` in `../rpt+`, `../esp/duckdb`, `../duckdb1.3` | `libduckdb` per variant |
| 1 | Generate query graphs | `graphgen/generate_all.sh "" <seed>` | `generated_queries_json/`, `generated_join_trees/` |
| 2 | Translate to SQL | `python3 sql_synthesis/gen_all_sql.py` | `generated_sql/nXXXX_SS/{setup,query}.sql` |
| 3 | Build one-load queries | `python3 one_load/generate_one_load.py --seed N` | `one_load/setup_SS.sql`, `one_load/nXXXX_SS/query.sql` |
| 4 | Load database | `python3 one_load/load_db.py --shell <duckdb> --seed N` | `generated_databases/n5000_SS.duckdb` (~1.27 GB) |
| 5 | Compile harness | `benchmark/compile.sh <name> <build>` | `benchmark/build_<name>/run_benchmarks` |
| 6a | Build() timing (Part 1) | `one_load/run_build.sh --db … --benchmark … --max-size 1000 --out …` (rpt+, esp) | `results/one_load/text/one_load_build_<variant>_sSS.txt` |
| 6b | EXPLAIN timing (Part 2) | `one_load/run_explain.sh --db … --benchmark … --max-size 1000 --out …` (all three) | `results/one_load/text/one_load_explain_<variant>_sSS.txt` |
| 7 | Plot | `python3 plot/plot_scaling.py --series … --mode …` | `results/one_load/images/one_load_<mode>.png` |

### Stage 0 — Build the three trees

Build ESP (via `../esp/setup.sh`), RPT+ (after applying the
[instrumentation patch](#build-instrumentation)) and stock DuckDB, then confirm the
symbol is exported (full DuckDB builds; slow).

```bash
( cd ../esp && ./setup.sh && cd duckdb && make release )   # ESP
( cd ../rpt+ && make release )                             # RPT+
( cd ../duckdb1.3 && make release )                        # stock DuckDB
nm -D ../rpt+/build/release/src/libduckdb.so       | grep g_last_build_us
nm -D ../esp/duckdb/build/release/src/libduckdb.so | grep g_last_build_us
```

Expected — both `nm` calls print the symbol (vanilla intentionally omits it):

```
0000000002a1b2c8 B g_last_build_us
```

### Stage 1 — Generate query graphs

**`graphgen/generate_all.sh [sizes] [seeds]`** generates the whole size sweep for
a seed (auto-compiles `graphgen/build/graphgen` if stale). Empty first arg keeps
the default sizes (10…5000). Use **`graphgen/generate.sh <size> <seed>`** for one.

```bash
graphgen/generate_all.sh "" 0        # default sizes, seed 0
```

Expected → one JSON + DOT per size:

```
generated_queries_json/fk-tree-0010-00.json  …  fk-tree-5000-00.json
generated_join_trees/tree-0010-00.dot        …  tree-5000-00.dot
```

### Stage 2 — Translate query graphs to SQL

**`sql_synthesis/gen_all_sql.py [query.json …]`** converts each graph JSON into
per-size `setup.sql` + `query.sql` (pure SQL synthesis; no DuckDB). No args
processes every JSON in `generated_queries_json/`.

```bash
python3 sql_synthesis/gen_all_sql.py
```

Expected → `generated_sql/nXXXX_00/setup.sql` and `.../query.sql` for every size.

### Stage 3 — Build the shared one-load queries

**`one_load/generate_one_load.py --seed N`** rewrites every size's query onto the
single n=5000 seed-`SS` schema.

```bash
python3 one_load/generate_one_load.py --seed 0
```

Expected → `one_load/setup_00.sql` plus `one_load/nXXXX_00/query.sql` for every size.

### Stage 4 — Load the shared database

**`one_load/load_db.py --shell <duckdb> --seed N`** loads that seed's schema into
one DuckDB file (any variant's `duckdb` CLI works).

```bash
python3 one_load/load_db.py --shell ../rpt+/build/release/duckdb --seed 0
```

Expected — batched progress, then a ~1.3 GB `generated_databases/n5000_00.duckdb`
(the folder is created if missing; an existing database is kept unless `--force`):

```
Loading n=5000 seed-0 database into …/generated_databases/n5000_00.duckdb
Total tables: 5000  (batch size: 250)
    250/5000  (5%)
  …
   5000/5000  (100%)

Done. Database: …/generated_databases/n5000_00.duckdb (1291.5 MB)
```

### Stage 5 — Compile the harness per variant

**`benchmark/compile.sh <name> <build-location>`** builds against that variant's
`libduckdb`; `<name>` labels the output dir.

```bash
benchmark/compile.sh rptplus ../rpt+/build/release
benchmark/compile.sh esp     ../esp/duckdb/build/release
benchmark/compile.sh vanilla ../duckdb1.3/build/release
```

Expected — per variant, two binaries under `benchmark/build_<name>/`:

```
Built (rptplus): .../benchmark/build_rptplus/run_benchmarks
                 .../benchmark/build_rptplus/profile_query
      headers:   .../rpt+/src/include
      libduckdb: .../rpt+/build/release/src
```

Quick smoke test (fast) — 4 build + 4 EXPLAIN runs on the smallest query:

```bash
benchmark/build_rptplus/run_benchmarks \
    generated_databases/n5000_00.duckdb one_load/n010_00/query.sql --phase both --repeats 4
```

```
query: n010_00  phase: both  repeats: 4
  build run 1: 51 us
  … build run 4: 51 us
  explain run 1: 17.20 ms
  … explain run 4: 17.70 ms
```

### Stage 6 — Benchmark each variant (two passes)

The main experiment runs in two passes (seed 0 shown; loop over seeds for the full
run). Each query runs as its own `run_benchmarks` process bounded by
`timeout -k 5 $((REPEATS × BENCH_TIMEOUT))s` (SIGKILL) — a per-repeat safety budget,
not a measurement cutoff; re-opening the DB per query is cheap (~0.2 s).

**Part 1 — Build() timing** (`one_load/run_build.sh --phase build`): **rpt+ and esp
only**, ascending up to `--max-size`; the sweep **stops** as soon as all runs
at a size fail.

```bash
db=generated_databases/n5000_00.duckdb
one_load/run_build.sh --db $db --benchmark benchmark/build_rptplus/run_benchmarks --seed 0 --max-size 1000 --out results/one_load/text/one_load_build_rptplus_s00.txt
one_load/run_build.sh --db $db --benchmark benchmark/build_esp/run_benchmarks     --seed 0 --max-size 1000 --out results/one_load/text/one_load_build_esp_s00.txt
```

**Part 2 — EXPLAIN timing** (`one_load/run_explain.sh --phase explain`): **all three
variants**, ascending up to `--max-size`; the sweep **stops** for a
variant as soon as all runs at a size fail.

```bash
one_load/run_explain.sh --db $db --benchmark benchmark/build_vanilla/run_benchmarks --seed 0 --max-size 1000 --out results/one_load/text/one_load_explain_vanilla_s00.txt
one_load/run_explain.sh --db $db --benchmark benchmark/build_rptplus/run_benchmarks --seed 0 --max-size 1000 --out results/one_load/text/one_load_explain_rptplus_s00.txt
one_load/run_explain.sh --db $db --benchmark benchmark/build_esp/run_benchmarks     --seed 0 --max-size 1000 --out results/one_load/text/one_load_explain_esp_s00.txt
```

Expected — progress per query, then a results file with one line per query. A Part 1
build line and a Part 2 explain line respectively (timed-out queries appear as
`… TIMEOUT (>1800s/run, process cap 7200s)` and are dropped from plots):

```
n010_00           metric=build    build_avg=      51.7 us  build_runs=[50, 52, 53, 51]
n010_00           metric=explain  avg=      17.46 ms  runs=[16.80, 17.20, 18.10, 17.70]
```

### Stage 7 — Plot

**`plot/plot_scaling.py --series NAME=GLOB … --baseline NAME --mode …`** pools all
matched seed files per size and plots mean + spread.

```bash
for m in explain build speedup_explain speedup_build; do
  case "$m" in
    explain|speedup_explain)   # Part 2 files, all three variants
      series=(--series "vanilla=results/one_load/text/one_load_explain_vanilla_s*.txt"
              --series "rpt+=results/one_load/text/one_load_explain_rptplus_s*.txt"
              --series "esp=results/one_load/text/one_load_explain_esp_s*.txt")
      base=(--baseline vanilla) ;;
    build|speedup_build)       # Part 1 files, rpt+ and esp only
      series=(--series "rpt+=results/one_load/text/one_load_build_rptplus_s*.txt"
              --series "esp=results/one_load/text/one_load_build_esp_s*.txt")
      base=(--baseline rpt+) ;;
  esac
  python3 plot/plot_scaling.py "${series[@]}" "${base[@]}" --mode "$m" \
      --out results/one_load/images/one_load_${m}.png
done
```

Expected — a printed table per mode, then four PNGs:

```
Full EXPLAIN Time  (unit: ms)
Saved: results/one_load/images/one_load_explain.png
…
results/one_load/images/one_load_{explain,build,speedup_explain,speedup_build}.png
```

### Run a single query

**`benchmark/build_<name>/run_benchmarks <db> <query.sql> [flags]`** — time one
query directly. Flags: `--phase both|explain|exec` (default `both`), `--repeats N`
(default 4), `--disable-optimizers <list>`, `--out <file>` (appends one line;
otherwise prints to stdout only).
```bash
benchmark/build_rptplus/run_benchmarks \
    generated_databases/n5000_00.duckdb \
    one_load/n010_00/query.sql --phase both --repeats 4
```

`--phase both` records 4 build-timing + 4 EXPLAIN-timing runs; `--phase explain`
or `--phase exec` times a single metric (plan-only / full execution). Add
`--out <file>` to append the timing line; `--disable-optimizers <list>` to
disable optimizers (e.g. `join_order`).

## Optional: time a full query execution

The main experiment times **planning** only. To measure how long one chosen query
actually **runs** under a given variant, use **`one_load/run_large.sh`** — it executes a
single query once (`--phase exec`) and reports the benchmark's own real query time (its
`exec run 1: N ms` line, excluding process start-up and the ~0.2 s DB open). This is a
one-off complement to the size-swept, plan-only main run — handy for spot-checking how a
real plan behaves at a chosen large size.

```bash
# Run the size-2000 seed-0 query to completion under ESP and time it:
one_load/run_large.sh --size 2000 --variant esp
```

`--variant` picks the config: `vanilla` (a.k.a. `duckdb1.3`), `rpt+`, or `esp`
(default: `esp`). The binary is chosen from `benchmark/build_<variant>/` automatically
(override with `--benchmark`). By **default there is no timeout** (a full execution can
take minutes — even a small size is slow to run on the shared ~1.3 GB DB); pass
`--timeout SECS` to bound it with a real SIGKILL. Other flags: `--seed` (default 0),
`--db` (default the seed's `n5000_SS.duckdb`), `--repeats` (default 1),
`--phase exec|explain|both` (default `exec`), `--out`. Results append to
`results/one_load/large/large_<variant>_sSS_nSIZE.txt` and are also printed:

```
==> single large-query run
==> Variant:    esp
==> Query:      one_load/n2000_00/query.sql  (size=2000 seed=0)
  exec run 1: 43600.00 ms
==> Done. esp exec run 1 real query time: 43600.00 ms (43.60s).
```

## Directory guide

| Path                       | Contents |
|----------------------------|----------|
| `graphgen/`                | `graphgen.cpp` query generator and `Random.hpp` (third-party, see below) + `compile.sh`, `generate.sh`, `generate_all.sh` |
| `sql_synthesis/`           | JSON → SQL translation (`json_to_sql.py`, `gen_all_sql.py`) + validation |
| `benchmark/`               | C++ harness (`run_benchmarks.cpp`, `profile_query.cpp`), `CMakeLists.txt`, `compile.sh` |
| `one_load/`                | Query generation, DB loader, Build() pass `run_build.sh`, EXPLAIN pass `run_explain.sh` (legacy combined `run_bench.sh`), optional single-query `run_large.sh` (+ `probe_common.sh` helpers), committed queries |
| `plot/`                    | `plot_build_median.py`, `plot_explain_median.py` (the paper's figures), `plot_scaling.py` (multi-seed figures) |
| `generated_queries_json/`  | graphgen output (not stored; created by stage 1, gitignored) |
| `generated_join_trees/`    | Graphviz DOT join trees (not stored; created by stage 1, gitignored) |
| `generated_sql/`           | per-size `setup.sql` + `query.sql` (not stored; created by stage 2, gitignored) |
| `generated_databases/`     | DuckDB databases (gitignored; regenerate via `load_db.py`) |
| `results/one_load/text/`   | per-seed timings (`.txt`) |
| `results/one_load/images/` | figures: `build_median.pdf`, `explain_median.pdf` (paper), exploratory `.png` |
| `processing_n1000_00/`     | answers the 1,000-relation seed-0 `count(*)` query in linear time over its size-first tree (own README) |
| `results/profiles/`        | DuckDB planning-profile JSON |
| `results/legacy/`          | pre-one-load per-size experiment artifacts (kept for reference) |
| `logs/`                    | `reproduce_experiment.sh` run logs (gitignored) |

## Reproducing from scratch

```bash
./reproduce_experiment.sh --regen --force
```

Rebuilds every seed's queries from graphgen (overwriting the committed ones in
`one_load/`; see [Seeds and reproducibility](#seeds-and-reproducibility)), reloads
each database, re-benchmarks all three variants, and regenerates the multi-seed
figures.

## Third-party code

`graphgen/graphgen.cpp` and `graphgen/Random.hpp` are due to the query generator of

> Thomas Neumann and Bernhard Radke. *Adaptive Optimization of Very Large Join
> Queries.* In Proceedings of the 2018 International Conference on Management of
> Data (SIGMOD '18), Houston, TX, USA, June 10–15, 2018, pages 677–692. ACM.
> <https://doi.org/10.1145/3183713.3183733>

`Random.hpp` is used unmodified. `graphgen.cpp` is their generator extended by us
to record foreign-key metadata for every join (attribute domains, PK/FK vs. FK/FK,
join domain, tree root) and to emit JSON and Graphviz DOT output; see
[design.md](design.md) for what the extensions add and why.
