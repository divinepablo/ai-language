#include "catch_amalgamated.hpp"

#include "manifest.hpp"

#include <string>

using namespace anvil;

namespace {

std::string manifestError(const std::string& text) {
    std::string error;
    REQUIRE_FALSE(tool::parseManifest(text, error).has_value());
    return error;
}

} // namespace

TEST_CASE("manifest parsing", "[manifest]") {
    std::string error;
    auto manifest = tool::parseManifest("# comment\n[package]\nname = \"demo\" # why\n"
                                        "entry = 'lib/main.anv'\n\n[dependencies]\r\n"
                                        "geo = { path = \"../geo\" }\n",
                                        error);
    INFO(error);
    REQUIRE(manifest.has_value());
    REQUIRE(manifest->name == "demo");
    REQUIRE(manifest->sourceDir() == "lib");
    REQUIRE(manifest->dependencies.size() == 1);
    REQUIRE(manifest->dependencies[0].spec.at("path") == "../geo");

    REQUIRE(manifestError("[package]\nversion = \"1\"\n") == "1: [package] needs a 'name'");
    REQUIRE(manifestError("name = \"x\"\n") ==
            "1: 'name' must come after a section such as [package]");
    REQUIRE(manifestError("[package]\nname = x\n") == "2: 'name' must be a quoted string");
    REQUIRE(manifestError("[package]\nnmae = \"x\"\n") == "2: unknown key 'nmae' in [package]");
    REQUIRE(manifestError("[package]\nname = \"a b\"\n") ==
            "1: package name 'a b' may only use letters, digits, '_' and '-'");
    REQUIRE(manifestError("[package]\nname = \"x\"\n[dependencies]\ngeo = \"1.0\"\n") ==
            "4: write a dependency as 'geo = { path = \"../geo\" }'");
}
