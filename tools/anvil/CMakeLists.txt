# `anvil`, the everyday command: projects, tests, formatting, reference pages. It uses the compiler's
# own front-end libraries to read source and runs the `anvilc` next to it to compile.
add_library(anvil_tool STATIC
    manifest.cpp
    docs.cpp
    format.cpp)
target_include_directories(anvil_tool PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(anvil_tool PUBLIC anvil_parser anvil_platform)

add_executable(anvil
    commands.cpp
    main.cpp)
target_link_libraries(anvil PRIVATE anvil_tool anvil_loader)
# Beside anvilc, which is how it finds the compiler and the standard library.
set_target_properties(anvil PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
add_dependencies(anvil anvilc)
