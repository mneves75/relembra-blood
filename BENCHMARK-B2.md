# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.079 | 0.084 | 0.089 | 0.094 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 2.99 | 3.37 | 3.88 | 4.21 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 11.86 | 13.45 | 14.71 | 15.16 |

Target warm `find` p95 <= 50 ms: **PASS** (0.089 ms).
