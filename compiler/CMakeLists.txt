# ---------------------------------------------------------------------------
# anvil_backend_llvm — the ONLY target allowed to include LLVM headers.
# Everything above the portability boundary (diagnostics/lexer/parser/ast/sema/
# mir/driver) must stay LLVM-free; see ARCHITECTURE.md invariant 1.
# ---------------------------------------------------------------------------
add_library(anvil_backend_llvm STATIC
    src/backend/llvm/llvm_backend.cpp)

target_include_directories(anvil_backend_llvm PUBLIC include)
target_include_directories(anvil_backend_llvm SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})

separate_arguments(ANVIL_LLVM_DEFINITIONS NATIVE_COMMAND "${LLVM_DEFINITIONS}")
target_compile_definitions(anvil_backend_llvm PRIVATE ${ANVIL_LLVM_DEFINITIONS})

# Phase 0 needs only version/host-triple queries. Codegen components (core,
# irreader, passes, native target) are added in Phase 4 with the real backend.
llvm_map_components_to_libnames(ANVIL_LLVM_LIBS support targetparser)
target_link_libraries(anvil_backend_llvm PRIVATE ${ANVIL_LLVM_LIBS})

# ---------------------------------------------------------------------------
# anvilc — the driver executable.
# ---------------------------------------------------------------------------
add_executable(anvilc
    src/driver/main.cpp)

target_link_libraries(anvilc PRIVATE anvil_backend_llvm)
