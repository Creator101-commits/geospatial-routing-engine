# Geospatial Routing Engine

> Directed shortest paths, contraction hierarchies and whole-trip ETA evaluation on the NYC road network

When is it worth building a routing index? On **55,378 nodes and 139,262 directed edges**, a travel-time index reduced median query latency from **2.509 ms to 0.646 ms** compared with A*. It took 6.66 seconds to build. At the observed mean saving per call, the estimated break-even point was about **1,768 queries**.

![NYC road queries: list and CSR latency by objective, then paired A* and contraction hierarchy distributions](image.png)

[Full report](results/REPORT.md) | [Run manifest](results/run_manifest.json) | [Test log](results/run.log) | [Data provenance](results/input_provenance.json)

## Verified results (Colab CPU)

### 1. Preprocessing versus search

[Five interleaved rounds](results/index_trials.csv) used the same 73 pairs per objective. Each row reports warm queries with path reconstruction. The two cost functions need separate indexes.

| Cost | A* p50 | Hierarchy p50 | Hierarchy p95 | Setup | Shortcuts | Estimated break-even |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| Distance | 1.760 ms | 0.891 ms | 1.414 ms | 15.56 s | 305,496 | 8,888 calls |
| Time | 2.509 ms | **0.646 ms** | 0.960 ms | 6.66 s | 253,735 | 1,768 calls |

Break-even uses setup time divided by the **mean** paired saving, excluding graph load. In the separate [layout comparison](results/summary.csv), CSR distance medians were 5.986 ms for Dijkstra, 1.798 ms for A* and 4.933 ms for bidirectional Dijkstra. List A* took 2.566 ms. [Estimated graph storage](results/graph.csv) was 16,698,384 bytes for CSR and 19,900,800 bytes for lists, excluding allocator and hash-map overhead.

### 2. Correctness and concurrency

- Dijkstra, A* and bidirectional Dijkstra matched NetworkX on 73 NYC pairs per configuration and passed [17,424 generated checks](results/checks.json).
- The hierarchy passed [8,112 all-pairs checks](results/index_checks.json) on directed multigraphs, including loops, parallel edges and zero costs. Two workers then queried [256 more pairs](results/index_heldout.csv), excluded from timing, for both costs. Paths and costs passed independent checks against NetworkX.
- Release, ASan/UBSan and TSan tests passed. Three TSan launches stopped at a shadow-memory mapping conflict before the test ran; the fourth passed. All attempts are recorded in the run log.

### 3. Routing time versus observed trip time

All [512 January 2022 taxi pairs](results/eta_comparison.csv) matched. Mean absolute error was **209.8 s** for the whole-trip LightGBM model, 366.3 s for the shortest route at assumed speeds and 404.7 s for the fastest static route. The model kept its original distance feature. Zone centroids are not GPS traces, and the archived road network is not a historical reconstruction.

[Open the offline viewer](demo/index.html) from a local checkout to compare eight trips. Switching the route objective leaves the model prediction fixed. [Desktop preview](demo/desktop.jpg) | [Phone preview](demo/mobile.jpg)

## Architecture

```text
GEO1 nodes and directed edges -> list or CSR + reverse arcs
    -> Dijkstra / geodesic A* / bidirectional Dijkstra
    -> cost-specific contraction -> upward searches -> shortcut unpacking
    -> original node and edge IDs -> GeoJSON CLI or Python
```

## Run It

Use a C++20 standard library with `std::jthread`. On macOS, use the recent Xcode toolchain from the `macos-26` runner rather than Xcode 16.4.

The native library uses C++20. The Python binding supports Python 3.10 and newer. Install pybind11 and build the native targets:

```sh
python -m pip install pybind11==2.13.6 numpy networkx matplotlib
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_PYTHON=ON \
  -Dpybind11_DIR="$(python -m pybind11 --cmakedir)"
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure --no-tests=error
cmake --install build --prefix "$PWD/prefix"
```

`python -m pip install .` builds and installs the Python wheel. A GEO1 graph is whitespace-separated:

```text
GEO1 <version> <node-count> <edge-count>
<uint64-node-id> <latitude> <longitude>
...
<uint64-edge-id> <from-id> <to-id> <distance-m> <static-duration-s>
...
```

Run a static travel-time route with the CLI:

```sh
build/route_cli results/midtown.graph 42424789 42434434 ch time
```

The CLI writes a GeoJSON Feature. Zero-hop and unreachable results have null geometry. Python can reuse a cost-specific hierarchy across queries:

```python
from geo_router import Hierarchy, RoadGraph

graph = RoadGraph.load("results/midtown.graph", layout="csr")
index = Hierarchy(graph, "time")
route = index.route(42424789, 42434434)
print(route.status, route.node_ids, route.edge_ids, route.static_duration_s)
batch = graph.batch([(42424789, 42434434), (42434434, 42424789)],
                    "dijkstra", "distance", 2)
```

`RoadGraph.route` also supports Dijkstra, geodesic A*, and bidirectional Dijkstra with distance or time weights. The hierarchy keeps directed active arcs, runs bounded witness searches, and unpacks shortcuts to original edge IDs. Rebuild indexes when weights or topology change. Batch thread counts are bounded to 1 through 32. The heuristic scale is the minimum edge-distance to geodesic ratio capped at one; time routing computes its own duration lower bound. Graph storage estimates exclude hash tables. Hierarchy storage estimates include an approximation for the index hash table but not temporary preprocessing memory or allocator metadata.

Run the offline study scripts from the project root:

```sh
PYTHONPATH=build python experiments/study.py results/midtown.graph
PYTHONPATH=build python experiments/hierarchy.py results/midtown.graph
```

The study scripts require Python 3.11 or newer, NumPy, NetworkX and Matplotlib. Outputs default to `build/study/`, and running against the 181-node included graph makes no NYC timing claim. Map data (c) [OpenStreetMap contributors](https://www.openstreetmap.org/copyright). The included `results/map_data.js` street geometry and `results/midtown.graph` are derivatives under [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/). GEO1 stores endpoints and costs, not curve geometry or turn rules. The algorithms exclude live traffic, time-dependent costs and navigation safety claims.

Implementation and experiments were AI-assisted.
