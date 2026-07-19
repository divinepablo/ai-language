// Phase 0 smoke test: proves the unit-test harness runs and that the build
// genuinely links against the pinned LLVM (not just that headers were found).

#include "catch_amalgamated.hpp"

#include "anvil/backend/llvm/llvm_backend.hpp"

TEST_CASE("toolchain smoke", "[phase0]") {
    REQUIRE(1 + 1 == 2);

    const std::string version = anvil::backend::llvmVersion();
    INFO("LLVM version: " << version);
    REQUIRE(version.rfind("22.", 0) == 0); // pinned major (D-0002)

    REQUIRE_FALSE(anvil::backend::hostTargetTriple().empty());
}
