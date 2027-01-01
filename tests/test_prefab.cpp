// Smart prefabs (prefab.h, PLAN §12): each kind's generator.json, its
// drawing, byte for byte the same on every platform, and a prefab layer
// running the CLI shipped with the program rather than one on PATH
// (generator.h, bundledCli).

#include "blockwright/ansi.h"
#include "blockwright/generator.h"
#include "blockwright/irc.h"
#include "blockwright/lint_rules.h"
#include "blockwright/palette.h"
#include "blockwright/prefab.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"

#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using namespace bw;
namespace fs = std::filesystem;
namespace gen = bw::generator;

namespace {

// Sets the bundled CLI for a test, putting back the one before.
struct BundledCli {
    fs::path old = gen::bundledCli();
    explicit BundledCli(const fs::path& p) { gen::setBundledCli(p); }
    ~BundledCli() { gen::setBundledCli(old); }
};

} // namespace

TEST_CASE("a prefab command is exactly blockwright-cli prefab and a known kind", "[prefab][trust]") {
    using C = std::vector<std::string>;
    CHECK(prefab::isPrefabCommand(C{"blockwright-cli", "prefab", "sky"}));
    for (const std::string& kind : prefab::kinds())
        CHECK(prefab::isPrefabCommand(C{"blockwright-cli", "prefab", kind}));
    for (const C& c : {
             C{"blockwright-cli", "prefab", "sky", "--x"},          // an extra argument
             C{"blockwright-cli", "prefab", "stars", "--spec"},     // even one the CLI knows
             C{"blockwright-cli", "prefab", "comet"},               // an unknown kind
             C{"blockwright-cli", "prefab"},                        // no kind
             C{"blockwright-cli", "info", "sky"},                   // another subcommand
             C{"sh", "-c", "blockwright-cli prefab sky"},           // another program
             C{"/usr/bin/blockwright-cli", "prefab", "sky"},        // a path-qualified lookalike
             C{"./blockwright-cli", "prefab", "sky"},               // one in the generator's files
             C{"bin/blockwright-cli", "prefab", "sky"},
             C{"blockwright-cli.exe", "prefab", "sky"},
             C{"Blockwright-cli", "prefab", "sky"},
             C{"blockwright-cli ", "prefab", "sky"},
             C{"blockwright-cli", "prefab", "Sky"},
             C{"blockwright-cli", "prefab", "sun"},                 // half a kind's name
             C{"blockwright-cli", "prefab", "tree"},
             C{},
         }) {
        const std::string what = c.empty() ? std::string("(empty)") : c[0] + " ... (" + std::to_string(c.size()) + ")";
        INFO(what);
        CHECK_FALSE(prefab::isPrefabCommand(c));
    }
}

TEST_CASE("a prefab layer skips the trust question only when the bundled CLI runs it", "[prefab][trust]") {
    const gen::Spec sky = gen::parseSpec(prefab::spec("sky"));
    gen::Spec extra = sky;
    extra.command.push_back("--x");
    gen::Spec other = sky;
    other.command = {"sh", "-c", "exit 0"};
    gen::Spec lookalike = sky;
    lookalike.command[0] = "/usr/local/bin/blockwright-cli";
    {
        BundledCli none{fs::path()};
        CHECK_FALSE(gen::runsBundledPrefab(sky));  // it would come from PATH
    }
    BundledCli set{fs::path("/opt/bw/blockwright-cli")};
    CHECK(gen::runsBundledPrefab(sky));
    CHECK_FALSE(gen::runsBundledPrefab(extra));
    CHECK_FALSE(gen::runsBundledPrefab(other));
    CHECK_FALSE(gen::runsBundledPrefab(lookalike));
}
