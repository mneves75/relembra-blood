# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.155 | 0.183 | 0.335 | 0.539 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 7.64 | 8.69 | 9.55 | 9.56 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 24.99 | 27.08 | 31.28 | 31.43 |

Target warm `find` p95 <= 50 ms: **PASS** (0.335 ms).
