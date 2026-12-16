# Scaling semi-join planning to millions of relations (§8.3)

This directory backs **§8.3** (*Planning Millions of Relations in 1 Second*) of
*Optimal Optimization of Optimal Joins*. It pairs a **stand-alone C++ implementation
of O₃** — the linear-time optimal join-tree construction, Algorithm 1 of the paper —
with the **Adaptive LinDP** (ALinDP) join-order optimizer of Birler et al., and
measures how large a query each can optimize within a one-second budget.

Given a join query's *hypergraph* (one hyperedge per relation, one vertex per join
attribute) plus the relation sizes, O₃ produces a join tree for Yannakakis-style
semi-join processing (the paper's *size-first tree*) in time **linear** in the
hypergraph: an LSD radix sort of the relations by size followed by Tarjan &
Yannakakis' maximum cardinality search, whose parent map *is* the join tree (a
validator checks the join-tree property on all acyclic inputs). It is the same
algorithm that [`../esp/`](../esp/) builds into DuckDB, where ESP additionally applies
Deepen and Leaf-Prune (Algorithms 2–3) and the refinements for null-protected joins.
Because the stand-alone version carries no query engine, it scales to **millions of
relations**:

| Shape  | O₃     | ALinDP | Speedup |
|--------|-------:|-------:|--------:|
| Chain  | 10.1 M | 13 K   | 777×    |
| Clique | 8.0 M  | 8 K    | 1000×   |
| Star   | 8.0 M  | 3.9 M  | 2×      |
| Tree   | 2.8 M  | 1.4 M  | 2×      |

*Largest query optimized within one second (the table of §8.3).* The raw
measurements are in [`compare/results/`](compare/results/); the methodology (the
Fig. 15 setup of the Adaptive LinDP paper), the laptop numbers, and the
plan-execution experiment are described in [`compare/README.md`](compare/README.md).

## Layout

| Path | Contents |
|------|----------|
| [`compare/o3.hpp`](compare/o3.hpp) | Stand-alone O₃, the hypergraph encodings, the join-tree validator, the query generators. |
| [`compare/bench.cpp`](compare/bench.cpp) | Benchmark driver: O₃ and wrappers around the Adaptive LinDP optimizers. |
| [`compare/exec.cpp`](compare/exec.cpp) | Yannakakis `COUNT(*)` executor for the join trees O₃ produces. |
| `compare/run_*.sh`, `compare/plot*.py` | Drivers for the full suite and the plotting scripts. |
| `compare/results/`, `compare/results_exec/` | Raw measurements. |
| [`setup.sh`](setup.sh) | Fetches Adaptive LinDP at a pinned commit into `./adaptivelindp/`, applies the patch below, and (with `--build`) compiles `compare/bench` and `compare/exec`. |
| [`adaptivelindp_portability.patch`](adaptivelindp_portability.patch) | Two one-line portability fixes to Adaptive LinDP (`unsigned __int128`, a missing `<algorithm>` include) so that it also builds with Apple clang. |

## Quick start

Requires `git` and a C++ compiler that accepts `-std=c++2c` (GCC 14 or a recent
clang).

```bash
./setup.sh --build                       # fetch the baseline, build compare/bench and compare/exec

compare/bench o3-verify chain            # join-tree validity of O₃'s output (also: clique, star, tree)
compare/exec verify                      # executor correctness: brute-force and two-tree checks
compare/bench o3 chain 1000000           # time O₃ on a 1M-relation chain (algo,type,n,m,trial,time)

compare/run_all.sh && compare/run_dp.sh  # the full suite -> compare/results/*.csv (resumable)
python3 compare/plot.py                  # -> compare/fig15_comparison.pdf + summary table
python3 compare/plot_time.py             # -> compare/fig15b_planning_time.pdf (the figure of §8.3)
```

`run_all.sh` / `run_dp.sh` skip a series whose `<csv>.done` marker exists; delete the
marker (and the CSV) to re-measure it. The plotting scripts need `matplotlib`.

## Third-party code

The baseline is **Adaptive LinDP**: Altan Birler, Mihail Stoian, and Thomas Neumann,
*Optimizing Linearized Join Enumeration by Adapting to the Query Structure*, BTW 2025;
<https://github.com/umbra-db/adaptivelindp-btw2025>, commit
`5172cf8920cfa790145d28141324592f81cd9af7`, licensed under **AGPL-3.0**. Its sources
are **not redistributed** in this folder: `setup.sh` fetches them at that commit, and
they stay under their own license in `./adaptivelindp/` (git-ignored).
`compare/bench.cpp` and `compare/o3.hpp` reuse its query generators and timing
harness so that both sides run under the same conditions.
