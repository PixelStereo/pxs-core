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
endif()

# Compile and link without the compatibility target or any protocol libraries.
add_executable(model_consumer ../tree_model_test.cpp)
target_link_libraries(model_consumer PRIVATE pxs-core::tree_model)
add_test(NAME model_consumer COMMAND model_consumer)

# A successful link alone would miss a new transitive dependency on a sibling layer.
function(check_layer target)
    get_target_property(links pxs-core::${target} INTERFACE_LINK_LIBRARIES)
    string(REGEX MATCHALL "pxs-core::[a-zA-Z0-9_]+" modules "${links}")
    foreach(module IN LISTS modules)
        if(NOT module IN_LIST ARGN)
            message(FATAL_ERROR "${target} unexpectedly depends on ${module}")
        endif()
    endforeach()
endfunction()
check_layer(tree_model pxs-core::value)
check_layer(tree_osc pxs-core::tree_model pxs-core::osc)
check_layer(show_control pxs-core::tree_model pxs-core::feed pxs-core::timeline)
