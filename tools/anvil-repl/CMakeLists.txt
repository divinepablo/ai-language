# `anvil-repl`, started by `anvil repl`. Separate from `anvil` because it carries the
# whole LLVM backend to run code in-process. `anvilc1` reads the code (D-0046); only its
# MIR comes in here.
add_executable(anvil-repl
    main.cpp
    session.cpp
    types.cpp
    values.cpp)
target_link_libraries(anvil-repl PRIVATE anvil_tool anvil_backend_llvm)
set_target_properties(anvil-repl PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:anvilc>)
add_dependencies(anvil-repl anvilc1)
