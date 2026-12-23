# What a consumer does after `cmake --install`: find_package and link. Built by CI against the installed package.
cmake_minimum_required(VERSION 3.21)
project(pxs-core-package-test LANGUAGES CXX)
find_package(pxs-core REQUIRED)
add_executable(consumer consumer.cpp)
target_link_libraries(consumer PRIVATE pxs-core::osc pxs-core::dmx pxs-core::websocket pxs-core::midi pxs-core::feed pxs-core::value pxs-core::tree pxs-core::device pxs-core::timecode pxs-core::mdns pxs-core::oscquery pxs-core::c)
enable_testing()
add_test(NAME consumer COMMAND consumer)
if(TARGET pxs-core::net) # an install built with its own networking
    target_link_libraries(consumer PRIVATE pxs-core::net)
    # An application of apps/ and its test, from the installed headers and libraries alone
    add_executable(app_consumer ../dmx_console_test.cpp ../../apps/dmx_console/dmx_console.cpp)
    target_include_directories(app_consumer PRIVATE ../../apps)
    target_include_directories(app_consumer SYSTEM PRIVATE ../../third_party)
    target_link_libraries(app_consumer PRIVATE pxs-core::app pxs-core::dmx_net pxs-core::device pxs-core::midi_ports)
    add_test(NAME app_consumer COMMAND app_consumer)
endif()

# Compile and link without the compatibility target or any protocol libraries.
add_executable(model_consumer ../tree_model_test.cpp)
target_link_libraries(model_consumer PRIVATE pxs-core::tree_model)
add_test(NAME model_consumer COMMAND model_consumer)

include(../module_graph.cmake)
