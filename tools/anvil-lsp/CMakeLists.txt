# `anvil-lsp`, the language server. It is a front end user, not a second front end:
# everything it knows about Anvil comes from the compiler's libraries.
find_package(Threads REQUIRED)

add_executable(anvil-lsp
    analysis.cpp
    json.cpp
    keywords.cpp
    server.cpp)
target_link_libraries(anvil-lsp PRIVATE anvil_tool anvil_loader anvil_sema anvil_platform
                                        Threads::Threads)
set_target_properties(anvil-lsp PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
