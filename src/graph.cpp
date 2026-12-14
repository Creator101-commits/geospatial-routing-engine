#include "geo_router/graph.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace geo_router {
namespace {

constexpr double kEarthRadiusM = 6371008.8;
constexpr double kInfinity = std::numeric_limits<double>::infinity();

std::uint64_t parse_id(const std::string& token, const char* field) {
  if (token.empty() ||
      !std::all_of(token.begin(), token.end(),
                   [](unsigned char c) { return c >= '0' && c <= '9'; })) {
    throw std::runtime_error(std::string("invalid nonnegative integer for ") +
                             field);
  }
  std::uint64_t value = 0;
  const auto result =
      std::from_chars(token.data(), token.data() + token.size(), value);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) {
    throw std::runtime_error(std::string("integer out of range for ") + field);
  }
  return value;
}

double parse_double(const std::string& token, const char* field) {
  std::size_t consumed = 0;
  double value = 0.0;
  try {
    value = std::stod(token, &consumed);
  } catch (const std::exception&) {
    throw std::runtime_error(std::string("invalid number for ") + field);
  }
  if (consumed != token.size() || !std::isfinite(value)) {
    throw std::runtime_error(std::string("invalid finite number for ") + field);
  }
  return value;
}

std::size_t checked_size(std::uint64_t value, const char* field) {
  if (value > static_cast<std::uint64_t>(
                  std::numeric_limits<std::size_t>::max())) {
    throw std::runtime_error(std::string(field) + " exceeds addressable size");
  }
  return static_cast<std::size_t>(value);
}

struct QueueItem {
  double priority;
  double distance;
  std::size_t node;
};

struct QueueGreater {
  bool operator()(const QueueItem& left, const QueueItem& right) const {
    return left.priority > right.priority;
  }
};

void add_payload(std::size_t& total, std::size_t count, std::size_t width) {
  if (count != 0 &&
      width > std::numeric_limits<std::size_t>::max() / count) {
    throw std::overflow_error("graph storage estimate overflow");
  }
  const std::size_t bytes = count * width;
  if (bytes > std::numeric_limits<std::size_t>::max() - total) {
    throw std::overflow_error("graph storage estimate overflow");
  }
  total += bytes;
}

}  // namespace

RoadGraph RoadGraph::load(const std::string& path, const std::string& layout) {
  if (layout != "list" && layout != "csr") {
    throw std::invalid_argument("layout must be 'list' or 'csr'");
  }
  std::ifstream input(path);
  if (!input) throw std::runtime_error("unable to open graph file: " + path);

  RoadGraph graph;
  graph.layout_ = layout;
  std::string magic;
  std::string version;
  std::string node_count_token;
  std::string edge_count_token;
  if (!(input >> magic >> version >> node_count_token >> edge_count_token) ||
      magic != "GEO1" || version.empty()) {
    throw std::runtime_error("expected header: GEO1 <version> <N> <M>");
  }
  const std::size_t node_count =
      checked_size(parse_id(node_count_token, "node count"), "node count");
  const std::size_t edge_count =
      checked_size(parse_id(edge_count_token, "edge count"), "edge count");
  if (node_count > graph.nodes_.max_size() ||
      edge_count > graph.input_edges_.max_size()) {
    throw std::runtime_error("graph dimensions exceed container limits");
  }
  graph.version_ = version;
  graph.nodes_.reserve(node_count);
  graph.index_.reserve(node_count);

  for (std::size_t i = 0; i < node_count; ++i) {
    std::string id_token;
    std::string latitude_token;
    std::string longitude_token;
    if (!(input >> id_token >> latitude_token >> longitude_token)) {
      throw std::runtime_error("truncated node table");
    }
    const std::uint64_t id = parse_id(id_token, "node id");
    const double latitude = parse_double(latitude_token, "latitude");
    const double longitude = parse_double(longitude_token, "longitude");
    if (latitude < -90.0 || latitude > 90.0 || longitude < -180.0 ||
        longitude > 180.0) {
      throw std::runtime_error("node coordinates are outside geographic bounds");
    }
    if (!graph.index_.emplace(id, i).second) {
      throw std::runtime_error("duplicate node id");
    }
    graph.nodes_.push_back({id, latitude, longitude});
  }

  graph.input_edges_.reserve(edge_count);
  std::unordered_map<std::uint64_t, bool> edge_ids;
  edge_ids.reserve(edge_count);
  for (std::size_t i = 0; i < edge_count; ++i) {
    std::string id_token;
    std::string from_token;
    std::string to_token;
    std::string distance_token;
    std::string duration_token;
    if (!(input >> id_token >> from_token >> to_token >> distance_token >>
          duration_token)) {
      throw std::runtime_error("truncated edge table");
    }
    const std::uint64_t id = parse_id(id_token, "edge id");
    const std::uint64_t from_id = parse_id(from_token, "edge source");
    const std::uint64_t to_id = parse_id(to_token, "edge target");
    const double distance = parse_double(distance_token, "distance");
    const double duration = parse_double(duration_token, "duration");
    const auto from = graph.index_.find(from_id);
    const auto to = graph.index_.find(to_id);
    if (from == graph.index_.end() || to == graph.index_.end()) {
      throw std::runtime_error("edge references an unknown node");
    }
    if (distance < 0.0 || duration < 0.0) {
      throw std::runtime_error("edge weights must be nonnegative");
    }
    if (!edge_ids.emplace(id, true).second) {
      throw std::runtime_error("duplicate edge id");
    }
    graph.input_edges_.push_back(
        {id, from->second, to->second, distance, duration});
  }
  std::string trailing;
  if (input >> trailing) throw std::runtime_error("trailing data after graph");
  graph.build_storage();
  return graph;
}

void RoadGraph::save(const std::string& path) const {
  std::ofstream output(path);
  if (!output) throw std::runtime_error("unable to write graph file: " + path);
  output << "GEO1 " << version_ << ' ' << nodes_.size() << ' '
         << input_edges_.size() << '\n';
  output.precision(std::numeric_limits<double>::max_digits10);
  for (const auto& node : nodes_) {
    output << node.id << ' ' << node.latitude << ' ' << node.longitude << '\n';
  }
  for (const auto& edge : input_edges_) {
    output << edge.id << ' ' << nodes_[edge.from].id << ' '
           << nodes_[edge.to].id << ' ' << edge.distance_m << ' '
           << edge.duration_s << '\n';
  }
  if (!output) throw std::runtime_error("failed while writing graph file");
}

void RoadGraph::build_storage() {
  const std::size_t count = nodes_.size();
  forward_list_.clear();
  reverse_list_.clear();
  forward_offsets_.clear();
  reverse_offsets_.clear();
  forward_csr_.clear();
  reverse_csr_.clear();

  if (layout_ == "list") {
    forward_list_.resize(count);
    reverse_list_.resize(count);
    for (const auto& edge : input_edges_) {
      forward_list_[edge.from].push_back(
          {edge.to, edge.id, edge.distance_m, edge.duration_s});
      reverse_list_[edge.to].push_back(
          {edge.from, edge.id, edge.distance_m, edge.duration_s});
    }
  } else {
    forward_offsets_.assign(count + 1, 0);
    reverse_offsets_.assign(count + 1, 0);
    for (const auto& edge : input_edges_) {
      ++forward_offsets_[edge.from + 1];
      ++reverse_offsets_[edge.to + 1];
    }
    for (std::size_t i = 1; i <= count; ++i) {
      forward_offsets_[i] += forward_offsets_[i - 1];
      reverse_offsets_[i] += reverse_offsets_[i - 1];
    }
    forward_csr_.resize(input_edges_.size());
    reverse_csr_.resize(input_edges_.size());
    std::vector<std::size_t> forward_cursor = forward_offsets_;
    std::vector<std::size_t> reverse_cursor = reverse_offsets_;
    for (const auto& edge : input_edges_) {
      forward_csr_[forward_cursor[edge.from]++] =
          {edge.to, edge.id, edge.distance_m, edge.duration_s};
      reverse_csr_[reverse_cursor[edge.to]++] =
          {edge.from, edge.id, edge.distance_m, edge.duration_s};
    }
  }

  distance_scale_ = 1.0;
  time_scale_ = 1.0;
  for (const auto& edge : input_edges_) {
    const double geodesic_m = geodesic(edge.from, edge.to);
    if (geodesic_m > 0.0) {
      distance_scale_ =
          std::min(distance_scale_, edge.distance_m / geodesic_m);
      time_scale_ =
          std::min(time_scale_, edge.duration_s / geodesic_m);
    }
  }
  distance_scale_ = std::clamp(distance_scale_, 0.0, 1.0);
  time_scale_ = std::max(0.0, time_scale_);

  storage_bytes_ = 0;
  add_payload(storage_bytes_, nodes_.capacity(), sizeof(Node));
  add_payload(storage_bytes_, input_edges_.capacity(), sizeof(StoredEdge));
  if (layout_ == "list") {
    add_payload(storage_bytes_, forward_list_.capacity(),
                sizeof(std::vector<Edge>));
    add_payload(storage_bytes_, reverse_list_.capacity(),
                sizeof(std::vector<Edge>));
    for (std::size_t i = 0; i < count; ++i) {
      add_payload(storage_bytes_, forward_list_[i].capacity(), sizeof(Edge));
      add_payload(storage_bytes_, reverse_list_[i].capacity(), sizeof(Edge));
    }
  } else {
    add_payload(storage_bytes_, forward_offsets_.capacity(), sizeof(std::size_t));
    add_payload(storage_bytes_, reverse_offsets_.capacity(), sizeof(std::size_t));
    add_payload(storage_bytes_, forward_csr_.capacity(), sizeof(Edge));
    add_payload(storage_bytes_, reverse_csr_.capacity(), sizeof(Edge));
  }
}

std::span<const RoadGraph::Edge> RoadGraph::edges_from(
    std::size_t node, bool reverse) const {
  if (layout_ == "list") {
    const auto& adjacency = reverse ? reverse_list_[node] : forward_list_[node];
    return adjacency;
  }
  const auto& offsets = reverse ? reverse_offsets_ : forward_offsets_;
  const auto& edges = reverse ? reverse_csr_ : forward_csr_;
  return std::span<const Edge>(edges).subspan(
      offsets[node], offsets[node + 1] - offsets[node]);
}

double RoadGraph::edge_weight(const Edge& edge,
                              bool time_weight) const noexcept {
  return time_weight ? edge.duration_s : edge.distance_m;
}

double RoadGraph::geodesic(std::size_t left, std::size_t right) const noexcept {
  const double radians = std::acos(-1.0) / 180.0;
  const double lat1 = nodes_[left].latitude * radians;
  const double lat2 = nodes_[right].latitude * radians;
  const double delta_lat = lat2 - lat1;
  const double delta_lon =
      (nodes_[right].longitude - nodes_[left].longitude) * radians;
  const double sin_lat = std::sin(delta_lat / 2.0);
  const double sin_lon = std::sin(delta_lon / 2.0);
  const double h = std::clamp(sin_lat * sin_lat +
                                  std::cos(lat1) * std::cos(lat2) * sin_lon *
                                      sin_lon,
                              0.0, 1.0);
  return 2.0 * kEarthRadiusM * std::asin(std::sqrt(h));
}

double RoadGraph::heuristic(std::size_t node, std::size_t target,
                            bool time_weight) const noexcept {
  const double scale = time_weight ? time_scale_ : distance_scale_;
  return scale * geodesic(node, target);
}

Route RoadGraph::route(std::uint64_t source_id, std::uint64_t target_id,
                       const std::string& algorithm,
                       const std::string& weight) const {
  if (algorithm != "dijkstra" && algorithm != "astar" &&
      algorithm != "bidirectional") {
    throw std::invalid_argument(
        "algorithm must be 'dijkstra', 'astar', or 'bidirectional'");
  }
  if (weight != "distance" && weight != "time") {
    throw std::invalid_argument("weight must be 'distance' or 'time'");
  }
  const auto source_it = index_.find(source_id);
  const auto target_it = index_.find(target_id);
  if (source_it == index_.end() || target_it == index_.end()) {
    throw std::out_of_range("source or target node id is not in the graph");
  }
  const std::size_t source = source_it->second;
  const std::size_t target = target_it->second;
  const bool time_weight = weight == "time";
  Route result;
  result.status = "unreachable";
  if (source == target) {
    result.status = "ok";
    result.node_ids.push_back(source_id);
    return result;
  }

  const std::size_t count = nodes_.size();
  std::vector<double> distances(count, kInfinity);
  std::vector<std::size_t> predecessor(count, count);
  std::vector<std::uint64_t> predecessor_edge(count, 0);
  std::size_t expanded = 0;
  double best_distance = kInfinity;
  bool overflow_seen = false;

  if (algorithm == "bidirectional") {
    std::vector<double> backward_distances(count, kInfinity);
    std::vector<std::size_t> backward_next(count, count);
    std::vector<std::uint64_t> backward_edge(count, 0);
    std::priority_queue<QueueItem, std::vector<QueueItem>, QueueGreater>
        forward_queue, backward_queue;
    distances[source] = 0.0;
    backward_distances[target] = 0.0;
    forward_queue.push({0.0, 0.0, source});
    backward_queue.push({0.0, 0.0, target});
    std::size_t meeting = count;

    auto discard_stale = [](auto& queue, const std::vector<double>& labels) {
      while (!queue.empty() && queue.top().distance != labels[queue.top().node]) {
        queue.pop();
      }
    };
    auto update_meeting = [&](std::size_t node) {
      if (distances[node] != kInfinity &&
          backward_distances[node] != kInfinity) {
        const double candidate = distances[node] + backward_distances[node];
        if (!std::isfinite(candidate)) {
          overflow_seen = true;
        } else if (candidate < best_distance) {
          best_distance = candidate;
          meeting = node;
        }
      }
    };

    while (true) {
      discard_stale(forward_queue, distances);
      discard_stale(backward_queue, backward_distances);
      if (forward_queue.empty() || backward_queue.empty()) break;
      const double min_forward = forward_queue.top().distance;
      const double min_backward = backward_queue.top().distance;
      if (best_distance != kInfinity &&
          min_forward + min_backward >= best_distance) {
        break;
      }
      const bool expand_forward = min_forward <= min_backward;
      auto& queue = expand_forward ? forward_queue : backward_queue;
      auto& labels = expand_forward ? distances : backward_distances;
      auto& parent = expand_forward ? predecessor : backward_next;
      auto& parent_edge =
          expand_forward ? predecessor_edge : backward_edge;
      const QueueItem current = queue.top();
      queue.pop();
      ++expanded;
      update_meeting(current.node);
      for (const Edge& edge : edges_from(current.node, !expand_forward)) {
        const double candidate =
            current.distance + edge_weight(edge, time_weight);
        if (!std::isfinite(candidate)) {
          overflow_seen = true;
          continue;
        }
        if (candidate >= labels[edge.to]) continue;
        labels[edge.to] = candidate;
        parent[edge.to] = current.node;
        parent_edge[edge.to] = edge.id;
        queue.push({candidate, candidate, edge.to});
        update_meeting(edge.to);
      }
    }
    if (meeting == count) {
      if (overflow_seen) {
        throw std::overflow_error("route cost overflowed floating-point range");
      }
      result.expanded = expanded;
      return result;
    }
    std::vector<std::size_t> prefix;
    for (std::size_t node = meeting; node != count; node = predecessor[node]) {
      prefix.push_back(node);
      if (node == source) break;
    }
    if (prefix.empty() || prefix.back() != source) {
      throw std::logic_error("failed to reconstruct forward route");
    }
    std::reverse(prefix.begin(), prefix.end());
    for (std::size_t node : prefix) result.node_ids.push_back(nodes_[node].id);
    for (std::size_t i = 1; i < prefix.size(); ++i) {
      result.edge_ids.push_back(predecessor_edge[prefix[i]]);
    }
    std::size_t node = meeting;
    while (node != target) {
      const std::size_t next = backward_next[node];
      if (next == count) throw std::logic_error("failed to reconstruct reverse route");
      result.edge_ids.push_back(backward_edge[node]);
      result.node_ids.push_back(nodes_[next].id);
      node = next;
    }
  } else {
    std::priority_queue<QueueItem, std::vector<QueueItem>, QueueGreater> queue;
    distances[source] = 0.0;
    queue.push({algorithm == "astar" ? heuristic(source, target, time_weight)
                                      : 0.0,
                0.0, source});
    while (!queue.empty()) {
      const QueueItem current = queue.top();
      queue.pop();
      if (current.distance != distances[current.node]) continue;
      if (current.node == target) {
        best_distance = current.distance;
        break;
      }
      ++expanded;
      for (const Edge& edge : edges_from(current.node, false)) {
        const double candidate =
            current.distance + edge_weight(edge, time_weight);
        if (!std::isfinite(candidate)) {
          overflow_seen = true;
          continue;
        }
        if (candidate >= distances[edge.to]) continue;
        distances[edge.to] = candidate;
        predecessor[edge.to] = current.node;
        predecessor_edge[edge.to] = edge.id;
        const double estimate =
            algorithm == "astar" ? heuristic(edge.to, target, time_weight) : 0.0;
        const double priority = candidate + estimate;
        queue.push({std::isfinite(priority) ? priority : candidate, candidate,
                    edge.to});
      }
    }
    if (best_distance == kInfinity) {
      if (overflow_seen) {
        throw std::overflow_error("route cost overflowed floating-point range");
      }
      result.expanded = expanded;
      return result;
    }
    std::vector<std::size_t> path;
    for (std::size_t node = target; node != count; node = predecessor[node]) {
      path.push_back(node);
      if (node == source) break;
    }
    if (path.empty() || path.back() != source) {
      throw std::logic_error("failed to reconstruct route");
    }
    std::reverse(path.begin(), path.end());
    for (std::size_t node : path) result.node_ids.push_back(nodes_[node].id);
    for (std::size_t i = 1; i < path.size(); ++i) {
      result.edge_ids.push_back(predecessor_edge[path[i]]);
    }
  }
  for (std::size_t i = 0; i < result.edge_ids.size(); ++i) {
    const auto edges = edges_from(index_.at(result.node_ids[i]), false);
    const auto found =
        std::find_if(edges.begin(), edges.end(), [&](const Edge& edge) {
          return edge.id == result.edge_ids[i];
        });
    if (found == edges.end()) throw std::logic_error("missing path edge");
    result.distance_m += found->distance_m;
    result.static_duration_s += found->duration_s;
    if (!std::isfinite(result.distance_m) ||
        !std::isfinite(result.static_duration_s)) {
      throw std::overflow_error("route cost overflow");
    }
  }
  result.status = "ok";
  result.expanded = expanded;
  return result;
}

std::vector<Route> RoadGraph::batch(
    const std::vector<std::pair<std::uint64_t, std::uint64_t>>& pairs,
    const std::string& algorithm, const std::string& weight,
    std::size_t threads) const {
  if (threads < 1 || threads > 32) {
    throw std::invalid_argument("threads must be between 1 and 32");
  }
  if (algorithm != "dijkstra" && algorithm != "astar" &&
      algorithm != "bidirectional") {
    throw std::invalid_argument("unknown routing algorithm");
  }
  if (weight != "distance" && weight != "time") {
    throw std::invalid_argument("weight must be 'distance' or 'time'");
  }
  std::vector<Route> routes(pairs.size());
  if (pairs.empty()) return routes;
  std::atomic<std::size_t> next{0};
  std::atomic<bool> failed{false};
  std::exception_ptr first_exception;
  std::mutex exception_mutex;
  const std::size_t worker_count = std::min(threads, pairs.size());
  std::vector<std::jthread> workers;
  workers.reserve(worker_count);
  for (std::size_t worker = 0; worker < worker_count; ++worker) {
    workers.emplace_back([&] {
      while (!failed.load(std::memory_order_relaxed)) {
        const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
        if (i >= pairs.size()) break;
        try {
          routes[i] = route(pairs[i].first, pairs[i].second, algorithm, weight);
        } catch (...) {
          {
            std::lock_guard<std::mutex> lock(exception_mutex);
            if (!first_exception) first_exception = std::current_exception();
          }
          failed.store(true, std::memory_order_relaxed);
        }
      }
    });
  }
  for (auto& worker : workers) worker.join();
  if (first_exception) std::rethrow_exception(first_exception);
  return routes;
}

}  // namespace geo_router
