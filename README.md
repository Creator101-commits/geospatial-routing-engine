# Geospatial Routing Engine

Finds the shortest or fastest driving routes on a road map. Written in C++20 with Python bindings, a command-line tool, and a [live NYC route explorer](https://creator101-commits.github.io/geospatial-routing-engine/).

Supports Dijkstra, A*, bidirectional Dijkstra, and contraction hierarchies (a pre-built road index that makes repeated searches much faster).

![Routing speed and contraction hierarchy benchmarks](image.png)

## Benchmarks

Tested on the [NYC road network](results/index_summary.csv) (**55,378** intersections, **139,262** one-way road segments) across 73 routes on a Colab CPU. Times are medians and include building the full path.

| Route goal | A* search | Pre-built index (CH) | Index build time |
| :--- | ---: | ---: | ---: |
| Shortest distance | 1.760 ms | **0.891 ms** | 15.56 s |
| Fastest time | 2.509 ms | **0.646 ms** | 6.66 s |

- **When the index pays off:** Building the travel-time index takes 6.66 seconds up front, so it saves total time once you run about **1,768 or more searches**.
- **Correctness check:** Both indexes matched NetworkX on all 73 timed routes plus [256 extra NYC route pairs](results/index_heldout.csv).

## Run it

Requires CMake and a C++20 compiler with `std::jthread`. Try a route on the included Midtown Manhattan sample map:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
build/route_cli results/midtown.graph 42424789 42434434 ch time
```

For repeated searches without rebuilding the index each time, install the Python package with `python -m pip install .` and reuse `geo_router.Hierarchy`.

[Full report](results/REPORT.md) | [Offline map viewer](demo/index.html) | [Map preview](demo/desktop.jpg) | [Run manifest](results/run_manifest.json)

**Notes:** Map data (c) [OpenStreetMap contributors](https://www.openstreetmap.org/copyright) ([ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/)). Routes use fixed road speeds, not live traffic or GPS logs. Implementation and experiments were AI-assisted.
