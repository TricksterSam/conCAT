cmake_minimum_required(VERSION 3.16)
project(Replacer VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(pffft STATIC third_party/pffft/src/pffft.c third_party/pffft/src/pffft_common.c)
target_include_directories(pffft PUBLIC third_party/pffft/include/pffft PRIVATE third_party/pffft/src)
target_compile_definitions(pffft PRIVATE PFFFT_EXPORTS PFFFT_STATIC_DEFINE)
if(MSVC OR MINGW)
  target_compile_options(pffft PRIVATE -w /D_USE_MATH_DEFINES)
else()
  target_compile_options(pffft PRIVATE -w)
endif()
set_target_properties(pffft PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(replacer_core
    core/src/Decode.cpp
    core/src/Resample.cpp
    core/src/Features.cpp
    core/src/Onsets.cpp
    core/src/Pulse.cpp
    core/src/Analyzer.cpp
    core/src/Bank.cpp
    core/src/Engine.cpp
    core/src/Scanner.cpp
    core/src/Selection.cpp
    core/src/BankSet.cpp
    core/src/BankManager.cpp
    core/src/Database.cpp
    core/src/Relink.cpp)
target_include_directories(replacer_core PUBLIC core/include)
target_include_directories(replacer_core SYSTEM PRIVATE third_party/dr_libs)
target_link_libraries(replacer_core PUBLIC pffft Threads::Threads)
target_compile_options(replacer_core PRIVATE -Wall -Wextra)

option(REPLACER_BUILD_TOOLS "Build the CLI and the unit tests" ON)
if(REPLACER_BUILD_TOOLS)
add_executable(replacer_cli cli/main.cpp)
target_link_libraries(replacer_cli PRIVATE replacer_core)

enable_testing()
add_executable(replacer_tests tests/tests.cpp)
target_link_libraries(replacer_tests PRIVATE replacer_core)
add_test(NAME core COMMAND replacer_tests)
endif()
