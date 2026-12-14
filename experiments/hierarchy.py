"""Certify shortcut unpacking before measuring the two frozen NYC indexes."""
import csv
import json
import math
import random
import subprocess
import sys
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from time import perf_counter

import matplotlib.pyplot as plt
import numpy as np

from geo_router import Hierarchy, RoadGraph
from study import OUT, WEIGHTS, expected, parse, save_rows, validate


def records(filename):
    with Path(filename).open() as f:
        return list(csv.DictReader(f))


def adversarial():
    """All pairs and both costs on directed graphs with deliberately unrelated edge weights."""
    rng = random.Random(2801)
    checked = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "directed.graph"
        for case in range(24):
            ids = [2**60 + i for i in range(13)]
            arcs = [(ids[i], ids[i + 1]) for i in range(10)]
            arcs += [tuple(rng.choices(ids[:-1], k=2)) for _ in range(24 + case)]
            arcs += [(ids[0], ids[1]), (ids[2], ids[2])]
            with path.open("w") as f:
                print("GEO1", case, len(ids), len(arcs), file=f)
                for i in ids:
                    print(i, 40, -74, file=f)
                for eid, (a, b) in enumerate(arcs):
                    print(eid, a, b, rng.randint(0, 25), rng.randint(0, 13), file=f)
            graph = parse(path)
            for weight in WEIGHTS:
                # The index must own its state after this temporary graph dies.
                index = Hierarchy(RoadGraph.load(str(path), ("list", "csr")[case % 2]), weight)
                for a in ids:
                    for b in ids:
                        validate(graph, (a, b), index.route(a, b), weight, expected(graph, a, b, weight))
                        checked += 1
    return checked


def render_map(graph, indexes, eta, lookup):
    """Show actual centroid routes for a few zone pairs, never individual trip observations."""
    names = {int(r["LocationID"]): r["Zone"] for r in records(lookup)}
    trips = records(eta)
    keys = [(int(r["origin_zone"]), int(r["destination_zone"])) for r in trips]
    chosen = []
    bounds = []

    def point(i):
        return [round(graph.nodes[i]["lon"], 6), round(graph.nodes[i]["lat"], 6)]

    for (origin, destination), frequency in Counter(keys).most_common():
        if frequency < 2:
            break
        sample = [r for k, r in zip(keys, trips) if k == (origin, destination)]
        pair = tuple(int(sample[0][k]) for k in ("source_id", "target_id"))
        paths = {w: index.route(*pair) for w, index in indexes.items()}
        if any(p.status != "ok" for p in paths.values()) or paths["distance"].distance_m < 800:
            continue
        item = {"label": f"{names[origin]} to {names[destination]}"}
        xy = []
        for w, result in paths.items():
            coords = [point(i) for i in result.node_ids]
            xy.extend(coords)
            item[w] = dict(coordinates=coords, distance_m=result.distance_m,
                           static_duration_s=result.static_duration_s)
        # Preserve a coherent interval: show the prediction at the median ranked departure.
        row = sorted(sample, key=lambda r: float(r["predicted_duration_s"]))[len(sample) // 2]
        item.update(eta_s=float(row["predicted_duration_s"]), lower_s=float(row["lower_s"]),
                    upper_s=float(row["upper_s"]))
        lo, hi = np.min(xy, axis=0), np.max(xy, axis=0)
        if np.max(hi - lo) > .105:
            continue
        bounds.append((lo - .008, hi + .008))
        chosen.append(item)
        if len(chosen) == 8:
            break
    assert len(chosen) >= 2
    chosen.sort(key=lambda t: t["distance"]["distance_m"] - t["time"]["distance_m"])
    eligible = {i for i, d in graph.nodes(data=True)
                if any(lo[0] <= d["lon"] <= hi[0] and lo[1] <= d["lat"] <= hi[1] for lo, hi in bounds)}
    edges = {tuple(sorted((a, b))) for a, b in graph.edges() if a in eligible and b in eligible and a != b}
    roads = [[point(a), point(b)] for a, b in sorted(edges)]
    data = dict(version=graph.graph["version"], attribution="OpenStreetMap contributors, ODbL 1.0",
                roads=roads, trips=chosen)
    (OUT / "map_data.js").write_text("window.ROUTE_DATA=" + json.dumps(data, separators=(",", ":")) + ";\n")


def check_concurrent(graph, indexes, timed_pairs):
    """Out-of-sample correctness only: two threads share one immutable index per cost."""
    rng = random.Random(88421)
    nodes = sorted(graph)
    forbidden = set(timed_pairs)
    pairs = []
    target = min(256, len(nodes) * (len(nodes) - 1) - len(forbidden))
    while len(pairs) < target:
        pair = tuple(rng.sample(nodes, 2))
        if pair not in forbidden:
            pairs.append(pair)
            forbidden.add(pair)
    tasks = [(w, pair) for pair in pairs for w in WEIGHTS]
    rng.shuffle(tasks)

    def search(task):
        w, pair = task
        return indexes[w].route(*pair)

    with ThreadPoolExecutor(max_workers=2) as pool:
        routed = list(pool.map(search, tasks))
    checks = []
    for (w, pair), route in zip(tasks, routed):
        cost = expected(graph, *pair, w)
        validate(graph, pair, route, w, cost)
        checks.append(dict(source=pair[0], target=pair[1], weight=w, status=route.status,
                           reference=cost, distance_m=route.distance_m, static_duration_s=route.static_duration_s,
                           edge_count=len(route.edge_ids)))
    assert checks and len({(c["source"], c["target"], c["weight"]) for c in checks}) == len(tasks)
    save_rows("index_heldout.csv", checks)
    return len(pairs)


def run(path, eta=None, lookup=None):
    count = adversarial()
    graph = parse(Path(path))
    native = RoadGraph.load(str(path))
    cases = [(int(r["source_id"]), int(r["target_id"])) for r in records(OUT / "queries.csv")]
    truth = {(r["weight"], int(r["query_id"])): r["reference_cost"]
             for r in records(OUT / "latency.csv") if r["method"] == "dijkstra"
             and r["layout"] == "csr" and r["first_call"] == "False"}
    assert len(truth) == len(cases) * 2
    indexes, summary, raw = {}, [], []
    for w in WEIGHTS:
        start = perf_counter()
        index = Hierarchy(native, w)
        prep = perf_counter() - start
        indexes[w] = index
        assert index.shortcut_count > 0
        for i, pair in enumerate(cases):
            result = index.route(*pair)
            value = truth[w, i]
            validate(graph, pair, result, w, float(value) if value else None)
        if eta:
            for row in records(eta):
                pair = (int(row["source_id"]), int(row["target_id"]))
                baseline = native.route(*pair, "bidirectional", w)
                cost = baseline.distance_m if w == "distance" else baseline.static_duration_s
                validate(graph, pair, index.route(*pair), w, cost if baseline.status == "ok" else None)
        # Interleave methods and shuffle the paired workload to reduce time-order confounding.
        rng = random.Random(2718)
        for rep in range(5):
            order = list(range(len(cases)))
            rng.shuffle(order)
            for i in order:
                methods = ["astar", "ch"]
                rng.shuffle(methods)
                for name in methods:
                    a, b = cases[i]
                    start = perf_counter()
                    route = index.route(a, b) if name == "ch" else native.route(a, b, "astar", w)
                    ms = 1000 * (perf_counter() - start)
                    value = truth[w, i]
                    validate(graph, (a, b), route, w, float(value) if value else None)
                    raw.append(dict(weight=w, method=name, query=i, rep=rep, ms=ms, expanded=route.expanded))
        for name in ["astar", "ch"]:
            rows = [r for r in raw if r["weight"] == w and r["method"] == name]
            times = [r["ms"] for r in rows]
            summary.append(dict(weight=w, method=name, checks=len(rows), p50_ms=np.median(times),
                                p95_ms=np.percentile(times, 95), p99_ms=np.percentile(times, 99),
                                mean_ms=np.mean(times), mean_expanded=np.mean([r["expanded"] for r in rows]),
                                setup_s=prep if name == "ch" else 0, index_bytes=index.storage_bytes if name == "ch" else 0,
                                shortcuts=index.shortcut_count if name == "ch" else 0))
    save_rows("index_trials.csv", raw)
    save_rows("index_summary.csv", summary)
    heldout = check_concurrent(graph, indexes, cases)
    (OUT / "index_checks.json").write_text(json.dumps({
        "generated_pair_weights": count, "saved_pairs_per_weight": len(cases),
        "concurrent_pairs_per_weight": heldout,
        "taxi_pairs_per_weight": len(records(eta)) if eta else 0,
        "graph_version": native.version, "costs": WEIGHTS, "rounds": 5,
    }, indent=2))
    if eta and lookup:
        render_map(graph, indexes, eta, lookup)
    midtown = OUT / "midtown.graph"
    if midtown.exists():
        tiny = RoadGraph.load(str(midtown))
        with midtown.open() as f:
            nodes = int(f.readline().split()[2])
            for _ in range(nodes):
                next(f)
            _, a, b, *_ = next(f).split()
        result = Hierarchy(tiny, "distance").route(int(a), int(b))
        props = json.loads(subprocess.check_output(["build/route_cli", str(midtown), a, b, "ch", "distance"]))["properties"]
        assert props["edge_ids"] == result.edge_ids and props["node_ids"] == result.node_ids
    fig, axes = plt.subplots(1, 2, figsize=(10, 4), constrained_layout=True)
    for ax, w in zip(axes, WEIGHTS):
        for name, color in [("astar", "#BC502E"), ("ch", "#087F75")]:
            values = sorted(r["ms"] for r in raw if r["method"] == name and r["weight"] == w)
            ax.step(values, np.arange(1, len(values) + 1) / len(values), label=name, color=color)
        ax.set(xscale="log", xlabel="Warm call (ms)", ylabel="Fraction completed", title=w.capitalize())
        ax.spines[["top", "right"]].set_visible(False)
        ax.legend(frameon=False)
    fig.savefig(OUT / "hierarchy.png", dpi=155)
    lines = ["", "## Directed contraction hierarchies", "", "![Query distributions](hierarchy.png)", "",
             f"{count:,} generated all-pairs checks passed before indexing this graph. "
             "Two independent indexes use the same original edge IDs. A capped witness search may add extra shortcuts; it never licenses omission of a needed one. Every queried path was unpacked and checked. Five shuffled, interleaved rounds per objective use the same saved queries. The earlier three-way table is a separate timing series.", ""]
    lines += [f"After timing, two workers concurrently queried the same immutable indexes on {heldout} "
              "additional directed pairs excluded from the timed set. Both costs and all unpacked paths "
              "passed independent NetworkX checks. See [held-out queries](index_heldout.csv).", ""]
    for baseline, indexed in zip(summary[::2], summary[1::2]):
        saving = baseline["mean_ms"] - indexed["mean_ms"]
        crossover = (f"Estimated amortization at {math.ceil(1000 * indexed['setup_s'] / saving):,} calls"
                     if saving > 0 else "No measured amortization")
        lines.append(f"- {indexed['weight']}: {indexed['shortcuts']:,} shortcuts, {indexed['setup_s']:.2f} s setup. "
                     f"Median {indexed['p50_ms']:.3f} ms vs A* {baseline['p50_ms']:.3f} ms. {crossover} "
                     "at the observed mean latency difference, excluding base graph loading.")
    if eta and lookup:
        lines += ["", f"Both indexes also matched bidirectional search on {len(records(eta))} taxi pairs. "
                  "The offline viewer shows recurring zone pairs, with the median-ranked prediction and its interval. "
                  "Its streets are endpoint chords, not actual traces. The prediction uses the original model, not shortcut weights."]
    with (OUT / "REPORT.md").open("a") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    run(*sys.argv[1:])
