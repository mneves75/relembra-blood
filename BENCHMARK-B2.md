# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.079 | 0.102 | 0.187 | 0.252 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 4.19 | 5 | 5.66 | 5.68 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 14.7 | 16.83 | 19.9 | 20.21 |

Target warm `find` p95 <= 50 ms: **PASS** (0.187 ms).
