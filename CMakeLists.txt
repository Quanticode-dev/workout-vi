cmake_minimum_required(VERSION 3.24)
project(WorkoutVI VERSION 0.1.0 LANGUAGES CXX)

option(WVI_BUILD_TESTS "Build the tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
# No runtime DLLs to install next to the game.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MINGW)
    add_link_options(-static)
endif()

find_package(Threads REQUIRED)

file(GLOB WEB_FILES CONFIGURE_DEPENDS web/*)
set(ASSETS_CPP "${CMAKE_CURRENT_BINARY_DIR}/assets.cpp")
add_custom_command(
    OUTPUT "${ASSETS_CPP}"
    COMMAND ${CMAKE_COMMAND} "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${ASSETS_CPP}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS ${WEB_FILES} data/exercises.json cmake/embed.cmake
    VERBATIM)

add_library(wvi_core STATIC src/app.cpp src/server.cpp "${ASSETS_CPP}")
target_include_directories(wvi_core PUBLIC src)
target_include_directories(wvi_core SYSTEM PUBLIC third_party third_party/httplib)
target_link_libraries(wvi_core PUBLIC Threads::Threads)
if(WIN32)
    target_compile_definitions(wvi_core PUBLIC _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(wvi_core PUBLIC ws2_32)
endif()

add_library(workout-vi MODULE src/plugin.cpp)
target_include_directories(workout-vi SYSTEM PRIVATE third_party/vise)
target_compile_definitions(workout-vi PRIVATE WVI_VERSION="${PROJECT_VERSION}")
target_link_libraries(workout-vi PRIVATE wvi_core)
if(WIN32)
    set_target_properties(workout-vi PROPERTIES PREFIX "" SUFFIX ".asi")
else()
    set_target_properties(workout-vi PROPERTIES PREFIX "" SUFFIX ".so")
endif()

add_executable(workout-vi-sim src/simulator.cpp)
target_link_libraries(workout-vi-sim PRIVATE wvi_core)

set(targets wvi_core workout-vi workout-vi-sim)

if(WVI_BUILD_TESTS)
    enable_testing()
    add_executable(app_tests tests/app_tests.cpp)
    target_link_libraries(app_tests PRIVATE wvi_core)
    add_test(NAME app COMMAND app_tests)

    # Loads the real plugin into a fake VISE host.
    add_executable(plugin_tests tests/plugin_tests.cpp)
    target_include_directories(plugin_tests SYSTEM PRIVATE third_party/vise)
    target_link_libraries(plugin_tests PRIVATE wvi_core ${CMAKE_DL_LIBS})
    add_test(NAME plugin COMMAND plugin_tests "$<TARGET_FILE:workout-vi>")
    list(APPEND targets app_tests plugin_tests)
endif()

foreach(target IN LISTS targets)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8 /bigobj)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()
