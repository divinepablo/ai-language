# `anvil-repl`, started by `anvil repl`. Separate from `anvil` because it carries the
# whole LLVM backend to run code in-process.
add_library(anvil_repl STATIC
    session.cpp
    values.cpp)
target_include_directories(anvil_repl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(anvil_repl PUBLIC anvil_backend_llvm anvil_loader anvil_platform)

add_executable(anvil-repl main.cpp)
target_link_libraries(anvil-repl PRIVATE anvil_repl)
set_target_properties(anvil-repl PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
