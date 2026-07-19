cmake_minimum_required(VERSION 3.21)

project(anvil
    VERSION 0.1.0
    DESCRIPTION "Anvil systems programming language — Stage 0 compiler"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# The pinned LLVM release libraries are built with the static CRT (/MT), without RTTI
# and without exceptions (D-0003). Match the CRT and disable RTTI project-wide so the
# backend links cleanly; /EHsc stays on, but compiler code must not throw.
if(MSVC) # true for both cl and clang-cl
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
    add_compile_options(/GR-)
else()
    add_compile_options(-fno-rtti)
endif()

find_package(LLVM 22.1 REQUIRED CONFIG)
message(STATUS "Building against LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR})")

enable_testing()

add_subdirectory(compiler)
add_subdirectory(tests)
