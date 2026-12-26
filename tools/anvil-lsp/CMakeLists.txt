# `anvil-lsp`, the language server. Everything it knows about Anvil it asks `anvilc1`
# (D-0046).
find_package(Threads REQUIRED)

add_executable(anvil-lsp
    analysis.cpp
    buffers.cpp
    keywords.cpp
    server.cpp)
target_link_libraries(anvil-lsp PRIVATE anvil_tool Threads::Threads)
set_target_properties(anvil-lsp PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
add_dependencies(anvil-lsp anvilc1)
