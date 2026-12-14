#include "geo_router/graph.hpp"
#include "geo_router/hierarchy.hpp"

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace py = pybind11;
using geo_router::RoadGraph;
using geo_router::Route;
using geo_router::Hierarchy;

PYBIND11_MODULE(geo_router, module) {
  module.doc() =
      "C++20 static road routing with Dijkstra, A*, bidirectional search, and contraction hierarchies.";

  py::class_<Route>(module, "Route")
      .def_readonly("status", &Route::status)
      .def_readonly("node_ids", &Route::node_ids)
      .def_readonly("edge_ids", &Route::edge_ids)
      .def_readonly("distance_m", &Route::distance_m)
      .def_readonly("static_duration_s", &Route::static_duration_s)
      .def_readonly("expanded", &Route::expanded);

  py::class_<RoadGraph>(module, "RoadGraph")
      .def_static(
          "load",
          [](const std::string& path, const std::string& layout) {
            py::gil_scoped_release release;
            return RoadGraph::load(path, layout);
          },
          py::arg("path"), py::arg("layout") = "csr")
      .def("save",
           [](const RoadGraph& graph, const std::string& path) {
             py::gil_scoped_release release;
             graph.save(path);
           },
           py::arg("path"))
      .def("route",
           [](const RoadGraph& graph, std::uint64_t source,
              std::uint64_t target, const std::string& algorithm,
              const std::string& weight) {
             py::gil_scoped_release release;
             return graph.route(source, target, algorithm, weight);
           },
           py::arg("source"), py::arg("target"),
           py::arg("algorithm") = "dijkstra", py::arg("weight") = "distance")
      .def("batch",
           [](const RoadGraph& graph,
              const std::vector<std::pair<std::uint64_t, std::uint64_t>>& pairs,
              const std::string& algorithm, const std::string& weight,
              std::size_t threads) {
             py::gil_scoped_release release;
             return graph.batch(pairs, algorithm, weight, threads);
           },
           py::arg("pairs"), py::arg("algorithm") = "dijkstra",
           py::arg("weight") = "distance", py::arg("threads") = 1)
      .def_property_readonly("version", &RoadGraph::version)
      .def_property_readonly("storage_bytes", &RoadGraph::storage_bytes)
      .def_property_readonly("heuristic_scale", &RoadGraph::heuristic_scale);

  py::class_<Hierarchy>(module, "Hierarchy")
      .def(py::init([](const RoadGraph& graph, const std::string& weight) {
             py::gil_scoped_release release;
             return Hierarchy(graph, weight);
           }),
           py::arg("graph"), py::arg("weight") = "distance")
      .def("route",
           [](const Hierarchy& hierarchy, std::uint64_t source,
              std::uint64_t target) {
             py::gil_scoped_release release;
             return hierarchy.route(source, target);
           },
           py::arg("source"), py::arg("target"))
      .def_property_readonly("shortcut_count", &Hierarchy::shortcut_count)
      .def_property_readonly("storage_bytes", &Hierarchy::storage_bytes);
}
