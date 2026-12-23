# Whole applications on pxs-core alone, small enough to read and real enough to use: each is a library (what it does) and a thin program
# (its command line). The tests run the libraries, so that what is tested is what an application does with pxs-core.
function(pxs_core_app name)
    cmake_parse_arguments(A "" "" "LINKS" ${ARGN})
    add_library(pxs_app_${name} STATIC ${name}/${name}.cpp ${name}/${name}.h)
    target_link_libraries(pxs_app_${name} PUBLIC pxs-core::app ${A_LINKS})
    target_include_directories(pxs_app_${name} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_include_directories(pxs_app_${name} SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
    pxs_core_harden(pxs_app_${name})
    string(REPLACE "_" "-" program ${name})
    add_executable(pxs-${program} ${name}/main.cpp)
    target_link_libraries(pxs-${program} PRIVATE pxs_app_${name})
    pxs_core_harden(pxs-${program})
endfunction()

pxs_core_app(timecode_server LINKS pxs-core::timecode pxs-core::midi_ports)
pxs_core_app(dmx_console LINKS pxs-core::dmx_net pxs-core::device pxs-core::midi_ports)
pxs_core_app(cue_player LINKS pxs-core::sequence pxs_app_timecode_server)
