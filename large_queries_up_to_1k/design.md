# Query & Data Design

This document explains **how the large-join queries and their data are designed
and built**, and the reasoning behind the key decisions. It's the "why/how it
works" companion to the [README](README.md) (which is the "how to run it"). If
you're getting up to speed on this benchmark, read this first.

The pipeline turns a random *query graph* into an executable `SELECT count(*)`
over synthetic tables. The stages — generate graph → translate to SQL →
synthesize data → share one database — are each summarized in the README; here
we cover the design decisions inside them. Much of this is also written up in
§3.2 ("Large Query Benchmark Generation") of the paper.

## Goal: queries bigger than any standard benchmark

ESP is a *linear-time* semi-join planner, so its advantage over RPT+'s
quadratic planning only shows up at large numbers of tables. Standard
benchmarks (TPC-H, JOB, etc.) top out at a few dozen joins. We needed queries
with **hundreds to thousands of tables** to exercise planning-time scaling, so
we generate them synthetically — up to 5,000 tables.

What the experiment actually measures is **planning time**, not query execution.
That single fact drives most of the design choices below: the *graph structure*
and *table count* matter; the data sizes and exact selectivities don't.

## Foundation: GraphGen (Neumann & Radke, SIGMOD'18)

[GraphGen](https://doi.org/10.1145/3183713.3183733) is a synthetic *query
structure* generator from the HugeJoin paper. It was built to stress join-order
optimizers, so it emits only the query shape — relations, join edges, and
cardinality estimates — **not** executable SQL or any data. We use it as the
foundation and fill in the gaps (attributes, real schema, data, SQL).

GraphGen can emit several graph shapes (chain, cycle, star, clique, grid,
tree). **We use only trees.** Acyclic (tree-shaped) queries are exactly the
class ESP and RPT+ target: an alpha-acyclic query has a unique canonical join
tree, which is what enables linear-time semi-join planning via one upward +
one downward pass. Cyclic shapes don't have a clean join tree, so they're out
of scope.

### How GraphGen builds a relation (`graphgen.cpp`)

- **Cardinality** is drawn from a random size class: S (10–100), M (100–1k),
  L (1k–10k), XL (10k–100k), then scaled up by 1000 in the JSON.
- **Attributes** are added one at a time, each with an integer **domain size**
  `d` drawn from its own size class (S 2–10, M 10–100, L 100–500, XL 500–1000).
  Attributes keep getting added until the running product of domains would
  exceed the relation's cardinality. Each attribute is identified *by its
  domain size* — there is no separate attribute name.

### How the tree is built

`createTree` does a random walk: starting from one node, it repeatedly jumps to
a random not-yet-visited node and adds an edge to it, until all nodes are
connected. That yields a spanning tree — connected and acyclic — so an
`n`-table query has exactly `n − 1` join edges.

Foreign-key selectivities are then filled in by a recursive pass
(`computeForeignKeySelectivities`) that starts from the highest-degree / largest
relation, picks an attribute on each side of every edge, and decides PK/FK
(~90%) vs FK/FK, computing a selectivity from the chosen domain and a
Zipf-drawn number of "discarded" key values. It also records the **tree root**.
These numbers feed GraphGen's original use case (cardinality estimation); for
us they're informational — we override data sizes anyway (see Data synthesis).

## Our GraphGen extensions

GraphGen's stock output wasn't enough to build a real schema, so we extended it
(the extended source is `graphgen/graphgen.cpp` in this folder) to additionally emit, in JSON:

- **`attribute_domains`** per relation — the list of domain sizes, which double
  as the attribute identities.
- **Per-edge attribute info** — for each join, which attribute *index* on each
  side participates (`r<X>_attr_idx`), its domain (`r<X>_attr_domain`), the
  `join_domain`, the `type` (`pkfk`/`fkfk`), the `fk_table`/`pk_table`, and the
  Zipf `discarded` count.
- **`tree_root`** and **`scale_factor`** — informational.

The two that matter for building runnable SQL are `attribute_domains` (to
create columns) and the per-edge `*_attr_idx` (to know *exactly* which columns
each join compares).

### Attribute naming by domain — and the duplicate problem

GraphGen identifies each attribute by its domain size, so we name columns
`a<domain>`. A relation with `attribute_domains: [261, 18]` becomes a table with
columns `a261` and `a18`.

The catch: a relation can have **two attributes with the same domain size**,
which would collide into duplicate column names. We handle this two ways:

1. Duplicate domains get an index suffix: `[96, 96]` → `a96_0`, `a96_1`.
2. The JSON emits per-side attribute **indices** (`r<X>_attr_idx`), so the SQL
   translator selects the exact column *by position*, not by name — which is
   unambiguous even when domains repeat.

### Join-type simplification: everything is FK/FK

GraphGen labels joins `pkfk` or `fkfk`, but the way it assigns keys doesn't line
up into a consistent PK/FK schema (the directions don't compose into valid
foreign keys across the tree). Rather than reconstruct a sound key structure, we
**treat every join as FK/FK**: a plain equality between the two named columns.
The translator ignores the `type` field entirely and just builds
`<a>.<col_a> = <b>.<col_b>` from the attribute indices. This is simpler and is
still a valid, meaningful join for a planning benchmark.

## Data synthesis (`setup.sql`)

`json_to_sql.py` writes a `setup.sql` that creates every table and fills it with
synthetic data. Two deliberate choices:

**Every table has exactly 1,000 rows**, ignoring GraphGen's cardinality
estimate. Why a fixed small size:

- GraphGen's cardinalities are huge and random (millions+); materializing them
  would make the benchmark I/O-bound and slow, and we care about *planning*
  time, not execution.
- Tables that are *too small* get flattened / optimized away by DuckDB, which
  would distort the plan.
- 1,000 rows is the sweet spot: large enough to survive the optimizer, small
  enough to keep execution cheap.

**Each column is uniform random integers in `[1, d]`**, where `d` is the
attribute's domain size (= its name). The generated SQL per column is:

```sql
(1 + (random() * (d - 1))::BIGINT)::INTEGER AS a<d>
```

A fixed `SELECT setseed(0.42);` at the top of every `setup.sql` makes data
generation **reproducible** across runs.

Intuition for join density: if two columns over the same domain `d` each hold
~uniform values in `[1, d]`, an equi-join of two 1,000-row columns yields
roughly `1000² / d` matches — a smaller domain means a denser join.

Worked example (from `fk-tree-0010-00.json`): relation `r2` has
`attribute_domains: [261, 18]`, so `setup.sql` creates `r2` with columns `a261`
(values in `[1,261]`) and `a18` (values in `[1,18]`), 1,000 rows.

## SQL translation (`query.sql`)

`json_to_sql.py` also writes the query itself: a single **`SELECT count(*)`**
that inner-joins all tables. `count(*)` measures join work without materializing
output, and there's **no `WHERE` clause** — it's a pure join benchmark (no
predicate filtering, nothing for predicate transfer to push from filters).

**Join order** is a BFS from the **highest-degree node** (the hub), expanding
outward to neighbors, with arbitrary tiebreakers for the start node and
neighbor order. This guarantees a syntactically valid order — every `JOIN`
references a table already introduced — and a reasonable connected scan of the
graph. DuckDB's optimizer is free to reorder the joins; we only need a valid,
sensible starting point.

Each `ON` condition's columns come straight from the edge's `*_attr_idx` fields,
so they line up exactly with the columns `setup.sql` created. Continuing the
example, the edge `["r4","r2"]` with `r4_attr_idx: 0`, `r2_attr_idx: 1` (and
`r4` having domains `[20]`, `r2` having `[261, 18]`) becomes:

```sql
... JOIN r2 ON r4.a20 = r2.a18
```

— even though GraphGen labeled it `pkfk`, we emit it as a plain FK/FK equality.

## One-load database (sharing one DB across sizes)

Naively, every query needs its own database — and the largest ones are several
GB, so generating a fresh DB per size is enormously wasteful.

The key observation: with a **fixed seed**, GraphGen is deterministic, so the
tables and schemas it produces for a small query are "contained in" the schema
pool of the largest (n=5000) query for that seed. So we load **one** n=5000
database per seed and run *every* size for that seed against it.

The actual rewrite (`one_load/generate_one_load.py`) is by **column count**, not
a literal prefix: it groups the n=5000 tables into a pool keyed by number of
columns, then assigns each table of a smaller query to an n=5000 table with the
same column count, and rewrites the query's table/column references — by
position — onto the assigned tables. The result references real n=5000 columns
of matching arity, so the join *structure* (what the benchmark cares about) is
preserved while only one DB load is needed. This is what powers the per-seed
`setup_SS.sql` + `nXXXX_SS/query.sql` layout described in the README.

## What matters vs. what doesn't

Because the experiment measures **planning-time scaling**, the design optimizes
for structure and reproducibility, not data realism:

| Matters | Deliberately doesn't matter |
|---------|------------------------------|
| Tree shape (acyclic) and **number of tables** | GraphGen's cardinality/selectivity numbers (overridden by fixed 1,000-row tables) |
| Which attributes each edge joins on | PK/FK vs FK/FK distinction (collapsed to FK/FK) |
| Query being valid, executable, non-trivial | Exact data values (random; only the first 250 tables of a load are seeded, see README, *Seeds and reproducibility*) |
| Deterministic regeneration (fixed seeds) | Result of `count(*)` (never inspected) |

## JSON format reference

Each `generated_queries_json/fk-tree-XXXX-SS.json` (written by `graphgen/generate.sh`;
not stored in the repository) has:

- **`relations`**: `name`, `cardinality`, `attribute_domains` (list of domain
  sizes → the columns).
- **`joins`**: `relations` (the two endpoints), `type` (`pkfk`/`fkfk`, ignored
  by translation), `fk_table`/`pk_table`, `join_domain`, `discarded`, and the
  per-side `r<X>_attr_idx` / `r<X>_attr_domain` used to pick join columns.
- **`sizes`**: per-edge cardinality estimates (informational).
- **`tree_root`**, **`scale_factor`**: informational.

Which script consumes what:

- `graphgen/` (extended GraphGen) → the JSON above (+ a `.dot` for visualizing
  the tree).
- `sql_synthesis/json_to_sql.py` → `setup.sql` (data) + `query.sql` (the join).
- `one_load/generate_one_load.py` → the shared per-seed `setup_SS.sql` and
  rewritten `nXXXX_SS/query.sql`.
