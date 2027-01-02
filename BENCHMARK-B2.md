# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.075 | 0.077 | 0.08 | 0.081 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 2.92 | 3.37 | 4.31 | 4.32 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 11.39 | 12.34 | 13.39 | 13.49 |

Target warm `find` p95 <= 50 ms: **PASS** (0.08 ms).
