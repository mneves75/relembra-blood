# Phase B2 Posting-List Benchmark (20,000-memory Schema 6 DB)

| Mode | Runtime | Runs | Min (ms) | Median (ms) | p95 (ms) | Max (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Warm `find harbor` | `relembra-blood` (posting index) | 100 | 0.15 | 0.163 | 0.257 | 0.277 |
| Cold `find harbor` | `relembra-blood` (release) | 25 | 5.73 | 6.7 | 8.21 | 8.46 |
| Cold `find harbor` | `relembra` (Bun AOT) | 25 | 21.67 | 23.47 | 24.92 | 24.97 |

Target warm `find` p95 <= 50 ms: **PASS** (0.257 ms).
