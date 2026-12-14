#include "geo_router/hierarchy.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace geo_router {
namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

struct QueueItem {
  double distance;
  std::size_t node;
};

struct QueueGreater {
  bool operator()(const QueueItem& left, const QueueItem& right) const {
    return left.distance > right.distance;
  }
};

struct OrderItem {
  std::size_t key;
  std::size_t node;
  std::size_t revision;
};

struct OrderGreater {
  bool operator()(const OrderItem& left, const OrderItem& right) const {
    if (left.key != right.key) return left.key > right.key;
    return left.node > right.node;
  }
};

void add_bytes(std::size_t& total, std::size_t count, std::size_t size) {
  if (count != 0 && size > std::numeric_limits<std::size_t>::max() / count) {
    throw std::overflow_error("hierarchy storage estimate overflow");
  }
  const std::size_t bytes = count * size;
  if (bytes > std::numeric_limits<std::size_t>::max() - total) {
    throw std::overflow_error("hierarchy storage estimate overflow");
  }
  total += bytes;
}

double checked_sum(double left, double right, const char* context) {
  const double result = left + right;
  if (!std::isfinite(result)) throw std::overflow_error(context);
  return result;
}

std::size_t saturated_add(std::size_t left, std::size_t right) {
  if (right > std::numeric_limits<std::size_t>::max() - left) {
    return std::numeric_limits<std::size_t>::max();
  }
  return left + right;
}

}  // namespace

Hierarchy::Hierarchy(const RoadGraph& graph, const std::string& weight)
    : weight_(weight) {
  if (weight_ != "distance" && weight_ != "time") {
    throw std::invalid_argument("weight must be 'distance' or 'time'");
  }
  build(graph);
}

double Hierarchy::arc_cost(const Arc& arc) const noexcept {
  return weight_ == "time" ? arc.duration : arc.distance;
}

void Hierarchy::build(const RoadGraph& graph) {
  const std::size_t node_count = graph.nodes_.size();
  node_ids_.reserve(node_count);
  index_.reserve(node_count);
  for (std::size_t node = 0; node < node_count; ++node) {
    node_ids_.push_back(graph.nodes_[node].id);
    index_.emplace(graph.nodes_[node].id, node);
  }

  arcs_.reserve(graph.input_edges_.size());
  arc_levels_.reserve(graph.input_edges_.size());
  for (const auto& edge : graph.input_edges_) {
    arcs_.push_back({edge.from, edge.to, edge.distance_m, edge.duration_s,
                     edge.id, no_child, no_child});
    arc_levels_.push_back(0);
  }

  using ActiveMap = std::unordered_map<std::size_t, std::size_t>;
  std::vector<ActiveMap> active_out(node_count);
  std::vector<ActiveMap> active_in(node_count);
  auto insert_active = [&](std::size_t arc_index) {
    const Arc& arc = arcs_[arc_index];
    if (arc.u == arc.v) return;
    auto found = active_out[arc.u].find(arc.v);
    if (found == active_out[arc.u].end() ||
        arc_cost(arc) < arc_cost(arcs_[found->second])) {
      active_out[arc.u][arc.v] = arc_index;
      active_in[arc.v][arc.u] = arc_index;
    }
  };
  for (std::size_t arc = 0; arc < arcs_.size(); ++arc) insert_active(arc);

  ranks_.assign(node_count, no_child);
  upward_.resize(node_count);
  reverse_upward_.resize(node_count);
  std::vector<std::size_t> level(node_count, 0);
  std::vector<std::size_t> contracted_neighbors(node_count, 0);
  std::vector<std::size_t> revision(node_count, 0);
  std::priority_queue<OrderItem, std::vector<OrderItem>, OrderGreater> order;

  auto importance = [&](std::size_t node) {
    const std::size_t incoming = active_in[node].size();
    const std::size_t outgoing = active_out[node].size();
    std::size_t product = std::numeric_limits<std::size_t>::max();
    if (incoming == 0 ||
        outgoing <= std::numeric_limits<std::size_t>::max() / incoming) {
      product = incoming * outgoing;
    }
    return saturated_add(
        saturated_add(product, level[node]), contracted_neighbors[node]);
  };
  for (std::size_t node = 0; node < node_count; ++node) {
    order.push({importance(node), node, revision[node]});
  }

  struct StagedShortcut {
    Arc arc;
    std::size_t level;
  };
  std::vector<double> witness_distance(node_count, kInfinity);
  std::vector<std::size_t> touched;
  std::size_t contracted = 0;

  while (contracted < node_count) {
    while (!order.empty() &&
           (ranks_[order.top().node] != no_child ||
            order.top().revision != revision[order.top().node])) {
      order.pop();
    }
    if (order.empty()) throw std::logic_error("contraction order exhausted");
    const std::size_t node = order.top().node;
    order.pop();

    std::vector<std::pair<std::size_t, std::size_t>> incoming(
        active_in[node].begin(), active_in[node].end());
    std::vector<std::pair<std::size_t, std::size_t>> outgoing(
        active_out[node].begin(), active_out[node].end());
    std::sort(incoming.begin(), incoming.end());
    std::sort(outgoing.begin(), outgoing.end());

    for (const auto& [neighbor, arc] : outgoing) {
      if (ranks_[neighbor] == no_child) upward_[node].push_back(arc);
    }
    for (const auto& [neighbor, arc] : incoming) {
      if (ranks_[neighbor] == no_child) reverse_upward_[node].push_back(arc);
    }

    std::vector<StagedShortcut> staged;
    std::unordered_set<std::size_t> neighbors;
    neighbors.reserve(incoming.size() + outgoing.size());
    for (const auto& item : incoming) neighbors.insert(item.first);
    for (const auto& item : outgoing) neighbors.insert(item.first);

    for (const auto& [source, incoming_arc] : incoming) {
      if (ranks_[source] != no_child) continue;
      double bound = 0.0;
      struct Candidate {
        std::size_t target;
        std::size_t left;
        std::size_t right;
        double cost;
        double distance;
        double duration;
        std::size_t level;
      };
      std::vector<Candidate> candidates;
      candidates.reserve(outgoing.size());
      for (const auto& [target, outgoing_arc] : outgoing) {
        if (ranks_[target] != no_child || target == source) continue;
        const Arc& left = arcs_[incoming_arc];
        const Arc& right = arcs_[outgoing_arc];
        const double cost = checked_sum(arc_cost(left), arc_cost(right),
                                        "shortcut cost overflow");
        const double distance = checked_sum(left.distance, right.distance,
                                            "shortcut distance overflow");
        const double duration = checked_sum(left.duration, right.duration,
                                            "shortcut duration overflow");
        const std::size_t child_level =
            std::max(arc_levels_[incoming_arc], arc_levels_[outgoing_arc]);
        const std::size_t shortcut_level =
            child_level == std::numeric_limits<std::size_t>::max()
                ? child_level
                : child_level + 1;
        bound = std::max(bound, cost);
        candidates.push_back({target, incoming_arc, outgoing_arc, cost,
                              distance, duration, shortcut_level});
      }
      if (candidates.empty()) continue;

      for (std::size_t visited : touched) {
        witness_distance[visited] = kInfinity;
      }
      touched.clear();
      witness_distance[source] = 0.0;
      touched.push_back(source);
      std::priority_queue<QueueItem, std::vector<QueueItem>, QueueGreater>
          witness_queue;
      witness_queue.push({0.0, source});
      std::size_t settlements = 0;
      while (!witness_queue.empty()) {
        const QueueItem current = witness_queue.top();
        witness_queue.pop();
        if (current.distance != witness_distance[current.node]) continue;
        if (current.distance > bound) break;
        if (settlements == 300) {
          break;
        }
        ++settlements;
        for (const auto& [next, arc_index] : active_out[current.node]) {
          if (next == node || ranks_[next] != no_child) continue;
          const double edge_cost = arc_cost(arcs_[arc_index]);
          if (current.distance > bound ||
              edge_cost > bound - current.distance) {
            continue;
          }
          const double candidate = current.distance + edge_cost;
          if (candidate < witness_distance[next]) {
            if (witness_distance[next] == kInfinity) touched.push_back(next);
            witness_distance[next] = candidate;
            witness_queue.push({candidate, next});
          }
        }
      }

      for (const Candidate& candidate : candidates) {
        if (witness_distance[candidate.target] > candidate.cost) {
          staged.push_back(
              {{source, candidate.target, candidate.distance,
                candidate.duration, 0, candidate.left, candidate.right},
               candidate.level});
        }
      }
    }

    ranks_[node] = contracted;
    for (const auto& [neighbor, arc] : incoming) {
      (void)arc;
      active_out[neighbor].erase(node);
    }
    for (const auto& [neighbor, arc] : outgoing) {
      (void)arc;
      active_in[neighbor].erase(node);
    }
    active_in[node].clear();
    active_out[node].clear();

    for (const StagedShortcut& shortcut : staged) {
      const std::size_t arc_index = arcs_.size();
      arcs_.push_back(shortcut.arc);
      arc_levels_.push_back(shortcut.level);
      ++shortcut_count_;
      const Arc& arc = arcs_.back();
      auto found = active_out[arc.u].find(arc.v);
      if (found == active_out[arc.u].end() ||
          arc_cost(arc) < arc_cost(arcs_[found->second])) {
        active_out[arc.u][arc.v] = arc_index;
        active_in[arc.v][arc.u] = arc_index;
      }
      level[arc.u] = std::max(level[arc.u], shortcut.level);
      level[arc.v] = std::max(level[arc.v], shortcut.level);
    }

    std::vector<std::size_t> changed(neighbors.begin(), neighbors.end());
    std::sort(changed.begin(), changed.end());
    for (std::size_t neighbor : changed) {
      if (ranks_[neighbor] != no_child) continue;
      contracted_neighbors[neighbor] =
          saturated_add(contracted_neighbors[neighbor], 1);
      ++revision[neighbor];
      order.push({importance(neighbor), neighbor, revision[neighbor]});
    }
    ++contracted;
  }

  storage_bytes_ = 0;
  add_bytes(storage_bytes_, node_ids_.capacity(), sizeof(std::uint64_t));
  add_bytes(storage_bytes_, arcs_.capacity(), sizeof(Arc));
  add_bytes(storage_bytes_, arc_levels_.capacity(), sizeof(std::size_t));
  add_bytes(storage_bytes_, ranks_.capacity(), sizeof(std::size_t));
  add_bytes(storage_bytes_, index_.bucket_count(), sizeof(void*));
  add_bytes(storage_bytes_, index_.size(),
            sizeof(std::pair<const std::uint64_t, std::size_t>) + sizeof(void*));
  add_bytes(storage_bytes_, upward_.capacity(), sizeof(std::vector<std::size_t>));
  add_bytes(storage_bytes_, reverse_upward_.capacity(),
            sizeof(std::vector<std::size_t>));
  for (std::size_t node = 0; node < node_count; ++node) {
    add_bytes(storage_bytes_, upward_[node].capacity(), sizeof(std::size_t));
    add_bytes(storage_bytes_, reverse_upward_[node].capacity(),
              sizeof(std::size_t));
  }
}

Route Hierarchy::route(std::uint64_t source_id,
                       std::uint64_t target_id) const {
  const auto source_it = index_.find(source_id);
  const auto target_it = index_.find(target_id);
  if (source_it == index_.end() || target_it == index_.end()) {
    throw std::out_of_range("source or target node id is not in the hierarchy");
  }
  const std::size_t source = source_it->second;
  const std::size_t target = target_it->second;
  Route result;
  result.status = "unreachable";
  if (source == target) {
    result.status = "ok";
    result.node_ids.push_back(source_id);
    return result;
  }

  const std::size_t count = node_ids_.size();
  std::vector<double> forward_distance(count, kInfinity);
  std::vector<double> backward_distance(count, kInfinity);
  std::vector<std::size_t> forward_parent(count, no_child);
  std::vector<std::size_t> forward_arc(count, no_child);
  std::vector<std::size_t> backward_next(count, no_child);
  std::vector<std::size_t> backward_arc(count, no_child);
  std::priority_queue<QueueItem, std::vector<QueueItem>, QueueGreater>
      forward_queue, backward_queue;
  forward_distance[source] = 0.0;
  backward_distance[target] = 0.0;
  forward_queue.push({0.0, source});
  backward_queue.push({0.0, target});
  double best = kInfinity;
  std::size_t peak = no_child;
  bool overflow_seen = false;
  auto update_peak = [&](std::size_t node) {
    if (forward_distance[node] == kInfinity ||
        backward_distance[node] == kInfinity) {
      return;
    }
    const double candidate = forward_distance[node] + backward_distance[node];
    if (!std::isfinite(candidate)) {
      overflow_seen = true;
    } else if (candidate < best) {
      best = candidate;
      peak = node;
    }
  };
  auto discard_stale = [](auto& queue, const std::vector<double>& distance) {
    while (!queue.empty() &&
           queue.top().distance != distance[queue.top().node]) {
      queue.pop();
    }
  };

  while (true) {
    discard_stale(forward_queue, forward_distance);
    discard_stale(backward_queue, backward_distance);
    const bool expand_forward =
        !forward_queue.empty() &&
        (best == kInfinity || forward_queue.top().distance < best);
    const bool expand_backward =
        !backward_queue.empty() &&
        (best == kInfinity || backward_queue.top().distance < best);
    if (!expand_forward && !expand_backward) break;

    const bool take_forward =
        expand_forward &&
        (!expand_backward ||
         forward_queue.top().distance <= backward_queue.top().distance);
    if (take_forward) {
      const QueueItem current = forward_queue.top();
      forward_queue.pop();
      ++result.expanded;
      update_peak(current.node);
      for (std::size_t arc_index : upward_[current.node]) {
        const Arc& arc = arcs_[arc_index];
        const double edge_cost = arc_cost(arc);
        if (current.distance >
            std::numeric_limits<double>::max() - edge_cost) {
          overflow_seen = true;
          continue;
        }
        const double candidate = current.distance + edge_cost;
        if (!std::isfinite(candidate)) {
          overflow_seen = true;
          continue;
        }
        if (candidate < forward_distance[arc.v]) {
          forward_distance[arc.v] = candidate;
          forward_parent[arc.v] = current.node;
          forward_arc[arc.v] = arc_index;
          forward_queue.push({candidate, arc.v});
          update_peak(arc.v);
        }
      }
    } else {
      const QueueItem current = backward_queue.top();
      backward_queue.pop();
      ++result.expanded;
      update_peak(current.node);
      for (std::size_t arc_index : reverse_upward_[current.node]) {
        const Arc& arc = arcs_[arc_index];
        const double edge_cost = arc_cost(arc);
        if (current.distance >
            std::numeric_limits<double>::max() - edge_cost) {
          overflow_seen = true;
          continue;
        }
        const double candidate = current.distance + edge_cost;
        if (!std::isfinite(candidate)) {
          overflow_seen = true;
          continue;
        }
        if (candidate < backward_distance[arc.u]) {
          backward_distance[arc.u] = candidate;
          backward_next[arc.u] = current.node;
          backward_arc[arc.u] = arc_index;
          backward_queue.push({candidate, arc.u});
          update_peak(arc.u);
        }
      }
    }
  }

  if (peak == no_child) {
    if (overflow_seen) {
      throw std::overflow_error("hierarchy route cost overflow");
    }
    return result;
  }

  std::vector<std::size_t> route_arcs;
  std::size_t node = peak;
  while (node != source) {
    if (node == no_child || forward_parent[node] == no_child ||
        route_arcs.size() >= count) {
      throw std::logic_error("failed to reconstruct forward hierarchy path");
    }
    route_arcs.push_back(forward_arc[node]);
    node = forward_parent[node];
  }
  std::reverse(route_arcs.begin(), route_arcs.end());
  node = peak;
  while (node != target) {
    if (node == no_child || backward_next[node] == no_child ||
        route_arcs.size() >= count * 2) {
      throw std::logic_error("failed to reconstruct reverse hierarchy path");
    }
    route_arcs.push_back(backward_arc[node]);
    node = backward_next[node];
  }

  result.node_ids.push_back(source_id);
  std::vector<std::size_t> expansion;
  for (std::size_t route_arc : route_arcs) {
    expansion.push_back(route_arc);
    while (!expansion.empty()) {
      const std::size_t arc_index = expansion.back();
      expansion.pop_back();
      if (arc_index >= arcs_.size()) {
        throw std::logic_error("hierarchy path references a missing arc");
      }
      const Arc& arc = arcs_[arc_index];
      if (arc.left != no_child || arc.right != no_child) {
        if (arc.left == no_child || arc.right == no_child) {
          throw std::logic_error("shortcut has an incomplete unpacking record");
        }
        expansion.push_back(arc.right);
        expansion.push_back(arc.left);
        continue;
      }
      if (result.node_ids.back() != node_ids_[arc.u]) {
        throw std::logic_error("unpacked hierarchy path is discontinuous");
      }
      result.edge_ids.push_back(arc.id);
      result.node_ids.push_back(node_ids_[arc.v]);
      result.distance_m =
          checked_sum(result.distance_m, arc.distance, "route distance overflow");
      result.static_duration_s =
          checked_sum(result.static_duration_s, arc.duration,
                      "route duration overflow");
    }
  }
  if (result.node_ids.back() != target_id) {
    throw std::logic_error("unpacked hierarchy path has the wrong target");
  }
  result.status = "ok";
  return result;
}

}  // namespace geo_router
