#pragma once

#include "geo_router/graph.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace geo_router {

class Hierarchy {
 public:
  explicit Hierarchy(const RoadGraph& graph,
                     const std::string& weight = "distance");

  Route route(std::uint64_t source, std::uint64_t target) const;
  std::size_t shortcut_count() const noexcept { return shortcut_count_; }
  std::size_t storage_bytes() const noexcept { return storage_bytes_; }

 private:
  static constexpr std::size_t no_child =
      std::numeric_limits<std::size_t>::max();

  struct Arc {
    std::size_t u;
    std::size_t v;
    double distance;
    double duration;
    std::uint64_t id;
    std::size_t left;
    std::size_t right;
  };

  std::string weight_;
  std::vector<std::uint64_t> node_ids_;
  std::unordered_map<std::uint64_t, std::size_t> index_;
  std::vector<Arc> arcs_;
  std::vector<std::size_t> arc_levels_;
  std::vector<std::size_t> ranks_;
  std::vector<std::vector<std::size_t>> upward_;
  std::vector<std::vector<std::size_t>> reverse_upward_;
  std::size_t shortcut_count_ = 0;
  std::size_t storage_bytes_ = 0;

  double arc_cost(const Arc& arc) const noexcept;
  void build(const RoadGraph& graph);
};

}  // namespace geo_router
