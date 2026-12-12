cmake_minimum_required(VERSION 3.16)
project(qtwm VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets)
find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)

add_executable(qtwm src/main.cpp src/frame_styles.cpp)
target_link_libraries(qtwm PRIVATE Qt6::Widgets PkgConfig::XCB)
target_compile_definitions(qtwm PRIVATE QTWM_VERSION="${PROJECT_VERSION}")

# Optional system install: binary, session wrapper, and a login-screen session entry.
#   cmake --install build --prefix /usr/local
include(GNUInstallDirs)
install(TARGETS qtwm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS scripts/qtwm-session scripts/qtwm-gtk-theme DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/qtwm.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/xsessions)
