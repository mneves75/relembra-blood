# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 1.155 | 1.292 | 1.857 | 4.65 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 8.2 | 10.01 | 23.06 | 24.89 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 25.11 | 30.31 | 79.75 | 106.87 |

Target warm `find` p95 <= 50 ms: **PASS** (1.857 ms).
