# Geospatial Routing Engine

A C++20 library with Python bindings and a GeoJSON CLI. It finds shortest and fastest routes on directed graphs using Dijkstra, A*, bidirectional Dijkstra and contraction hierarchies.

## Benchmarks

[NYC road network](results/index_summary.csv): 55,378 nodes, 139,262 directed edges and 73 query pairs over five interleaved rounds on a Colab CPU. Times are medians including path reconstruction.

| Objective | A* | Hierarchy | Index build |
| :--- | ---: | ---: | ---: |
| Distance | 1.760 ms | **0.891 ms** | 15.56 s |
| Travel time | 2.509 ms | **0.646 ms** | 6.66 s |

Each objective needs its own index. At the measured mean savings, the travel-time index pays for itself after about **1,768 queries**. Both indexes matched NetworkX on [256 additional pairs](results/index_heldout.csv) excluded from timing.

<details>
<summary>View latency distributions and graph layout comparisons</summary>

![List and CSR query latency, then A* and contraction hierarchy distributions](image.png)

</details>

## Quick start

Build with CMake and a C++20 standard library that supports `std::jthread`. Try the included Midtown graph:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
build/route_cli results/midtown.graph 42424789 42434434 ch time
```

The CLI rebuilds the index on each call. For repeated queries, install with `python -m pip install .` and reuse `geo_router.Hierarchy`.

[Full report](results/REPORT.md) | [Offline viewer](demo/index.html) | [Map preview](demo/desktop.jpg) | [Run manifest](results/run_manifest.json)

Map data (c) [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/). Routes use static costs, not live traffic or GPS traces.

Implementation and experiments were AI-assisted.
