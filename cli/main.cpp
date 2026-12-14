#include "geo_router/graph.hpp"
#include "geo_router/hierarchy.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

std::uint64_t parse_id(std::string_view text) {
  if (text.empty() ||
      !std::all_of(text.begin(), text.end(),
                   [](unsigned char c) { return c >= '0' && c <= '9'; })) {
    throw std::invalid_argument("node ids must be nonnegative integers");
  }
  std::uint64_t result = 0;
  const auto parsed =
      std::from_chars(text.data(), text.data() + text.size(), result);
  if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
    throw std::invalid_argument("node id is out of range");
  }
  return result;
}

std::string json_string(const std::string& value) {
  std::string escaped = "\"";
  for (const unsigned char character : value) {
    switch (character) {
      case '"':
        escaped += "\\\"";
        break;
      case '\\':
        escaped += "\\\\";
        break;
      case '\b':
        escaped += "\\b";
        break;
      case '\f':
        escaped += "\\f";
        break;
      case '\n':
        escaped += "\\n";
        break;
      case '\r':
        escaped += "\\r";
        break;
      case '\t':
        escaped += "\\t";
        break;
      default:
        if (character < 0x20) {
          constexpr char hex[] = "0123456789abcdef";
          escaped += "\\u00";
          escaped += hex[(character >> 4) & 0xf];
          escaped += hex[character & 0xf];
        } else {
          escaped += static_cast<char>(character);
        }
    }
  }
  escaped += '"';
  return escaped;
}

std::unordered_map<std::uint64_t, std::pair<double, double>> read_coordinates(
    const std::string& path) {
  std::ifstream input(path);
  std::string magic;
  std::string version;
  std::string node_count_token;
  std::string edge_count_token;
  if (!(input >> magic >> version >> node_count_token >> edge_count_token) ||
      magic != "GEO1") {
    throw std::runtime_error("unable to read graph coordinates");
  }
  const auto node_count = parse_id(node_count_token);
  std::unordered_map<std::uint64_t, std::pair<double, double>> coordinates;
  for (std::uint64_t i = 0; i < node_count; ++i) {
    std::string id_token;
    double latitude = 0.0;
    double longitude = 0.0;
    if (!(input >> id_token >> latitude >> longitude)) {
      throw std::runtime_error("truncated graph node table");
    }
    coordinates.emplace(parse_id(id_token), std::make_pair(latitude, longitude));
  }
  return coordinates;
}

void print_ids(const std::vector<std::uint64_t>& ids) {
  std::cout << '[';
  for (std::size_t i = 0; i < ids.size(); ++i) {
    if (i != 0) std::cout << ',';
    std::cout << ids[i];
  }
  std::cout << ']';
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "usage: route_cli PATH SOURCE TARGET ALGO WEIGHT\n";
    return 2;
  }
  try {
    const auto graph = geo_router::RoadGraph::load(argv[1]);
    const auto source = parse_id(argv[2]);
    const auto target = parse_id(argv[3]);
    const std::string algorithm = argv[4];
    const std::string weight = argv[5];
    geo_router::Route route;
    if (algorithm == "ch") {
      const geo_router::Hierarchy hierarchy(graph, weight);
      route = hierarchy.route(source, target);
    } else {
      route = graph.route(source, target, algorithm, weight);
    }
    const auto coordinates = route.status == "ok" && route.node_ids.size() >= 2
                                 ? read_coordinates(argv[1])
                                 : std::unordered_map<
                                       std::uint64_t, std::pair<double, double>>{};

    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    std::cout << "{\"type\":\"Feature\",\"geometry\":";
    if (route.status != "ok" || route.node_ids.size() < 2) {
      std::cout << "null";
    } else {
      std::cout << "{\"type\":\"LineString\",\"coordinates\":[";
      for (std::size_t i = 0; i < route.node_ids.size(); ++i) {
        const auto found = coordinates.find(route.node_ids[i]);
        if (found == coordinates.end()) {
          throw std::runtime_error("route node missing from graph");
        }
        if (i != 0) std::cout << ',';
        std::cout << '[' << found->second.second << ',' << found->second.first
                  << ']';
      }
      std::cout << "]}";
    }
    std::cout << ",\"properties\":{\"status\":" << json_string(route.status)
              << ",\"graph_version\":" << json_string(graph.version())
              << ",\"node_ids\":";
    print_ids(route.node_ids);
    std::cout << ",\"edge_ids\":";
    print_ids(route.edge_ids);
    std::cout << ",\"distance_m\":" << route.distance_m
              << ",\"static_duration_s\":" << route.static_duration_s
              << ",\"algorithm\":" << json_string(algorithm)
              << ",\"weight_type\":" << json_string(weight)
              << "}}\n";
  } catch (const std::exception& error) {
    std::cerr << "route_cli: " << error.what() << '\n';
    return 2;
  }
  return 0;
}
