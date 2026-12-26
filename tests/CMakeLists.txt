# Vendored Catch2 v3 (amalgamated; see D-0004). Provides its own main().
add_library(catch2 STATIC vendor/catch2/catch_amalgamated.cpp)
target_include_directories(catch2 SYSTEM PUBLIC vendor/catch2)

add_executable(anvil_unit_tests
    unit/smoke_test.cpp
    unit/diagnostics_test.cpp
    unit/lexer_test.cpp
    unit/parser_test.cpp
    unit/sema_test.cpp
    unit/mir_test.cpp
    unit/tool_test.cpp)

target_link_libraries(anvil_unit_tests PRIVATE catch2 anvil_backend_llvm anvil_parser
                                               anvil_sema anvil_mir anvil_tool)

add_test(NAME unit_tests COMMAND anvil_unit_tests)

# ---------------------------------------------------------------------------
# Golden end-to-end tests: compile each .anv with anvilc, run it, and compare
# stdout/exit code against the expectations embedded in its comments.
# ---------------------------------------------------------------------------
find_package(Python3 COMPONENTS Interpreter)

if(Python3_Interpreter_FOUND)
    file(GLOB ANVIL_GOLDEN_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/golden/*.anv")

    # Stage 0 is frozen (D-0052), so it does not get the programs that say they are newer.
    set(ANVIL_STAGE0_GOLDEN_TESTS "")
    foreach(golden_test IN LISTS ANVIL_GOLDEN_TESTS)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${golden_test}")
        file(STRINGS "${golden_test}" golden_is_newer REGEX "^# after-freeze")
        if(NOT golden_is_newer)
            list(APPEND ANVIL_STAGE0_GOLDEN_TESTS "${golden_test}")
        endif()
    endforeach()

    # Phase 8: the compiler built by itself is the same compiler (D-0043). This
    # builds Stages 1 to 3 and puts Stage 2 next to anvilc, where it looks for its
    # code generator. The stage2.* tests need it, so ctest runs this before any of
    # them, and does not run them if it fails.
    set(ANVIL_STAGE2 "${CMAKE_BINARY_DIR}/compiler/anvilc2${CMAKE_EXECUTABLE_SUFFIX}")
    add_test(NAME bootstrap.stages
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/bootstrap_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --snapshot "${ANVIL_SNAPSHOT}"
                     --stage1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/bootstrap"
                     --install "${ANVIL_STAGE2}")
    set_tests_properties(bootstrap.stages PROPERTIES FIXTURES_SETUP stage2)

    # The snapshot is what the one before it makes of the source (D-0052). Skipped
    # where there is no Git history, except on GitHub.
    add_test(NAME bootstrap.snapshot
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_SOURCE_DIR}/tools/snapshot.py" check
                     --anvilc $<TARGET_FILE:anvilc>
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/snapshot")
    set_tests_properties(bootstrap.snapshot PROPERTIES SKIP_RETURN_CODE 77)

    # The suite runs against three compilers: `<test>` is Stage 0, `stage1.<test>`
    # the self-hosted compiler built by its snapshot (D-0052) and `stage2.<test>` the one
    # built by Stage 1, with identical expectations. The C++ unit tests are Stage 0's
    # alone, and stage1.unit.* and *.recorded the self-hosted compiler's.
    set(ANVIL_COMPILERS "$<TARGET_FILE:anvilc>" "${ANVIL_STAGE1}" "${ANVIL_STAGE2}")
    set(ANVIL_PREFIXES "" "stage1." "stage2.")
    foreach(anvil_compiler prefix IN ZIP_LISTS ANVIL_COMPILERS ANVIL_PREFIXES)
        set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/${prefix}")

        set(golden_tests "${ANVIL_GOLDEN_TESTS}")
        if(NOT prefix)
            set(golden_tests "${ANVIL_STAGE0_GOLDEN_TESTS}")
        endif()
        foreach(golden_test IN LISTS golden_tests)
            get_filename_component(golden_name "${golden_test}" NAME_WE)
            add_test(NAME "${prefix}golden.${golden_name}"
                     COMMAND ${Python3_EXECUTABLE}
                             "${CMAKE_CURRENT_SOURCE_DIR}/golden/run_golden.py"
                             --anvilc "${anvil_compiler}"
                             --workdir "${work_dir}golden/${golden_name}"
                             "${golden_test}")
            # Debug builds must not change what a correct program does.
            add_test(NAME "${prefix}golden_debug.${golden_name}"
                     COMMAND ${Python3_EXECUTABLE}
                             "${CMAKE_CURRENT_SOURCE_DIR}/golden/run_golden.py"
                             --anvilc "${anvil_compiler}"
                             --workdir "${work_dir}golden_debug/${golden_name}"
                             "${golden_test}" --flags=-g --flags=--checks)
        endforeach()

        # Located panics and debug info; uses gdb or lldb when there is one.
        add_test(NAME "${prefix}driver.debug"
                 COMMAND ${Python3_EXECUTABLE}
                         "${CMAKE_CURRENT_SOURCE_DIR}/driver/debug_test.py"
                         --anvilc "${anvil_compiler}"
                         --workdir "${work_dir}debug")

        # The machine-readable diagnostics interface the language server rides on.
        add_test(NAME "${prefix}driver.check_json"
                 COMMAND ${Python3_EXECUTABLE}
                         "${CMAKE_CURRENT_SOURCE_DIR}/driver/check_json_test.py"
                         --anvilc "${anvil_compiler}"
                         --golden "${CMAKE_CURRENT_SOURCE_DIR}/golden"
                         --workdir "${work_dir}driver")

        # The output that is on record for the self-hosted compiler. Stage 0 spells
        # floats differently, and has bootstrap.* to keep the two in step.
        if(prefix)
            add_test(NAME "${prefix}recorded"
                     COMMAND ${Python3_EXECUTABLE}
                             "${CMAKE_CURRENT_SOURCE_DIR}/stage1/recorded_test.py"
                             --anvilc "${anvil_compiler}"
                             --root "${CMAKE_SOURCE_DIR}"
                             --workdir "${work_dir}recorded")
        endif()

        # Every Anvil example in the documentation must still compile, and print what
        # it says, so it cannot rot silently as the language changes.
        foreach(document README.md LANGUAGE_REFERENCE.md DECISIONS.md docs/GUIDE.md
                docs/TOUR.md docs/COMING_FROM_C.md docs/FIRST_PROJECT.md docs/TESTING.md
                docs/DEBUGGING.md docs/CROSS_COMPILING.md docs/C_INTEROP.md
                www/content/index.mdx)
            get_filename_component(document_name "${document}" NAME_WE)
            string(TOLOWER "${document_name}" document_name)
            add_test(NAME "${prefix}docs.${document_name}_examples"
                     COMMAND ${Python3_EXECUTABLE}
                             "${CMAKE_CURRENT_SOURCE_DIR}/docs/guide_examples_test.py"
                             --anvilc "${anvil_compiler}"
                             --guide "${CMAKE_SOURCE_DIR}/${document}"
                             --workdir "${work_dir}docs/${document_name}")
        endforeach()
    endforeach()

    # Unit tests of the self-hosted compiler, written in Anvil and built by it.
    file(GLOB ANVIL_STAGE1_TESTS CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/stage1/*_test.anv")
    foreach(stage1_test IN LISTS ANVIL_STAGE1_TESTS)
        get_filename_component(stage1_test_file "${stage1_test}" NAME_WE)
        string(REGEX REPLACE "_test$" "" stage1_test_name "${stage1_test_file}")
        add_test(NAME "stage1.unit.${stage1_test_name}"
                 COMMAND ${Python3_EXECUTABLE}
                         "${CMAKE_CURRENT_SOURCE_DIR}/stage1/unit_test.py"
                         --anvil $<TARGET_FILE:anvil>
                         --root "${CMAKE_SOURCE_DIR}"
                         --platform "${ANVIL_STAGE1_PLATFORM_DIR}"
                         --workdir "${CMAKE_CURRENT_BINARY_DIR}/stage1.unit/${stage1_test_name}"
                         "${stage1_test_file}")
    endforeach()

    # Architectural guards: no LLVM header may appear outside backend/llvm/, and nothing
    # of the C++ front end in the tools.
    add_test(NAME layering
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_SOURCE_DIR}/tools/check_layering.py"
                     "${CMAKE_SOURCE_DIR}")

    # Error codes: each explanation's examples must behave as described, and
    # DIAGNOSTICS.md must list exactly the codes the compiler has.
    add_test(NAME driver.explain
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/driver/explain_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --registry "${CMAKE_SOURCE_DIR}/DIAGNOSTICS.md"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/explain")

    # The command reference has every command and option that the programs' own help has.
    add_test(NAME docs.cli_reference
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/docs/cli_reference_test.py"
                     --anvil $<TARGET_FILE:anvil>
                     --anvilc $<TARGET_FILE:anvilc>
                     --reference "${CMAKE_SOURCE_DIR}/docs/CLI.md")

    if(NOT WIN32)
        add_test(NAME tool.repl
                 COMMAND ${Python3_EXECUTABLE}
                         "${CMAKE_CURRENT_SOURCE_DIR}/tool/repl_test.py"
                         --anvil $<TARGET_FILE:anvil>
                         --workdir "${CMAKE_CURRENT_BINARY_DIR}/repl")
    endif()

    # What the tools know about Anvil they ask the compiler (D-0046): the formatter's
    # rules, the answers to the other questions, and that there always is an answer.
    add_test(NAME tool.query
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/tool/query_test.py"
                     --anvilc1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/query")

    # The `anvil` command, end to end, and the formatter over every source here.
    add_test(NAME tool.anvil
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/tool/anvil_tool_test.py"
                     --anvil $<TARGET_FILE:anvil>
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/tool")
    add_test(NAME tool.fmt_sources
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/tool/fmt_sources_test.py"
                     --anvil $<TARGET_FILE:anvil>
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/fmt_sources")

    # Phase 7: the self-hosted front end must agree with the C++ one - same
    # tokens, ASTs, types and MIR - on every source in the tree.
    add_test(NAME bootstrap.stage1_diff
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/stage1_diff_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --stage1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --platform "${ANVIL_STAGE1_PLATFORM_DIR}")

    # ... and must reject the same programs in the same words.
    add_test(NAME bootstrap.diagnostics
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/diagnostics_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --stage1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/diagnostics")

    # ... and must add the same checks and debug info when asked to (D-0044).
    add_test(NAME bootstrap.flags
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/flags_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --stage1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --platform "${ANVIL_STAGE1_PLATFORM_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/flags")

    # That the binary the stage1.* tests run really is Stage 1, and its driver.
    add_test(NAME bootstrap.stage1_driver
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/stage1_driver_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --stage1 "${ANVIL_STAGE1}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/stage1 driver")

    # Both again for Stage 2, whose diagnostics are compared with Stage 1's, on
    # other mutants than above.
    add_test(NAME stage2.diagnostics
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/diagnostics_test.py"
                     --anvilc "${ANVIL_STAGE1}"
                     --stage1 "${ANVIL_STAGE2}"
                     --names stage1,stage2
                     --mutants 100 --seed 8
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/stage2.diagnostics")
    add_test(NAME stage2.driver
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/stage1_driver_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --stage1 "${ANVIL_STAGE2}"
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/stage2 driver")

    # Phase 7: MIR text has to be a real serialization, because that is how the
    # self-hosted front end reaches the backend. Round-trip plus behaviour.
    add_test(NAME bootstrap.mir_roundtrip
             COMMAND ${Python3_EXECUTABLE}
                     "${CMAKE_CURRENT_SOURCE_DIR}/bootstrap/mir_roundtrip_test.py"
                     --anvilc $<TARGET_FILE:anvilc>
                     --root "${CMAKE_SOURCE_DIR}"
                     --workdir "${CMAKE_CURRENT_BINARY_DIR}/mir_roundtrip"
                     --platform "${ANVIL_STAGE1_PLATFORM_DIR}")

    # ---------------------------------------------------------------------
    # Cross-compilation (Phase 6 DoD): one source built for the host and for
    # wasm32, both run, both required to agree. Needs Node to execute the
    # wasm module and wasm-ld to link it; skipped with a warning otherwise so
    # the suite still runs on machines without them.
    # ---------------------------------------------------------------------
    find_program(ANVIL_NODE_EXECUTABLE NAMES node)
    find_program(ANVIL_WASM_LD_EXECUTABLE NAMES wasm-ld)

    if(ANVIL_NODE_EXECUTABLE)
        # The language server, spoken to as an editor would.
        add_test(NAME tool.lsp
                 COMMAND "${ANVIL_NODE_EXECUTABLE}"
                         "${CMAKE_CURRENT_SOURCE_DIR}/tool/lsp_test.mjs"
                         $<TARGET_FILE:anvil-lsp>)
    endif()

    if(ANVIL_NODE_EXECUTABLE AND ANVIL_WASM_LD_EXECUTABLE)
        add_test(NAME tool.playground
                 COMMAND "${ANVIL_NODE_EXECUTABLE}"
                         "${CMAKE_CURRENT_SOURCE_DIR}/tool/playground_test.mjs"
                         "${Python3_EXECUTABLE}" "${ANVIL_STAGE1}")
        # The website's playground: the compiler itself in the browser, without LLVM.
        add_test(NAME tool.browser_compiler
                 COMMAND "${ANVIL_NODE_EXECUTABLE}"
                         "${CMAKE_CURRENT_SOURCE_DIR}/tool/browser_compiler_test.mjs"
                         "${ANVIL_STAGE1}" "${CMAKE_CURRENT_BINARY_DIR}/browser_compiler")
        file(GLOB ANVIL_CROSS_TESTS CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/cross/*.anv")
        foreach(cross_test IN LISTS ANVIL_CROSS_TESTS)
            get_filename_component(cross_name "${cross_test}" NAME_WE)
            foreach(anvil_compiler prefix IN ZIP_LISTS ANVIL_COMPILERS ANVIL_PREFIXES)
                add_test(NAME "${prefix}cross.${cross_name}"
                         COMMAND ${Python3_EXECUTABLE}
                                 "${CMAKE_CURRENT_SOURCE_DIR}/cross/run_cross.py"
                                 --anvilc "${anvil_compiler}"
                                 --node "${ANVIL_NODE_EXECUTABLE}"
                                 --workdir "${CMAKE_CURRENT_BINARY_DIR}/${prefix}cross/${cross_name}"
                                 "${cross_test}")
            endforeach()
        endforeach()
    else()
        message(WARNING "node and/or wasm-ld not found: cross-compilation tests disabled")
    endif()

    get_property(anvil_tests DIRECTORY PROPERTY TESTS)
    list(FILTER anvil_tests INCLUDE REGEX "^stage2\\.")
    set_tests_properties(${anvil_tests} PROPERTIES FIXTURES_REQUIRED stage2)
else()
    message(WARNING "Python3 not found: golden end-to-end tests are disabled")
endif()
