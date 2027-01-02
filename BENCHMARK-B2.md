# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.079 | 0.081 | 0.089 | 0.123 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 3.39 | 3.56 | 3.96 | 4.1 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 11.83 | 12.69 | 14.5 | 14.57 |

Target warm `find` p95 <= 50 ms: **PASS** (0.089 ms).
