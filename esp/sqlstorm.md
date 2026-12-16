# SQLStorm Benchmark

> **Scope.** The paper's §8.1 uses the SQLStorm **DBA (1 GB)** workload; the committed
> results are in `results/sqlstormDBA_4runs/`, and `load_stackoverflow.sql` loads
> `./stackoverflow_data/stackoverflow_dba/*.csv`. The walkthrough below was written for
> the larger **Math (12 GB)** variant; the procedure is the same, only the archive and
> the data directory differ. It also predates the current `scripts/run_benchmark.py`:
> that script now takes `--nrun N` (runs per query; the committed results use 4) in
> place of `--max-attempts`, and prints `TIMEOUT:` / `SKIP (error):` lines for failed
> queries. Run `python3 scripts/run_benchmark.py --help` for the current flags.
>
> **Where to run.** All commands below run from the root of the DuckDB tree, i.e.
> `esp/duckdb/` after `./setup.sh` (see `README.md`). `setup.sh` copies `scripts/` and
> `load_stackoverflow.sql` into that tree. `$VANILLA` and `$RPT_PLUS` stand for the two
> baseline binaries (see "The three DuckDB builds").

How to run the SQLStorm experiment: time DuckDB query *planning/execution* on
real StackOverflow queries under three optimizer builds, and determine which
queries succeed on all three systems vs. fail (timeout/error) on at least one.

## What the experiment measures

We run the same set of SQLStorm StackOverflow queries through three DuckDB
builds and record, per query, whether it completed within a timeout and how
long it took:

- **vanilla** — stock DuckDB (no predicate transfer).
- **RPT+** — the Robust Predicate Transfer + optimizer.
- **ESP** — our Efficient Semi-join Planner.

Two outputs come out of it:
1. Per-query timings for each build (for speedup comparisons).
2. The split of the valid query set into *succeeds on all three* vs *fails on at
   least one* — produced by `scripts/split_sqlstorm_by_success.py`.

## Files used

| Path | What it is |
|------|------------|
| `sqlstorm_data/stackoverflow.duckdb` | The ~19 GB StackOverflow database. All three builds query the same file. |
| `sqlstorm_data/valid_duckdb_queries/` | The **12,501** query universe — one `<id>.sql` per query. These are the SQLStorm queries DuckDB accepts. |
| `../SQLStorm/v1.0/stackoverflow/valid_queries.csv` | Upstream source: lists each query and the systems it is valid on. The 12,501 are the rows whose `systems` column contains `duckdb`. |
| `scripts/run_benchmark.py` | Runs one build over the query set, with per-query timeout + retries. |
| `scripts/split_sqlstorm_by_success.py` | Compares the three result files and splits the universe into pass/fail dirs. |
| `results/sqlstorm_{vanilla,rpt,esp}_new.txt` | Benchmark output, one file per build (you choose the names via redirection). |

### The three DuckDB builds

| Build | Binary |
|-------|--------|
| vanilla | `$VANILLA` — stock DuckDB v1.3.0, built separately (see the note below) |
| RPT+ | `$RPT_PLUS` — `build/release/duckdb` of a separate RPT+ checkout |
| ESP | `build/release/duckdb` (this tree; ESP is the built-in semi-join planner) |

Each build must exist before benchmarking that system.

> **The vanilla build must be set up manually.** It is *not* generated from the
> RPT+ repo — it is plain upstream DuckDB at the same version RPT+ is based on,
> so the comparison is apples-to-apples. Install/build that exact DuckDB release
> separately and point `--shell` at it. RPT+ overrides its own version string,
> but the matching stock release is **v1.3.0 ("Ossivalis")** — the
> vanilla binary used here reports exactly that. Verify any build
> with `duckdb -c 'PRAGMA version;'`.

## Obtaining the data (`sqlstorm_data/` is not committed)

`sqlstorm_data/` (the ~19 GB `.duckdb`, the ~12 GB of CSVs, and the 12,501
extracted queries) is too large to commit. It is rebuilt from two upstream
sources: the **SQLStorm repository** (schema + queries) and the **StackOverflow
dataset** hosted by the SQLStorm authors (TU Munich).

### 1. Clone the SQLStorm repository (sibling of the DuckDB tree)

```bash
cd ..        # the directory that holds the DuckDB tree
git clone https://github.com/SQL-Storm/SQLStorm.git
```

This provides everything under `SQLStorm/v1.0/stackoverflow/`:
- `schema.sql` / `schema_nofk.sql` — the table definitions.
- `queries/` — all generated query `.sql` files.
- `valid_queries.csv` — per query, the systems it is valid on.

### 2. Download and extract the StackOverflow data

We use the **StackOverflow Math (12 GB)** variant — that's why the CSV folder is
named `stackoverflow_math/`. Download it from the SQLStorm authors and extract
into `sqlstorm_data/`:

```bash
cd duckdb                              # back in the DuckDB tree
mkdir -p sqlstorm_data && cd sqlstorm_data
wget https://db.in.tum.de/~schmidt/data/stackoverflow_math.tar.gz
tar -xzf stackoverflow_math.tar.gz     # -> sqlstorm_data/stackoverflow_math/*.csv
```

That yields `stackoverflow_math/` with one CSV per table (`Posts.csv`,
`Comments.csv`, `PostHistory.csv`, `Users.csv`, `Votes.csv`, …). The other
dataset sizes (DBA 1 GB, Full 222 GB) and the schema are listed at the bottom of
the SQLStorm README if you need them.

### 3. Build `stackoverflow.duckdb`

`load_stackoverflow.sql` (shipped with this artifact; `setup.sh` copies it to the
DuckDB tree root) creates the schema inline, without foreign-key constraints (they
are not needed for read-only benchmarking), and bulk-loads one CSV per table with
`COPY`. Run it through any of the DuckDB builds:

```bash
# from the DuckDB tree root; the storage format is identical across the builds
$RPT_PLUS \
    sqlstorm_data/stackoverflow.duckdb < load_stackoverflow.sql
```

> The `COPY` paths in `load_stackoverflow.sql` are **relative**
> (`./stackoverflow_data/stackoverflow_dba/<Table>.csv`, i.e. the DBA variant) —
> extract the CSVs there, or edit the paths to point at your CSV directory
> (e.g. `sqlstorm_data/stackoverflow_math/`) before running.

### 4. Extract the DuckDB-valid query set

`valid_queries.csv` has a `query` column (e.g. `3.sql`) and a `systems` column
listing the engines each query is valid on. The 12,501 queries in
`valid_duckdb_queries/` are exactly the rows whose `systems` list contains
`duckdb`, copied from `SQLStorm/v1.0/stackoverflow/queries/`:

```bash
cd duckdb
mkdir -p sqlstorm_data/valid_duckdb_queries
python3 - <<'PY'
import csv, os, shutil
src = '../SQLStorm/v1.0/stackoverflow/queries'
dst = 'sqlstorm_data/valid_duckdb_queries'
with open('../SQLStorm/v1.0/stackoverflow/valid_queries.csv') as f:
    for row in csv.DictReader(f):
        if 'duckdb' in row['systems'].lower():
            shutil.copy2(os.path.join(src, row['query']), os.path.join(dst, row['query']))
print('copied', len(os.listdir(dst)), 'queries')
PY
```

This should report **12,501** queries — the universe the benchmark runs over.

## Running the benchmark

`scripts/run_benchmark.py` runs one build over every query in `--queries` and
prints a line per query. Run it **once per build**, redirecting to a per-build
results file.

```bash
# from the DuckDB tree root

# vanilla
python3 -u scripts/run_benchmark.py \
  --shell    $VANILLA \
  --database sqlstorm_data/stackoverflow.duckdb \
  --queries  sqlstorm_data/valid_duckdb_queries \
  --max-attempts 3 --timeout 10 \
  > results/sqlstorm_vanilla_new.txt

# RPT+
python3 -u scripts/run_benchmark.py \
  --shell    $RPT_PLUS \
  --database sqlstorm_data/stackoverflow.duckdb \
  --queries  sqlstorm_data/valid_duckdb_queries \
  --max-attempts 3 --timeout 10 \
  > results/sqlstorm_rpt_new.txt

# ESP
python3 -u scripts/run_benchmark.py \
  --shell    build/release/duckdb \
  --database sqlstorm_data/stackoverflow.duckdb \
  --queries  sqlstorm_data/valid_duckdb_queries \
  --max-attempts 3 --timeout 10 \
  > results/sqlstorm_esp_new.txt
```

`-u` makes Python unbuffered so the results file fills in live (without it,
output is buffered and the file looks empty for a long time).

### Arguments

| Flag | Default | Purpose |
|------|---------|---------|
| `--shell` | `build/reldebug/duckdb` | DuckDB binary for this build — **set it per build** (see table above). |
| `--database` | — | Path to the StackOverflow `.duckdb` file. |
| `--queries` | — | Directory of `.sql` files to run (the 12,501 valid queries). |
| `--max-attempts` | `3` | How many times to retry a query before giving up. |
| `--timeout` | `10` | Per-attempt timeout in **seconds** (`0` disables). |
| `--threads` | unset | `SET threads=N` inside DuckDB. Unset = DuckDB default (all cores). |
| `--cpus` | unset | Pin the process to a CPU range via `taskset`, e.g. `0-7`. |

### Toggling behavior

- **Timeout** — `--timeout 10` allows each attempt 10 s. Raise it (e.g. `30`)
  to stop borderline-slow queries from being counted as failures.
- **Retries** — `--max-attempts 3`: a query is retried on timeout *or* error,
  up to 3 attempts, and the **first success wins**. Set `--max-attempts 1` to
  do a single pass (~3× faster; no recovery of transient timeouts).
- **Determinism / contention** — timings are wall-clock and are *not* isolated
  from other processes on the machine. For clean comparisons run on an idle box,
  or pin with `--cpus 0-7 --threads 8` so the benchmark and any other load
  aren't oversubscribing the same cores. For the pass/fail split this matters
  far less — the retry + timeout absorb transient spikes.
- **Run order** — runs are independent and sequential; results only need the
  three output files to exist, so you can run the builds in any order or on
  different days.

### Output format

Each query produces one line:

```
Timings for 10004.sql: [0.241]              # succeeded on attempt 1
Timings for 13051.sql: ['timeout', 9.557]   # timed out once, succeeded on retry
SKIP: 10000.sql: ['error', 'error', 'error']# failed all 3 attempts
```

The list shows every attempt in order; a float is that attempt's runtime in
seconds, `'timeout'`/`'error'` is a failed attempt. A query **succeeded** on a
build iff its line starts with `Timings for` (i.e. some attempt produced a
time). `SKIP:` (or a query missing entirely) means it failed on that build.

## Checking progress

While a run is in flight, count processed queries against the 12,501 universe:

```bash
# succeeded / failed so far in the ESP run
grep -c '^Timings for' results/sqlstorm_esp_new.txt
grep -c '^SKIP'        results/sqlstorm_esp_new.txt
# processed = sum of the two; target is 12501
```

`split_sqlstorm_by_success.py` also reports this and prints an `INCOMPLETE`
warning for any build whose processed count is below 12,501 — so it's safe to
run it early just to see where things stand.

## Splitting working vs. erroring queries

Once all three result files are complete, split the universe:

```bash
python3 scripts/split_sqlstorm_by_success.py
```

With no arguments it uses the default paths (the three `*_new.txt` files and
`sqlstorm_data/valid_duckdb_queries`). It:

1. Parses each result file into a *succeeded* set.
2. Intersects them → queries that succeed on **all three** builds.
3. Writes two directories **alongside** the valid-queries dir, each holding
   copies of the matching `.sql` files:
   - `sqlstorm_data/succeed_all_three/`
   - `sqlstorm_data/fail_at_least_one/`
4. Writes `sqlstorm_data/sqlstorm_success_matrix.csv` — one row per query with
   `vanilla,rpt,esp,all_three` 0/1 columns, so you can see *which* build a query
   failed on.

It prints per-build counts and the final split, e.g.:

```
vanilla : 10968 succeeded,  1533 skipped, 12501/12501 processed
rpt     : 10765 succeeded,  1736 skipped, 12501/12501 processed
esp     : 10xxx succeeded,  ...           12501/12501 processed

valid queries       : 12501
succeed on all three: <N>
fail on >= 1 system : 12501 - <N>
```

### Arguments

| Flag | Default | Purpose |
|------|---------|---------|
| `--valid-dir` | `sqlstorm_data/valid_duckdb_queries` | The query universe to split. |
| `--vanilla` / `--rpt` / `--esp` | `results/sqlstorm_{vanilla,rpt,esp}_new.txt` | The three result files. |
| `--succeed-name` | `succeed_all_three` | Output dir name for all-pass queries. |
| `--fail-name` | `fail_at_least_one` | Output dir name for fail-some queries. |
| `--matrix` | `<valid-dir>/../sqlstorm_success_matrix.csv` | Membership CSV path. |

The two output directories are recreated from scratch on each run, so it is
safe to re-run after, say, finishing or re-doing the ESP benchmark.
