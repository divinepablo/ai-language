# `anvil`, the everyday command: projects, tests, formatting, reference pages. It knows
# nothing about Anvil itself: it runs `anvilc1` to compile, and asks it about source
# (D-0046). anvil_tool is what it shares with the language server and the REPL.
add_library(anvil_tool STATIC
    compiler.cpp
    docs.cpp
    json.cpp
    manifest.cpp)
target_include_directories(anvil_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(anvil_tool PUBLIC anvil_diagnostics anvil_platform)

add_executable(anvil
    commands.cpp
    main.cpp)
target_link_libraries(anvil PRIVATE anvil_tool)
# Beside anvilc1, which is how it finds the compiler and the standard library.
set_target_properties(anvil PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
add_dependencies(anvil anvilc1)
