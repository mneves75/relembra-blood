# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.086 | 0.088 | 0.097 | 0.117 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 3.6 | 3.93 | 4.5 | 4.82 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 13.91 | 14.81 | 15.76 | 23.6 |

Target warm `find` p95 <= 50 ms: **PASS** (0.097 ms).
