# Yannakakis executor at ~57 GiB working sets (server results)

Row-heavy runs of `compare/exec` on an x86 server, the measured companion to
`SERVER-NOTES.md`'s projections. Confirms the executor at working sets ~2× the
32 GB laptop and gives the first x86 `ns/value` numbers.

## Machine

- Intel Core i9-13900K, **clock-capped at 3.0 GHz** (`scaling_max_freq`;
  ~half the chip's normal boost), single NUMA node, 125 GB RAM.
- GCC 15.2.1, `-O3 -march=native -DNDEBUG`. Single-threaded, pinned
  (`taskset -c 0`). One trial per point, `EXEC_MEM_GIB=70`.

## Configuration

Row-heavy: table count fixed at O₃'s 1 s-plan cap on the laptop (Apple M-series; chain/star/clique 16.2M,
tree 4.4M); rows/table chosen to fill **57.4 GiB of values** per point.
Driver: `run_exec_server.sh` → `results_exec/exec_server_<shape>.csv`.

| shape  | n (tables) | rows/table |
|--------|-----------:|-----------:|
| chain  | 16,200,000 | 1900 |
| star   | 16,200,000 | 1900 |
| clique | 16,200,000 | 3800 |
| tree   | 4,400,000  | 7000 |

## Results

| shape  | values     | gen (s) | plan (s) | exec (s) | ns/value | count (mod 2^61−1) |
|--------|-----------:|--------:|---------:|---------:|---------:|-------------------:|
| chain  | 6.16e10 | 62.9 | 0.61 | 164.8 | **2.67** | 3102019996899730 |
| star   | 6.16e10 | 60.3 | 0.70 | 233.0 | **3.78** | 298527917730093729 |
| clique | 6.16e10 | 59.1 | 0.52 | 461.9 | **7.50** | 1629490281468039868 |
| tree   | 6.16e10 | 59.9 | 1.51 | 171.4 | **2.78** | 1165206377070436669 |

~21.5 min wall for all four (sequential; each point ~57 GiB, two won't coexist
in 116 GB usable). Datagen is flat at ~1.0 ns/value; plan is negligible.

## x86 (3.0 GHz) vs. M-series `ns/value`

| shape  | M-series | this box | factor |
|--------|---------:|---------:|-------:|
| chain  | 1.0  | 2.67 | 2.67× |
| star   | 1.65 | 3.78 | 2.29× |
| clique | 3.4  | 7.50 | 2.21× |
| tree   | 2.7  | 2.78 | **1.03×** |

- Chain/star/clique land at **~2.2–2.7×**, near the top of the SERVER-NOTES
  "~1.5–2×" projection — consistent with the 3.0 GHz cap plus single-core
  memory-bandwidth limits on 57 GiB streams. Lifting the clock cap should
  roughly halve exec time.
- **Tree shows ~1.0× — no clock slowdown.** At rows=100 the tree cost is
  dominated by parent/child cache misses (`ns/value` creeps to ~2.7); at
  rows=7000 that per-table structure amortizes over huge tables, so execution
  sits at its structural floor rather than scaling with clock speed. Row-heavy
  tree execution is memory-structure-bound, not clock-bound.
- Execution stayed near-linear across the sweep: ~130–370M values/s
  single-threaded at these sizes.

## Caveats

- **Counts are not cross-platform reproducible** (and need not be):
  `Random::nextRange` (`adaptivelindp/src/Random.hpp`) uses `std::uniform_int_distribution`,
  which is implementation-defined — libstdc++ (here) and libc++ (the
  laptop runs) draw different 0–3 random rows/table, yielding a *different but
  equally valid* database and count. The value fill uses portable raw `next()`,
  so `ns/value` is unaffected. Correctness is established by `exec verify`
  (128 OK, incl. the platform-independent two-tree cross-check), not by
  matching committed counts.
