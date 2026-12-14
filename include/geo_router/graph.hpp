#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace geo_router {

class Hierarchy;

struct Route {
  std::string status;
  std::vector<std::uint64_t> node_ids;
  std::vector<std::uint64_t> edge_ids;
  double distance_m = 0.0;
  double static_duration_s = 0.0;
  std::size_t expanded = 0;
};

class RoadGraph {
 public:
  static RoadGraph load(const std::string& path,
                        const std::string& layout = "csr");

  void save(const std::string& path) const;

  Route route(std::uint64_t source, std::uint64_t target,
              const std::string& algorithm = "dijkstra",
              const std::string& weight = "distance") const;

  std::vector<Route> batch(
      const std::vector<std::pair<std::uint64_t, std::uint64_t>>& pairs,
      const std::string& algorithm, const std::string& weight,
      std::size_t threads) const;

  const std::string& version() const noexcept { return version_; }
  std::size_t storage_bytes() const noexcept { return storage_bytes_; }
  double heuristic_scale() const noexcept { return distance_scale_; }

 private:
  friend class Hierarchy;

  struct Node {
    std::uint64_t id;
    double latitude;
    double longitude;
  };

  struct Edge {
    std::size_t to;
    std::uint64_t id;
    double distance_m;
    double duration_s;
  };

  struct StoredEdge {
    std::uint64_t id;
    std::size_t from;
    std::size_t to;
    double distance_m;
    double duration_s;
  };

  std::string version_;
  std::string layout_;
  std::vector<Node> nodes_;
  std::vector<StoredEdge> input_edges_;
  std::unordered_map<std::uint64_t, std::size_t> index_;
  std::vector<std::vector<Edge>> forward_list_;
  std::vector<std::vector<Edge>> reverse_list_;
  std::vector<std::size_t> forward_offsets_;
  std::vector<std::size_t> reverse_offsets_;
  std::vector<Edge> forward_csr_;
  std::vector<Edge> reverse_csr_;
  std::size_t storage_bytes_ = 0;
  double distance_scale_ = 0.0;
  double time_scale_ = 0.0;

  std::span<const Edge> edges_from(std::size_t node, bool reverse) const;
  double edge_weight(const Edge& edge, bool time_weight) const noexcept;
  double heuristic(std::size_t node, std::size_t target,
                   bool time_weight) const noexcept;
  double geodesic(std::size_t left, std::size_t right) const noexcept;
  void build_storage();
};

}  // namespace geo_router
