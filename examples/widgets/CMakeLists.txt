find_package(SDL3 REQUIRED CONFIG)
find_package(PkgConfig REQUIRED)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)

add_executable(pxs_example_widgets main.cpp gallery.cpp gallery.h cairo_painter.cpp cairo_painter.h)
target_link_libraries(pxs_example_widgets PRIVATE pxs-core::ui SDL3::SDL3 PkgConfig::CAIRO)
pxs_core_harden(pxs_example_widgets)
