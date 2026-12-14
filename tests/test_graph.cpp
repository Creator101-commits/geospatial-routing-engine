#include "geo_router/graph.hpp"
#include "geo_router/hierarchy.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

void close_to(double actual, double expected, double tolerance = 1e-10) {
  if (std::abs(actual - expected) > tolerance) {
    throw std::runtime_error("numeric result differs from expected value");
  }
}

std::filesystem::path temporary_path(const std::string& suffix) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("geo_router_" + std::to_string(stamp) + suffix);
}

void write_text(const std::filesystem::path& path, const std::string& text) {
  std::ofstream output(path);
  output << text;
  if (!output) throw std::runtime_error("failed to write fixture");
}

template <typename Function>
void expect_error(Function&& function) {
  bool threw = false;
  try {
    function();
  } catch (const std::exception&) {
    threw = true;
  }
  check(threw, "expected an exception");
}

const std::string fixture =
    "GEO1 test-v1 4 9\n"
    "0 0 0\n"
    "1 0 0.01\n"
    "2 0 0.02\n"
    "3 1 1\n"
    "10 0 1 1 1\n"
    "11 1 2 1 1\n"
    "12 0 2 10 0.5\n"
    "13 0 1 5 5\n"
    "14 0 0 0 0\n"
    "15 3 3 1 1\n"
    "16 3 2 1 1\n"
    "17 0 0 0 0\n"
    "18 3 2 0 0\n";

const std::string hierarchy_fixture =
    "GEO1 hierarchy-v1 11 11\n"
    "1 0 0\n"
    "2 0 0.01\n"
    "3 0 0.02\n"
    "4 0 0.03\n"
    "5 0 0.04\n"
    "6 0 0.05\n"
    "7 0 0.06\n"
    "8 0 0.07\n"
    "9 0 0.08\n"
    "10 0 0.09\n"
    "11 0 0.10\n"
    "0 1 2 1 10\n"
    "102 2 3 1 10\n"
    "103 1 3 5 1\n"
    "104 4 1 2 2\n"
    "105 5 1 2 2\n"
    "106 1 6 2 2\n"
    "107 1 7 2 2\n"
    "108 8 3 2 2\n"
    "109 9 3 2 2\n"
    "110 3 10 2 2\n"
    "111 3 11 2 2\n";

void run() {
  const auto source_path = temporary_path(".graph");
  const auto saved_path = temporary_path("_saved.graph");
  write_text(source_path, fixture);
  const auto graph = geo_router::RoadGraph::load(source_path.string());
  check(graph.version() == "test-v1", "graph version should be retained");
  check(graph.storage_bytes() > 0, "storage estimate should be nonzero");
  check(graph.heuristic_scale() >= 0 && graph.heuristic_scale() <= 1,
        "heuristic scale must be capped");

  for (const std::string algorithm : {"dijkstra", "astar", "bidirectional"}) {
    const auto route = graph.route(0, 2, algorithm, "distance");
    check(route.status == "ok", "connected route should succeed");
    check(route.node_ids == std::vector<std::uint64_t>({0, 1, 2}),
          "route should avoid the costly direct connection");
    check(route.edge_ids == std::vector<std::uint64_t>({10, 11}),
          "route should preserve edge identifiers");
    close_to(route.distance_m, 2);
    close_to(route.static_duration_s, 2);
    const auto same = graph.route(1, 1, algorithm, "time");
    check(same.status == "ok" &&
              same.node_ids == std::vector<std::uint64_t>({1}) &&
              same.edge_ids.empty(),
          "zero-hop route should be represented");
    const auto unreachable = graph.route(2, 3, algorithm, "distance");
    check(unreachable.status == "unreachable" &&
              unreachable.node_ids.empty(),
          "one-way disconnected path should be unreachable");
  }
  for (const std::string algorithm : {"dijkstra", "astar", "bidirectional"}) {
    const auto fastest = graph.route(0, 2, algorithm, "time");
    check(fastest.edge_ids == std::vector<std::uint64_t>({12}),
          "time routing should use the lower-duration direct edge");
    close_to(fastest.static_duration_s, 0.5);
  }

  const auto zero = graph.route(3, 2, "dijkstra", "distance");
  check(zero.edge_ids == std::vector<std::uint64_t>({18}) &&
            zero.distance_m == 0,
        "zero-weight edge should beat a parallel positive edge");
  const auto list_graph =
      geo_router::RoadGraph::load(source_path.string(), "list");
  const auto list_route = list_graph.route(0, 2, "bidirectional", "time");
  check(list_route.edge_ids == std::vector<std::uint64_t>({12}),
        "adjacency-list representation should route correctly");

  const geo_router::Hierarchy distance_hierarchy(graph);
  check(distance_hierarchy.storage_bytes() > 0,
        "hierarchy storage estimate should be nonzero");
  const auto hierarchy_zero = distance_hierarchy.route(3, 2);
  check(hierarchy_zero.status == "ok" &&
            hierarchy_zero.edge_ids == std::vector<std::uint64_t>({18}) &&
            hierarchy_zero.node_ids == std::vector<std::uint64_t>({3, 2}),
        "hierarchy should retain parallel zero-cost edge identifiers");
  const auto hierarchy_same = distance_hierarchy.route(1, 1);
  check(hierarchy_same.status == "ok" &&
            hierarchy_same.node_ids == std::vector<std::uint64_t>({1}) &&
            hierarchy_same.edge_ids.empty(),
        "hierarchy zero-hop routes should be represented");
  check(distance_hierarchy.route(2, 0).status == "unreachable",
        "hierarchy must preserve directed reachability");
  expect_error([&] { distance_hierarchy.route(999, 0); });
  expect_error([&] { geo_router::Hierarchy invalid(graph, "unknown"); });

  const auto hierarchy_path = temporary_path("_hierarchy.graph");
  write_text(hierarchy_path, hierarchy_fixture);
  const auto bridge_graph = geo_router::RoadGraph::load(hierarchy_path.string());
  const geo_router::Hierarchy distance_bridge(bridge_graph, "distance");
  check(distance_bridge.shortcut_count() > 0,
        "bridge should contract before its higher-degree endpoints");
  const auto unpacked = distance_bridge.route(1, 3);
  check(unpacked.status == "ok" &&
            unpacked.node_ids ==
                std::vector<std::uint64_t>({1, 2, 3}) &&
            unpacked.edge_ids ==
                std::vector<std::uint64_t>({0, 102}),
        "distance shortcut must unpack to original directed edge IDs");
  close_to(unpacked.distance_m, 2);
  close_to(unpacked.static_duration_s, 20);
  const geo_router::Hierarchy time_bridge(bridge_graph, "time");
  const auto fastest_bridge = time_bridge.route(1, 3);
  check(fastest_bridge.edge_ids == std::vector<std::uint64_t>({103}),
        "time hierarchy should preserve its separate objective");
  close_to(fastest_bridge.distance_m, 5);
  close_to(fastest_bridge.static_duration_s, 1);
  check(time_bridge.route(3, 1).status == "unreachable",
        "hierarchy reverse travel must remain directed");

  const auto pairs = std::vector<std::pair<std::uint64_t, std::uint64_t>>{
      {0, 2}, {1, 1}, {2, 3}};
  const auto batch = graph.batch(pairs, "dijkstra", "distance", 2);
  check(batch.size() == 3 && batch[0].status == "ok" &&
            batch[1].node_ids == std::vector<std::uint64_t>({1}) &&
            batch[2].status == "unreachable",
        "batch should preserve query order and results");
  expect_error([&] { graph.batch({{999, 0}}, "dijkstra", "distance", 2); });
  expect_error([&] { graph.batch({}, "dijkstra", "distance", 0); });
  expect_error([&] { graph.route(999, 0); });
  expect_error([&] { graph.route(0, 2, "unknown", "distance"); });

  graph.save(saved_path.string());
  const auto roundtrip = geo_router::RoadGraph::load(saved_path.string(), "list");
  check(roundtrip.version() == graph.version(), "save/load must retain version");
  const auto roundtrip_route =
      roundtrip.route(0, 2, "dijkstra", "distance");
  check(roundtrip_route.edge_ids == std::vector<std::uint64_t>({10, 11}),
        "save/load must retain multigraph routing behavior");
  check(roundtrip.route(0, 0).node_ids == std::vector<std::uint64_t>({0}),
        "node id zero must be valid");

  const std::vector<std::string> invalid_graphs = {
      "GEO1 v 1 1\n0 0 0\n1 0 3 -1 1\n",
      "GEO1 v 1 1\n0 0 0\n1 0 4 1 1\n",
      "GEO1 v 1 1\n0 0 0\n1 0 0 1 1\ntrailing\n",
      "GEO1 v 2 0\n0 0 0\n0 1 1\n",
      "GEO1 v 1 0\n-1 0 0\n"};
  for (const auto& invalid : invalid_graphs) {
    const auto path = temporary_path("_invalid.graph");
    write_text(path, invalid);
    expect_error([&] { (void)geo_router::RoadGraph::load(path.string()); });
    std::filesystem::remove(path);
  }
  std::filesystem::remove(source_path);
  std::filesystem::remove(saved_path);
  std::filesystem::remove(hierarchy_path);
}

}  // namespace

int main() {
  try {
    run();
    std::cout << "geo_router core checks passed\n";
  } catch (const std::exception& error) {
    std::cerr << "geo_router core checks failed: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
