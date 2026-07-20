# Vendored Catch2 v3 (amalgamated; see D-0004). Provides its own main().
add_library(catch2 STATIC vendor/catch2/catch_amalgamated.cpp)
target_include_directories(catch2 SYSTEM PUBLIC vendor/catch2)

add_executable(anvil_unit_tests
    unit/smoke_test.cpp
    unit/diagnostics_test.cpp
    unit/lexer_test.cpp
    unit/parser_test.cpp
    unit/sema_test.cpp)

target_link_libraries(anvil_unit_tests PRIVATE catch2 anvil_backend_llvm anvil_parser
                                               anvil_sema)

add_test(NAME unit_tests COMMAND anvil_unit_tests)
