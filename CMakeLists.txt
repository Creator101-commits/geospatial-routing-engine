cmake_minimum_required(VERSION 3.16)
project(geospatial_routing_engine VERSION 0.1.0 LANGUAGES CXX)

option(BUILD_PYTHON "Build the optional pybind11 Python module" OFF)
find_package(Threads REQUIRED)

add_library(geo_router src/graph.cpp src/hierarchy.cpp)
target_include_directories(geo_router PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(geo_router PUBLIC cxx_std_20)
target_link_libraries(geo_router PUBLIC Threads::Threads)
set_target_properties(geo_router PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(route_cli cli/main.cpp)
target_link_libraries(route_cli PRIVATE geo_router)

include(CTest)
if(BUILD_TESTING)
  add_executable(geo_router_tests tests/test_graph.cpp)
  target_link_libraries(geo_router_tests PRIVATE geo_router)
  add_test(NAME geo_router_tests COMMAND geo_router_tests)
endif()

if(BUILD_PYTHON)
  set(PYBIND11_FINDPYTHON ON)
  find_package(pybind11 CONFIG REQUIRED)
  pybind11_add_module(geo_router_python bindings/python.cpp)
  target_link_libraries(geo_router_python PRIVATE geo_router)
  set_target_properties(geo_router_python PROPERTIES OUTPUT_NAME geo_router)
  install(TARGETS geo_router_python LIBRARY DESTINATION . COMPONENT python
          RUNTIME DESTINATION . COMPONENT python)
endif()

include(GNUInstallDirs)
install(TARGETS geo_router ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS route_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
