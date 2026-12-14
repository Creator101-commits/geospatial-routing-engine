# Directed routing / 9dab045245e2e59c

![Query latency](latency.png)

55,378 nodes, 139,262 directed edges. All 73 saved pairs per configuration matched NetworkX in both layouts, including both batch thread counts. 17,424 additional individual calls used small generated multigraphs. Cost tolerance: 1e-8 absolute plus 1e-10 relative; tied sequences may differ.

The first call of each series is separate, not a machine cold boot. Warm latencies include Python invocation, native workspace allocation and reconstruction, not loading, Python path inspection or the oracle. p99 is descriptive for this small sample. One batch per thread count; virtual CPU load can dominate small differences.

| Layout | Cost | Search | p50 ms | p95 ms | Mean expansions |
|---|---|---|---:|---:|---:|
| list | distance | dijkstra | 7.803 | 16.663 | 28425.6 |
| list | distance | astar | 2.566 | 10.675 | 6657.8 |
| list | distance | bidirectional | 7.659 | 18.963 | 21288.4 |
| list | time | dijkstra | 6.777 | 14.662 | 27545.6 |
| list | time | astar | 2.590 | 12.297 | 12729.8 |
| list | time | bidirectional | 4.125 | 12.973 | 16678.1 |
| csr | distance | dijkstra | 5.986 | 10.970 | 28425.6 |
| csr | distance | astar | 1.798 | 7.080 | 6657.8 |
| csr | distance | bidirectional | 4.933 | 11.186 | 21288.4 |
| csr | time | dijkstra | 5.866 | 11.567 | 27545.6 |
| csr | time | astar | 2.751 | 11.082 | 12729.8 |
| csr | time | bidirectional | 3.678 | 11.706 | 16678.1 |

January 2022 taxi test: 512/512 matched. MAE in seconds: shortest path at assumed speeds 366.3, fastest static path 404.7, whole-trip LightGBM 209.8. The mean absolute gap between model and routed zone distances was 0.00000 km.

These are centroid-node routes, not observed GPS traces. The November 2026 archive is not a historical street reconstruction. Model features retain the original distance table. No turn rules, live traffic or learned edge costs.

Map data: [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), ODbL 1.0. The included derived road excerpt retains this license.

## Directed contraction hierarchies

![Query distributions](hierarchy.png)

8,112 generated all-pairs checks passed before indexing this graph. Two independent indexes use the same original edge IDs. A capped witness search may add extra shortcuts; it never licenses omission of a needed one. Every queried path was unpacked and checked. Five shuffled, interleaved rounds per objective use the same saved queries. The earlier three-way table is a separate timing series.

After timing, two workers concurrently queried the same immutable indexes on 256 additional directed pairs excluded from the timed set. Both costs and all unpacked paths passed independent NetworkX checks. See [held-out queries](index_heldout.csv).

- distance: 305,496 shortcuts, 15.56 s setup. Median 0.891 ms vs A* 1.760 ms. Estimated amortization at 8,888 calls at the observed mean latency difference, excluding base graph loading.
- time: 253,735 shortcuts, 6.66 s setup. Median 0.646 ms vs A* 2.509 ms. Estimated amortization at 1,768 calls at the observed mean latency difference, excluding base graph loading.

Both indexes also matched bidirectional search on 512 taxi pairs. The offline viewer shows recurring zone pairs, with the median-ranked prediction and its interval. Its streets are endpoint chords, not actual traces. The prediction uses the original model, not shortcut weights.
