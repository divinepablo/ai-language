# ---------------------------------------------------------------------------
# Frontend stage libraries. Each stage is its own static library so the
# dependency direction (ARCHITECTURE.md invariant 1) is enforced by the link
# graph: diagnostics <- lexer <- parser <- sema <- mir. All LLVM-free.
# ---------------------------------------------------------------------------
add_library(anvil_diagnostics STATIC
    src/diagnostics/source_manager.cpp
    src/diagnostics/diagnostics.cpp
    src/diagnostics/codes.cpp)
target_include_directories(anvil_diagnostics PUBLIC include)

add_library(anvil_lexer STATIC
    src/lexer/token.cpp
    src/lexer/lexer.cpp)
target_link_libraries(anvil_lexer PUBLIC anvil_diagnostics)

add_library(anvil_ast STATIC
    src/ast/print.cpp)
target_link_libraries(anvil_ast PUBLIC anvil_lexer)

add_library(anvil_parser STATIC
    src/parser/parser.cpp)
target_link_libraries(anvil_parser PUBLIC anvil_ast)

add_library(anvil_sema STATIC
    src/sema/type.cpp
    src/sema/sema.cpp)
target_link_libraries(anvil_sema PUBLIC anvil_ast)

add_library(anvil_mir STATIC
    src/mir/lower.cpp
    src/mir/parse.cpp
    src/mir/print.cpp)
target_link_libraries(anvil_mir PUBLIC anvil_sema)

# OS-specific behavior is confined to this library.
add_library(anvil_platform STATIC
    src/platform/platform.cpp)
target_include_directories(anvil_platform PUBLIC include)

# Finds and parses a program's modules; used by the driver and by every tool.
add_library(anvil_loader STATIC
    src/loader/module_loader.cpp)
target_link_libraries(anvil_loader PUBLIC anvil_parser PRIVATE anvil_platform)

# ---------------------------------------------------------------------------
# anvil_backend_llvm — the ONLY target allowed to include LLVM headers.
# Everything above the portability boundary (diagnostics/lexer/parser/ast/sema/
# mir/driver) must stay LLVM-free; see ARCHITECTURE.md invariant 1.
# ---------------------------------------------------------------------------
add_library(anvil_backend_llvm STATIC
    src/backend/llvm/debug_info.cpp
    src/backend/llvm/jit.cpp
    src/backend/llvm/llvm_backend.cpp)

target_include_directories(anvil_backend_llvm PUBLIC include)
target_include_directories(anvil_backend_llvm SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_link_libraries(anvil_backend_llvm PUBLIC anvil_mir)

separate_arguments(ANVIL_LLVM_DEFINITIONS NATIVE_COMMAND "${LLVM_DEFINITIONS}")
target_compile_definitions(anvil_backend_llvm PRIVATE ${ANVIL_LLVM_DEFINITIONS})

# All targets are linked in (not just `native`) so --target= cross-compilation
# works without rebuilding: AArch64/ARM/X86/BPF/WebAssembly/RISCV/NVPTX. The
# AllTargets* names are pseudo-components expanded by LLVM-Config.cmake and are
# case-sensitive.
llvm_map_components_to_libnames(ANVIL_LLVM_LIBS
    core support targetparser passes analysis codegen target orcjit nativecodegen
    AllTargetsCodeGens AllTargetsAsmParsers AllTargetsDescs AllTargetsInfos)
target_link_libraries(anvil_backend_llvm PRIVATE ${ANVIL_LLVM_LIBS})

# ---------------------------------------------------------------------------
# anvilc — the driver executable.
# ---------------------------------------------------------------------------
add_executable(anvilc
    src/driver/main.cpp)

target_link_libraries(anvilc PRIVATE anvil_backend_llvm anvil_loader anvil_platform)
