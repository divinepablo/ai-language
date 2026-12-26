# ---------------------------------------------------------------------------
# anvilc1 — the Stage 1 compiler: the Anvil sources here, built by the snapshot of an
# earlier version of them in snapshot/ (D-0052). Both land next to anvilc, which is
# where they look for their code generator (D-0038).
#
# An error in a source here that `anvilc1` itself accepts means that the snapshot is
# too old for it; see tools/snapshot.py.
# ---------------------------------------------------------------------------
if(WIN32)
    set(ANVIL_STAGE1_PLATFORM windows)
elseif(APPLE)
    set(ANVIL_STAGE1_PLATFORM macos)
else()
    set(ANVIL_STAGE1_PLATFORM posix)
endif()
set(ANVIL_STAGE1_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/platform/${ANVIL_STAGE1_PLATFORM}")
set(ANVIL_STAGE1 "${CMAKE_BINARY_DIR}/compiler/anvilc1${CMAKE_EXECUTABLE_SUFFIX}")
set(ANVIL_SNAPSHOT "${CMAKE_BINARY_DIR}/compiler/anvilc-snapshot${CMAKE_EXECUTABLE_SUFFIX}")
set(ANVIL_SNAPSHOT_MIR "${CMAKE_CURRENT_SOURCE_DIR}/snapshot/${ANVIL_STAGE1_PLATFORM}.mir")

file(GLOB_RECURSE ANVIL_STAGE1_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.anv"
     "${CMAKE_SOURCE_DIR}/stdlib/*.anv")

# Without optimization: it takes a tenth of the time, and this compiler runs once.
add_custom_command(
    OUTPUT "${ANVIL_SNAPSHOT}"
    COMMAND $<TARGET_FILE:anvilc> --from-mir -O0 "${ANVIL_SNAPSHOT_MIR}" -o "${ANVIL_SNAPSHOT}"
    DEPENDS anvilc "${ANVIL_SNAPSHOT_MIR}"
    COMMENT "Building the snapshot of the Anvil compiler"
    VERBATIM)

add_custom_command(
    OUTPUT "${ANVIL_STAGE1}"
    COMMAND ${CMAKE_COMMAND} -E env "ANVIL_PATH=${ANVIL_STAGE1_PLATFORM_DIR}"
            "${ANVIL_SNAPSHOT}" -O2 "${CMAKE_CURRENT_SOURCE_DIR}/main.anv"
            -o "${ANVIL_STAGE1}" --keep-temps # bootstrap_test.py wants the object file
    BYPRODUCTS "${CMAKE_BINARY_DIR}/compiler/anvilc1.o"
    DEPENDS anvilc "${ANVIL_SNAPSHOT}" ${ANVIL_STAGE1_SOURCES}
    COMMENT "Building the Anvil compiler with its snapshot"
    VERBATIM)
add_custom_target(anvilc1 ALL DEPENDS "${ANVIL_STAGE1}")

# For the tests, which run the suite against this binary too.
set(ANVIL_STAGE1 "${ANVIL_STAGE1}" PARENT_SCOPE)
set(ANVIL_SNAPSHOT "${ANVIL_SNAPSHOT}" PARENT_SCOPE)
set(ANVIL_STAGE1_PLATFORM_DIR "${ANVIL_STAGE1_PLATFORM_DIR}" PARENT_SCOPE)
