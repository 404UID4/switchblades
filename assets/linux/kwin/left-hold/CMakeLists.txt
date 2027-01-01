cmake_minimum_required(VERSION 3.25)
project(SwitchbladeLeftHold LANGUAGES CXX)

set(SWITCHBLADE_KWIN_VERSION "6.8.4" CACHE STRING "Exact version of the target KWin compositor")

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH "${ECM_MODULE_PATH}")
set(QT_MAJOR_VERSION 6)
include(KDEInstallDirs6)

find_package(Qt6 REQUIRED COMPONENTS DBus Widgets)
find_package(KWin ${SWITCHBLADE_KWIN_VERSION} EXACT REQUIRED CONFIG)

add_library(switchbladelefthold MODULE left_hold.cpp)
set_target_properties(switchbladelefthold PROPERTIES AUTOMOC ON PREFIX "")
target_compile_features(switchbladelefthold PRIVATE cxx_std_23)
target_link_libraries(switchbladelefthold PRIVATE KWin::kwin Qt6::DBus)

install(TARGETS switchbladelefthold LIBRARY DESTINATION "${KDE_INSTALL_PLUGINDIR}/kwin/effects/plugins")

option(BUILD_TESTING "Build the isolated subscriber identity and KWin seat tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    add_executable(switchblade-subscriber-identity-test subscriber_identity_test.cpp)
    target_compile_features(switchblade-subscriber-identity-test PRIVATE cxx_std_17)
    add_test(NAME left-hold-subscriber-identity COMMAND switchblade-subscriber-identity-test)
    set_tests_properties(left-hold-subscriber-identity PROPERTIES TIMEOUT 10)

    find_package(Wayland REQUIRED COMPONENTS Client)
    add_executable(switchblade-seat-test seat_test.cpp)
    target_compile_features(switchblade-seat-test PRIVATE cxx_std_23)
    target_link_libraries(switchblade-seat-test PRIVATE KWin::kwin Wayland::Client)
    add_test(NAME left-hold-seat COMMAND switchblade-seat-test)
    set_tests_properties(left-hold-seat PROPERTIES TIMEOUT 10)
endif()
