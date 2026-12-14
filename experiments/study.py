"""Differential and timing study of the native module. Run from the project root."""
import csv
import hashlib
import json
import math
import os
import random
import resource
import subprocess
import sys
import tempfile
from pathlib import Path
from time import perf_counter

import matplotlib.pyplot as plt
import networkx as nx
import numpy as np

from geo_router import RoadGraph

OUT = Path(os.environ.get("STUDY_RESULTS", "build/study"))
ALGORITHMS = ("dijkstra", "astar", "bidirectional")
LAYOUTS = ("list", "csr")
WEIGHTS = ("distance", "time")


def parse(path):
    graph = nx.MultiDiGraph()
    with path.open() as f:
        magic, version, n, m = f.readline().split()
        assert magic == "GEO1"
        for _ in range(int(n)):
            i, lat, lon = f.readline().split()
            graph.add_node(int(i), lat=float(lat), lon=float(lon))
        for _ in range(int(m)):
            eid, u, v, distance, duration = f.readline().split()
            graph.add_edge(int(u), int(v), key=int(eid), distance=float(distance), time=float(duration))
    assert len(graph) == int(n) and graph.number_of_edges() == int(m)
    graph.graph["version"] = version
    return graph


def expected(graph, a, b, weight):
    try:
        return nx.dijkstra_path_length(graph, a, b, weight)
    except nx.NetworkXNoPath:
        return None


def validate(graph, pair, route, weight, cost):
    if cost is None:
        assert route.status == "unreachable" and not route.node_ids and not route.edge_ids
        return
    ids, edges = route.node_ids, route.edge_ids
    assert route.status == "ok" and (ids[0], ids[-1]) == pair and len(ids) == len(edges) + 1
    data = [graph[u][v][key] for u, v, key in zip(ids, ids[1:], edges)]
    for attr, total in zip(WEIGHTS, (route.distance_m, route.static_duration_s)):
        assert math.isclose(total, math.fsum(e[attr] for e in data), abs_tol=1e-8, rel_tol=1e-10)
        if attr == weight:
            assert math.isclose(total, cost, abs_tol=1e-8, rel_tol=1e-10), (pair, weight, total, cost)


def differential():
    rng = random.Random(2701)
    checks = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.graph"
        for trial in range(12):
            ids = [2**54 + k for k in range(11)]
            with path.open("w") as f:
                print("GEO1", trial, len(ids), 32, file=f)
                for i in ids:
                    print(i, rng.uniform(40, 41), rng.uniform(-74, -73), file=f)
                for i in range(32):
                    a, b = rng.choices(ids[:-1], k=2)
                    print(i, a, b, rng.randrange(trial % 2, 25), rng.randrange(trial % 2, 12), file=f)
            ref = parse(path)
            for layout in LAYOUTS:
                native = RoadGraph.load(str(path), layout)
                copy = Path(tmp) / "roundtrip.graph"
                native.save(str(copy))
                assert nx.utils.graphs_equal(ref, parse(copy))
                for weight in WEIGHTS:
                    for a in ids:
                        for b in ids:
                            cost = expected(ref, a, b, weight)
                            for method in ALGORITHMS:
                                validate(ref, (a, b), native.route(a, b, method, weight), weight, cost)
                                checks += 1
    return checks


def save_rows(file, rows):
    with (OUT / file).open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def query_set(graph):
    rng = random.Random(2718)
    ids = sorted(graph)
    # Rank candidate pairs by geodesic proxy, not by observed algorithm latency.
    def span(pair):
        a, b = [graph.nodes[i] for i in pair]
        return math.hypot(a["lat"] - b["lat"], (a["lon"] - b["lon"]) * math.cos(math.radians(a["lat"])))
    candidates = sorted({tuple(rng.sample(ids, 2)) for _ in range(1800)}, key=span)
    step = len(candidates) // 3
    if step < 24:
        raise ValueError("study needs a road graph with at least 72 distinct ordered pairs")
    pairs = []
    for i, name in enumerate(["short", "medium", "long"]):
        group = rng.sample(candidates[i * step:(i + 1) * step], 24)
        pairs.extend((a, b, name) for a, b in group)
    # Include a guaranteed unreachable pair when the graph is not strongly connected.
    parts = nx.condensation(graph)
    if len(parts) > 1:
        sink = next(i for i in parts if parts.out_degree(i) == 0)
        other = next(i for i in parts if i != sink)
        pairs.append((min(parts.nodes[sink]["members"]), min(parts.nodes[other]["members"]), "unreachable"))
    rng.shuffle(pairs)
    save_rows("queries.csv", [dict(query_id=i, source_id=a, target_id=b, band=band)
                              for i, (a, b, band) in enumerate(pairs)])
    return [(a, b) for a, b, _ in pairs]


def benchmark(path, ref, pairs):
    truth = {w: [expected(ref, a, b, w) for a, b in pairs] for w in WEIGHTS}
    raw, summary, routes, loads, batches = [], [], [], [], []
    for layout in LAYOUTS:
        t0 = perf_counter()
        graph = RoadGraph.load(str(path), layout)
        loads.append(dict(layout=layout, load_s=perf_counter() - t0, storage_bytes=graph.storage_bytes,
                          heuristic_scale=graph.heuristic_scale))
        assert graph.version == ref.graph["version"]
        for weight in WEIGHTS:
            for method in ALGORITHMS:
                times, expansions = [], []
                # First call of the series and then the whole saved, warmed workload.
                for i in [-1, *range(len(pairs))]:
                    j = max(0, i)
                    a, b = pairs[j]
                    t0 = perf_counter()
                    result = graph.route(a, b, method, weight)
                    ms = (perf_counter() - t0) * 1000
                    validate(ref, (a, b), result, weight, truth[weight][j])
                    raw.append(dict(layout=layout, weight=weight, method=method, query_id=j,
                                    first_call=i < 0, ms=ms, expanded=result.expanded,
                                    reference_cost=truth[weight][j], status=result.status))
                    if i < 0:
                        cold = ms
                        continue
                    times.append(ms)
                    expansions.append(result.expanded)
                    if layout == "csr" and method == "bidirectional":
                        routes.append(dict(schema_version=1, query_id=j, graph_version=graph.version,
                                           source_id=a, target_id=b, weight_type=weight, algorithm=method,
                                           status=result.status, distance_m=result.distance_m if result.status == "ok" else None,
                                           static_duration_s=result.static_duration_s if result.status == "ok" else None,
                                           node_ids=result.node_ids, edge_ids=result.edge_ids))
                summary.append(dict(layout=layout, weight=weight, method=method, first_ms=cold,
                                    p50_ms=np.median(times), p95_ms=np.percentile(times, 95),
                                    p99_ms=np.percentile(times, 99), qps=1000 / np.mean(times),
                                    mean_expanded=np.mean(expansions)))
                for threads in [1, 2]:
                    t0 = perf_counter()
                    results = graph.batch(pairs, method, weight, threads)
                    elapsed = perf_counter() - t0
                    assert len(results) == len(pairs)
                    for pair, result, target in zip(pairs, results, truth[weight]):
                        validate(ref, pair, result, weight, target)
                    batches.append(dict(layout=layout, method=method, weight=weight, threads=threads,
                                        seconds=elapsed, qps=len(pairs) / elapsed))
    save_rows("latency.csv", raw)
    save_rows("summary.csv", summary)
    save_rows("graph.csv", loads)
    save_rows("batches.csv", batches)
    (OUT / "routes.jsonl").write_text("".join(json.dumps(x) + "\n" for x in routes))
    row = next(r for r in routes if r["status"] == "ok")
    command = ["build/route_cli", str(path), str(row["source_id"]), str(row["target_id"]),
               row["algorithm"], row["weight_type"]]
    feature = json.loads(subprocess.check_output(command))
    for key in ("node_ids", "edge_ids", "status", "graph_version"):
        assert feature["properties"][key] == row[key]
    for key in ("distance_m", "static_duration_s"):
        assert math.isclose(feature["properties"][key], row[key], rel_tol=1e-6)
    (OUT / "example.geojson").write_text(json.dumps(feature))
    return graph


def compare_taxi(graph, path):
    with path.open() as f:
        trips = list(csv.DictReader(f))
    assert len({r["trip_id"] for r in trips}) == len(trips) > 0
    assert all(r["schema_version"] == "1" and r["split"] == "test" for r in trips)
    pairs = [(int(r["source_id"]), int(r["target_id"])) for r in trips]
    shortest, fastest = [graph.batch(pairs, "bidirectional", w, 2) for w in WEIGHTS]
    rows = []
    for row, short, fast in zip(trips, shortest, fastest):
        assert short.status == fast.status
        if short.status != "ok":
            continue
        assert short.distance_m <= fast.distance_m + 1e-7 and fast.static_duration_s <= short.static_duration_s + 1e-7
        if not row["actual_duration_s"]:
            continue
        actual = float(row["actual_duration_s"])
        rows.append([abs(short.distance_m / 1000 - float(row["model_distance_km"])),
                     abs(short.static_duration_s - actual), abs(fast.static_duration_s - actual),
                     abs(float(row["predicted_duration_s"]) - actual)])
    assert rows and np.isfinite(rows).all()
    save_rows("eta_comparison.csv", [dict(sample=len(trips), matched=len(rows), **dict(zip(
        ["mean_zone_distance_gap_km", "shortest_mae_s", "static_fastest_mae_s", "model_mae_s"],
        np.mean(rows, axis=0))))])


def report(has_taxi):
    data = json.loads((OUT / "checks.json").read_text())
    with (OUT / "summary.csv").open() as f:
        rows = list(csv.DictReader(f))
    fig, axes = plt.subplots(1, 2, figsize=(10, 4), sharey=True, constrained_layout=True)
    for ax, weight in zip(axes, WEIGHTS):
        subset = [r for r in rows if r["weight"] == weight]
        y = np.arange(len(subset))
        ax.barh(y, [float(r["p95_ms"]) for r in subset], color="#C1DCD9", label="p95")
        ax.barh(y, [float(r["p50_ms"]) for r in subset], color="#087F75", label="p50")
        ax.set_yticks(y, [f'{r["layout"].upper()} / {r["method"]}' for r in subset])
        ax.set(title=f"Cost: {weight}", xlabel="Query latency (ms)")
        ax.spines[["top", "right"]].set_visible(False)
    axes[1].legend(frameon=False)
    fig.savefig(OUT / "latency.png", dpi=160)
    info = [f"# Directed routing / {data['version']}", "", "![Query latency](latency.png)", "",
            f"{data['nodes']:,} nodes, {data['edges']:,} directed edges. All {data['queries']} saved pairs per configuration matched NetworkX in both layouts, including both batch thread counts. {data['random_checks']:,} additional individual calls used small generated multigraphs. Cost tolerance: 1e-8 absolute plus 1e-10 relative; tied sequences may differ.", "",
            "The first call of each series is separate, not a machine cold boot. Warm latencies include Python invocation, native workspace allocation and reconstruction, not loading, Python path inspection or the oracle. p99 is descriptive for this small sample. One batch per thread count; virtual CPU load can dominate small differences.", "",
            "| Layout | Cost | Search | p50 ms | p95 ms | Mean expansions |",
            "|---|---|---|---:|---:|---:|"]
    info.extend(f"| {r['layout']} | {r['weight']} | {r['method']} | {float(r['p50_ms']):.3f} | {float(r['p95_ms']):.3f} | {float(r['mean_expanded']):.1f} |" for r in rows)
    if has_taxi:
        with (OUT / "eta_comparison.csv").open() as f:
            r = next(csv.DictReader(f))
        info += ["", f"January 2022 taxi test: {r['matched']}/{r['sample']} matched. MAE in seconds: shortest path at assumed speeds {float(r['shortest_mae_s']):.1f}, fastest static path {float(r['static_fastest_mae_s']):.1f}, whole-trip LightGBM {float(r['model_mae_s']):.1f}. The mean absolute gap between model and routed zone distances was {float(r['mean_zone_distance_gap_km']):.5f} km.",
                 "", "These are centroid-node routes, not observed GPS traces. The November 2026 archive is not a historical street reconstruction. Model features retain the original distance table. No turn rules, live traffic or learned edge costs."]
    info += ["", "Map data: [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), ODbL 1.0. The included derived road excerpt retains this license."]
    (OUT / "REPORT.md").write_text("\n".join(info) + "\n")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    path = Path(sys.argv[1])
    checks = differential()
    ref = parse(path)
    pairs = query_set(ref)
    native = benchmark(path, ref, pairs)
    if len(sys.argv) > 2:
        compare_taxi(native, Path(sys.argv[2]))
    if ref.graph["version"] == "9dab045245e2e59c":
        # Small Manhattan subgraph for an independent offline run, not the full benchmark.
        area = ref.subgraph([i for i, d in ref.nodes(data=True)
                             if 40.749 <= d["lat"] <= 40.764 and -73.995 <= d["lon"] <= -73.975])
        with (OUT / "midtown.graph").open("w") as f:
            print("GEO1", "midtown-9dab0452", len(area), area.number_of_edges(), file=f)
            for i, d in sorted(area.nodes(data=True)):
                print(i, d["lat"], d["lon"], file=f)
            for u, v, key, d in sorted(area.edges(keys=True, data=True)):
                print(key, u, v, d["distance"], d["time"], file=f)
    with path.open("rb") as f:
        sha = hashlib.file_digest(f, "sha256").hexdigest()
    (OUT / "checks.json").write_text(json.dumps(dict(
        graph_sha256=sha, version=native.version, nodes=len(ref), edges=ref.number_of_edges(),
        serialized_bytes=path.stat().st_size, queries=len(pairs), random_checks=checks,
        process_peak_rss_native_units=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss), indent=2))
    report(len(sys.argv) > 2)


if __name__ == "__main__":
    main()
