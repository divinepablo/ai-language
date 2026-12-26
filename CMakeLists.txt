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

# On macOS, LLVM's CMake files look for libedit, which takes a C compiler.
if(APPLE)
    enable_language(C)
endif()
find_package(LLVM 22.1 REQUIRED CONFIG)
message(STATUS "Building against LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR})")

# The macOS release's libraries hold LLVM bitcode, not machine code, and Apple's linker
# reads only the bitcode of its own, older LLVM. The release's linker reads it. The bitcode
# has been optimized already, and doing it again takes many minutes, so the linker only
# generates code. Programs share the result through the cache.
if(APPLE AND EXISTS "${LLVM_TOOLS_BINARY_DIR}/ld64.lld")
    add_link_options("--ld-path=${LLVM_TOOLS_BINARY_DIR}/ld64.lld"
                     "LINKER:--lto-O0,--lto-CGO2"
                     "LINKER:-cache_path_lto,${CMAKE_BINARY_DIR}/lto-cache")
endif()

# The official LLVM Windows release bakes the absolute path of the DIA SDK from
# the machine that built it (a VS 2022 Enterprise install) into
# LLVMDebugInfoPDB's link interface. On any other machine that path does not
# exist and the link fails. Repoint it at the local DIA SDK, or drop it if this
# host has none (see D-0014).
if(WIN32)
    find_library(ANVIL_DIAGUIDS_LIB diaguids
        PATHS
            "$ENV{VSINSTALLDIR}/DIA SDK/lib/amd64"
            "$ENV{VSINSTALLDIR}/DIA SDK/lib"
        NO_DEFAULT_PATH)
    foreach(llvm_lib IN LISTS LLVM_AVAILABLE_LIBS)
        if(NOT TARGET ${llvm_lib})
            continue()
        endif()
        get_target_property(interface_libs ${llvm_lib} INTERFACE_LINK_LIBRARIES)
        if(NOT interface_libs)
            continue()
        endif()
        set(fixed_libs "")
        set(changed FALSE)
        foreach(entry IN LISTS interface_libs)
            if(entry MATCHES "diaguids\\.lib$" AND NOT EXISTS "${entry}")
                set(changed TRUE)
                if(ANVIL_DIAGUIDS_LIB)
                    list(APPEND fixed_libs "${ANVIL_DIAGUIDS_LIB}")
                endif()
            else()
                list(APPEND fixed_libs "${entry}")
            endif()
        endforeach()
        if(changed)
            set_target_properties(${llvm_lib} PROPERTIES
                INTERFACE_LINK_LIBRARIES "${fixed_libs}")
            message(STATUS "Retargeted stale DIA SDK path in ${llvm_lib} -> "
                           "${ANVIL_DIAGUIDS_LIB}")
        endif()
    endforeach()
endif()

enable_testing()

add_subdirectory(compiler)
add_subdirectory(tools/anvil)
add_subdirectory(tools/anvil-lsp)
add_subdirectory(tools/anvil-repl)
add_subdirectory(self-host)
add_subdirectory(tests)
