cmake_minimum_required(VERSION 3.20)
project(tobii_first_person_vise LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Path to a VISE source checkout (https://github.com/letilav0/VISE, tag v0.6.2).
set(VISE_ROOT "" CACHE PATH "VISE source checkout")
option(TFP_TESTS_ONLY "Build only the platform-free unit tests" OFF)

add_executable(tfp_tests tests/look_math_test.cpp src/config.cpp src/settings_menu.cpp)
target_include_directories(tfp_tests PRIVATE src)

if(TFP_TESTS_ONLY)
    if(EXISTS "${VISE_ROOT}/sdk/include/vise.hpp" AND NOT WIN32)
        # Runs the real plugin code against a fake VISE host and fake camera.
        add_executable(tfp_fake_host_test tests/fake_host_test.cpp src/plugin.cpp src/config.cpp src/trackers.cpp src/settings_menu.cpp src/pad_input.cpp src/menu_window.cpp)
        target_include_directories(tfp_fake_host_test PRIVATE src "${VISE_ROOT}/sdk/include")
        target_compile_definitions(tfp_fake_host_test PRIVATE TFP_TEST_HOOKS)
        find_package(Threads REQUIRED)
        target_link_libraries(tfp_fake_host_test PRIVATE Threads::Threads)
    endif()
    return()
endif()

if(NOT EXISTS "${VISE_ROOT}/sdk/include/vise.hpp")
    message(FATAL_ERROR "Set -DVISE_ROOT=<VISE checkout> (needs sdk/include/vise.hpp)")
endif()

add_library(tobii-first-person MODULE src/plugin.cpp src/config.cpp src/trackers.cpp src/settings_menu.cpp src/pad_input.cpp src/menu_window.cpp)
target_include_directories(tobii-first-person PRIVATE src "${VISE_ROOT}/sdk/include")
set_target_properties(tobii-first-person PROPERTIES PREFIX "" SUFFIX ".asi"
    OUTPUT_NAME "tobii-first-person")
if(WIN32)
    target_link_libraries(tobii-first-person PRIVATE ws2_32 user32 hid setupapi)
endif()
if(MSVC)
    target_compile_options(tobii-first-person PRIVATE /W4 /permissive- /EHsc)
    set_property(TARGET tobii-first-person PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
elseif(MINGW)
    target_compile_options(tobii-first-person PRIVATE -Wall -Wextra)
    target_link_options(tobii-first-person PRIVATE -static -static-libgcc -static-libstdc++)
endif()
