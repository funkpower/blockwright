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
#include <catch2/matchers/catch_matchers_string.hpp>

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
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;
namespace gen = bw::generator;

namespace {

// The §7 stdin object for a layer of `w`x`h` on a canvas that size.
std::string input(int w, int h, const std::string& params = "{}", bool ice = true) {
    return R"({"canvas": {"width": )" + std::to_string(w) + R"(, "height": )" + std::to_string(h) +
           R"(, "ice": )" + (ice ? "true" : "false") + R"(}, "layer": {"id": 2, "name": "p", "x": 0, "y": 0, "width": )" +
           std::to_string(w) + R"(, "height": )" + std::to_string(h) + R"(}, "params": )" + params + "}";
}

bool keyBlank(const Cell& c) {
    return c.ch == U' ' && c.bg == Color::indexed(Black);
}

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "prefab" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void writeFile(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << bytes;
}

// Sets the bundled CLI for a test, putting back the one before.
struct BundledCli {
    fs::path old = gen::bundledCli();
    explicit BundledCli(const fs::path& p) { gen::setBundledCli(p); }
    ~BundledCli() { gen::setBundledCli(old); }
};

const gen::RunOptions quick{std::chrono::milliseconds(10'000)};

} // namespace

TEST_CASE("each prefab's generator.json is read by the strict spec reader", "[prefab]") {
    CHECK(prefab::kinds() ==
          std::vector<std::string>{"sky", "stars", "sun-moon", "mountains", "tree-line", "ground", "water",
                                   "smoke", "fire", "figures"});
    for (const std::string& kind : prefab::kinds()) {
        INFO(kind);
        const gen::Spec s = gen::parseSpec(prefab::spec(kind));
        CHECK(s.command == std::vector<std::string>{"blockwright-cli", "prefab", kind});
        CHECK(s.key == Black);
        CHECK_FALSE(s.params.empty());
        CHECK(prefab::isPrefabCommand(s.command));
    }
    CHECK_THROWS_WITH(prefab::spec("comet"),
                      ContainsSubstring("the kinds are sky, stars, sun-moon, mountains, tree-line, ground, water, "
                                        "smoke, fire or figures"));
}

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

TEST_CASE("the shipped CLI is the one beside the program, or a build tree's", "[prefab]") {
#ifdef _WIN32
    const std::string exe = "blockwright-cli.exe";
#else
    const std::string exe = "blockwright-cli";
#endif
    const fs::path d = scratch("shipped");
    writeFile(d / "inst" / "bin" / exe, "x");
    writeFile(d / "inst" / "bin" / "blockwright", "x");
    CHECK(gen::shippedCli(d / "inst" / "bin") == (d / "inst" / "bin" / exe).lexically_normal());
    // a build tree: app/blockwright and cli/blockwright-cli
    writeFile(d / "build" / "app" / "blockwright", "x");
    writeFile(d / "build" / "cli" / exe, "x");
    CHECK(gen::shippedCli(d / "build" / "app") == (d / "build" / "cli" / exe).lexically_normal());
    // nothing there, or a directory by that name
    fs::create_directories(d / "none" / "bin");
    CHECK(gen::shippedCli(d / "none" / "bin").empty());
    fs::create_directories(d / "dir" / "bin" / exe);
    CHECK(gen::shippedCli(d / "dir" / "bin").empty());
    CHECK(gen::shippedCli(fs::path()).empty());
}

TEST_CASE("a prefab layer runs the bundled CLI, never a blockwright-cli on PATH", "[prefab][run]") {
#ifdef _WIN32
    SKIP("the stand-in CLIs are shell scripts");
#else
    const fs::path d = scratch("resolve");
    writeFile(d / "shipped" / "blockwright-cli", "#!/bin/sh\ncat >/dev/null\nprintf \"SHIPPED $1 $2\"\n");
    writeFile(d / "onpath" / "blockwright-cli", "#!/bin/sh\ncat >/dev/null\nprintf \"ONPATH $1 $2\"\n");
    for (const char* f : {"shipped/blockwright-cli", "onpath/blockwright-cli"})
        fs::permissions(d / f, fs::perms::owner_all, fs::perm_options::add);

    const QByteArray oldPath = qgetenv("PATH");
    struct Restore {
        QByteArray old;
        ~Restore() { qputenv("PATH", old); }
    } restore{oldPath};
    qputenv("PATH", QFile::encodeName(QString::fromStdString((d / "onpath").string())) + ":/usr/bin:/bin");

    const auto firstRow = [](const project::Project& p, LayerId id) {
        const Canvas& c = p.layers.find(id)->cells;
        std::string s;
        for (int x = 0; x < c.width(); ++x)
            s += char(c.at(x, 0).ch.codePoint().value_or(U'?'));
        while (!s.empty() && s.back() == ' ')
            s.pop_back();
        return s;
    };
    project::Project base = project::fromAnsi(parseAnsi(std::string(30, '.')));
    const auto addWith = [&](const std::string& specJson) {
        project::Project p = base;
        const LayerId id = gen::add(p, {{"generator.json", specJson}}, "p", quick);
        return firstRow(p, id);
    };
    const std::string sky = prefab::spec("sky");
    std::string extra = sky;
    extra.replace(extra.find(R"("sky"])"), 6, R"("sky", "--x"])");

    {
        BundledCli shipped{d / "shipped" / "blockwright-cli"};
        CHECK(addWith(sky) == "SHIPPED prefab sky");
        // anything but the exact command is looked up as before
        CHECK(addWith(extra) == "ONPATH prefab sky");
    }
    // with no bundled CLI set, the command is any other's
    BundledCli none{fs::path()};
    CHECK(addWith(sky) == "ONPATH prefab sky");
#endif
}

TEST_CASE("each prefab draws at its defaults, the same cells for the same input", "[prefab]") {
    for (const std::string& kind : prefab::kinds()) {
        INFO(kind);
        const Canvas a = prefab::render(kind, input(80, 25));
        CHECK(a.width() == 80);
        CHECK(a.height() == 25);
        CHECK(a == prefab::render(kind, input(80, 25)));
        CHECK(prefab::renderAns(kind, input(80, 25)) == prefab::renderAns(kind, input(80, 25)));
        // the layer's size, not the canvas's
        const std::string small = R"({"canvas": {"width": 80, "height": 25}, "layer": {"width": 12, "height": 3}})";
        if (kind == "figures") {  // too small for a figure, and it says so
            CHECK_THROWS_WITH(prefab::render(kind, small), ContainsSubstring("the layer has 3"));
            continue;
        }
        const Canvas l = prefab::render(kind, small);
        CHECK(l.width() == 12);
        CHECK(l.height() == 3);
    }
}

TEST_CASE("the same seed gives the same star field; another seed another; density 0 none", "[prefab][stars]") {
    const Canvas a = prefab::render("stars", input(80, 25, R"({"seed": 7})"));
    CHECK(a == prefab::render("stars", input(80, 25, R"({"seed": 7})")));
    const Canvas b = prefab::render("stars", input(80, 25, R"({"seed": 8})"));
    CHECK_FALSE(a == b);

    int stars = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const Cell& c = a.at(x, y);
            if (keyBlank(c))
                continue;
            ++stars;
            CHECK(c.fg == Color::indexed(15));
            CHECK(c.bg == Color::indexed(Black));
            // never two side by side on a row
            if (x > 0)
                CHECK(keyBlank(a.at(x - 1, y)));
        }
    CHECK(stars > 0);

    const Canvas none = prefab::render("stars", input(80, 25, R"({"density": 0, "seed": 3})"));
    for (int y = 0; y < none.height(); ++y)
        for (int x = 0; x < none.width(); ++x)
            CHECK(keyBlank(none.at(x, y)));

    const Canvas blue = prefab::render("stars", input(40, 10, R"({"colour": 9, "density": 200})"));
    bool sawBlue = false;
    for (int y = 0; y < blue.height(); ++y)
        for (int x = 0; x < blue.width(); ++x)
            sawBlue |= blue.at(x, y).fg == Color::indexed(9) && !keyBlank(blue.at(x, y));
    CHECK(sawBlue);
}

TEST_CASE("the hash is splitmix64's, so placement is the same on every platform", "[prefab][stars]") {
    // splitmix64's first outputs from states 0 and 1 (its reference code)
    CHECK(prefab::mix64(0) == 0xE220A8397B1DCDAFull);
    CHECK(prefab::mix64(0x9E3779B97F4A7C15ull) == 0x6E789E6AA1B965F4ull);
}

TEST_CASE("a sky's rows above the horizon climb the ramp in order; below it is the key colour", "[prefab][sky]") {
    for (const char* time : {"dawn", "day", "dusk", "night"})
        for (const char* ramp : {"sunset", "ice", "sea", "violet"})
            for (int horizon : {0, 1, 3, 12, 25, 40}) {
                const std::string params = std::string(R"({"time": ")") + time + R"(", "ramp": ")" + ramp +
                                           R"(", "horizon": )" + std::to_string(horizon) + "}";
                INFO(params);
                const Ramp r = *findRamp(ramp);
                const Canvas c = prefab::render("sky", input(20, 25, params));
                int last = -1;
                for (int y = 0; y < c.height(); ++y) {
                    INFO("row " << y);
                    const Cell& first = c.at(0, y);
                    for (int x = 1; x < c.width(); ++x)
                        CHECK(c.at(x, y) == first);
                    if (y >= horizon) {
                        CHECK(keyBlank(first));
                        continue;
                    }
                    if (keyBlank(first))  // the ramp's black, at the top
                        continue;
                    const std::optional<int> rung = rungOf(r, first);
                    REQUIRE(rung);
                    CHECK(*rung >= last);
                    last = *rung;
                }
            }
    // lighter by day than by night at the same row
    const Ramp sunset = *findRamp("sunset");
    const Canvas night = prefab::render("sky", input(4, 20, R"({"time": "night", "horizon": 20})"));
    const Canvas day = prefab::render("sky", input(4, 20, R"({"time": "day", "horizon": 20})"));
    CHECK(rungOf(sunset, day.at(0, 19)).value_or(0) > rungOf(sunset, night.at(0, 19)).value_or(0));
}

TEST_CASE("a sky without iCE uses no bright background", "[prefab][sky]") {
    for (const char* time : {"dawn", "day", "dusk", "night"}) {
        INFO(time);
        const Canvas c =
            prefab::render("sky", input(4, 25, std::string(R"({"time": ")") + time + R"(", "horizon": 25})", false));
        for (int y = 0; y < c.height(); ++y)
            CHECK(c.at(0, y).bg.index < 8);
    }
}

TEST_CASE("a prefab refuses a value its spec refuses, a bad time and bad input, saying why", "[prefab]") {
    CHECK_THROWS_WITH(prefab::render("sky", input(10, 5, R"({"time": "noon"})")),
                      ContainsSubstring("\"time\" is \"noon\", not dawn, day, dusk or night"));
    CHECK_THROWS_WITH(prefab::render("sky", input(10, 5, R"({"horizon": -1})")),
                      ContainsSubstring("parameter \"horizon\""));
    CHECK_THROWS_WITH(prefab::render("sky", input(10, 5, R"({"ramp": "plaid"})")),
                      ContainsSubstring("parameter \"ramp\""));
    CHECK_THROWS_WITH(prefab::render("sky", input(10, 5, R"({"horizon": "low"})")),
                      ContainsSubstring("parameter \"horizon\""));
    CHECK_THROWS_WITH(prefab::render("stars", input(10, 5, R"({"density": 1001})")),
                      ContainsSubstring("parameter \"density\""));
    CHECK_THROWS_WITH(prefab::render("stars", input(10, 5, R"({"colour": 0})")),
                      ContainsSubstring("the key colour"));
    CHECK_THROWS_WITH(prefab::render("stars", input(10, 5, R"({"colour": 16})")),
                      ContainsSubstring("parameter \"colour\""));
    CHECK_THROWS_WITH(prefab::render("comet", input(10, 5)), ContainsSubstring("the kinds are sky, stars,"));
    CHECK_THROWS_WITH(prefab::render("sky", "not json"), ContainsSubstring("not a JSON object"));
    CHECK_THROWS_WITH(prefab::render("sky", R"({"layer": {}})"), ContainsSubstring("no \"canvas\""));
    CHECK_THROWS_WITH(prefab::render("sky", input(0, 5)), ContainsSubstring("the width is 0"));
    CHECK_THROWS_WITH(prefab::render("sky", R"({"canvas": {"width": 4, "height": 2}, "params": [1]})"),
                      ContainsSubstring("\"params\" is not an object"));
    // a key nothing declares is left alone, as a generator's params.json keeps it
    CHECK_NOTHROW(prefab::render("stars", input(10, 5, R"({"bright": true})")));
}

namespace {

// The half-block pixels a cell lights: 2 for a full block, 1 for a half.
int pixels(const Cell& c) {
    if (keyBlank(c))
        return 0;
    if (c.ch == kFullBlock || (c.ch == U' ' && c.bg != Color::indexed(Black)))
        return 2;
    return c.ch == U'▀' || c.ch == U'▄' ? 1 : 2;
}

int litPixels(const Canvas& c) {
    int n = 0;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            n += pixels(c.at(x, y));
    return n;
}

// How many rows up from the bottom the drawing reaches: the rows below the
// first row that isn't all key-colour blanks.
int reach(const Canvas& c) {
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (!keyBlank(c.at(x, y)))
                return c.height() - y;
    return 0;
}

int blanks(const Canvas& c) {
    int n = 0;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            n += keyBlank(c.at(x, y));
    return n;
}

} // namespace

TEST_CASE("a seed picks the drawing: the same seed the same cells, another seed others", "[prefab]") {
    for (const char* kind : {"mountains", "tree-line", "ground", "water", "smoke", "fire", "figures"}) {
        INFO(kind);
        const Canvas a = prefab::render(kind, input(80, 25, R"({"seed": 7})"));
        CHECK(a == prefab::render(kind, input(80, 25, R"({"seed": 7})")));
        CHECK_FALSE(a == prefab::render(kind, input(80, 25, R"({"seed": 8})")));
        CHECK_FALSE(a == prefab::render(kind, input(80, 25, R"({"seed": -7})")));
    }
}

TEST_CASE("a sun or moon is a disc and its glow, the rest the key colour", "[prefab][sun-moon]") {
    for (const char* body : {"sun", "moon"})
        for (int radius : {1, 4, 9})
            for (int halo : {0, 3}) {
                const std::string params = std::string(R"({"body": ")") + body + R"(", "radius": )" +
                                           std::to_string(radius) + R"(, "halo": )" + std::to_string(halo) +
                                           R"(, "x": 30, "y": 12})";
                INFO(params);
                const Canvas c = prefab::render("sun-moon", input(60, 25, params));
                CHECK(pixels(c.at(30, 12)) == 2);  // the centre is lit
                for (int y = 0; y < c.height(); ++y)
                    for (int x = 0; x < c.width(); ++x) {
                        const bool far = std::abs(x - 30) > radius + 2 * halo + 2 ||
                                         std::abs(y - 12) > (radius + 1) / 2 + halo + 1;
                        if (far)
                            CHECK(keyBlank(c.at(x, y)));
                    }
            }
    // a sun has no phase; a disc far off the layer draws nothing
    CHECK(prefab::render("sun-moon", input(40, 12, R"({"body": "sun", "phase": 0, "x": 20})")) ==
          prefab::render("sun-moon", input(40, 12, R"({"body": "sun", "phase": 100, "x": 20})")));
    CHECK(blanks(prefab::render("sun-moon", input(40, 12, R"({"x": 200, "y": 100})"))) == 40 * 12);
}

TEST_CASE("a moon's lit part shrinks from full to new", "[prefab][sun-moon]") {
    for (int radius : {2, 6, 15}) {
        INFO("radius " << radius);
        int before = -1, full = 0;
        for (int phase = 100; phase >= 0; phase -= 5) {
            INFO("phase " << phase);
            const Canvas c = prefab::render(
                "sun-moon", input(80, 40, R"({"halo": 0, "x": 40, "y": 20, "radius": )" + std::to_string(radius) +
                                              R"(, "phase": )" + std::to_string(phase) + "}"));
            const int lit = litPixels(c);
            if (before >= 0)
                CHECK(lit <= before);
            if (phase == 100)
                full = lit;
            if (phase == 50)
                CHECK(lit < full);
            before = lit;
        }
        CHECK(full > 0);
        CHECK(before == 0);  // new: nothing lit
    }
}

TEST_CASE("mountains never rise above their height and are filled to the bottom", "[prefab][mountains]") {
    for (int height : {1, 3, 10, 24, 40})
        for (int roughness : {0, 50, 100})
            for (int seed : {1, 2, 3}) {
                const std::string params = R"({"height": )" + std::to_string(height) + R"(, "roughness": )" +
                                           std::to_string(roughness) + R"(, "seed": )" + std::to_string(seed) + "}";
                INFO(params);
                const Canvas c = prefab::render("mountains", input(80, 25, params));
                CHECK(reach(c) <= std::min(height, 25));
                CHECK(reach(c) > 0);
                for (int x = 0; x < c.width(); ++x) {
                    bool drawn = false;
                    for (int y = 0; y < c.height(); ++y) {
                        if (drawn)
                            CHECK_FALSE(keyBlank(c.at(x, y)));
                        drawn |= !keyBlank(c.at(x, y));
                    }
                    CHECK(drawn);
                }
            }
}

TEST_CASE("far trees are shorter than near ones; above and between them is the key colour", "[prefab][tree-line]") {
    for (int seed = 1; seed <= 8; ++seed) {
        INFO("seed " << seed);
        const auto at = [&](const char* depth) {
            return prefab::render("tree-line", input(80, 25, std::string(R"({"density": 100, "depth": ")") + depth +
                                                                 R"(", "seed": )" + std::to_string(seed) + "}"));
        };
        const Canvas far = at("far"), mid = at("mid"), near = at("near");
        CHECK(reach(far) > 0);
        CHECK(reach(far) < reach(mid));
        CHECK(reach(mid) < reach(near));
        CHECK(reach(near) < 25);
        for (const Canvas* c : {&far, &mid, &near})
            CHECK(blanks(*c) > 0);
    }
    CHECK(blanks(prefab::render("tree-line", input(80, 25, R"({"density": 0})"))) == 80 * 25);
    // a short layer cuts the trees, not the ground they stand on
    const Canvas low = prefab::render("tree-line", input(80, 4, R"({"depth": "near", "density": 100})"));
    CHECK(reach(low) == 4);
}

TEST_CASE("ground and water cover every cell", "[prefab][ground][water]") {
    for (const char* kind : {"ground", "water"})
        for (const char* ramp : {"grass", "sea", "sunset", "ice", "wood", "steel"})
            for (bool ice : {true, false})
                for (int h : {1, 2, 7, 25}) {
                    INFO(kind << " " << ramp << " ice " << ice << " height " << h);
                    const Canvas c =
                        prefab::render(kind, input(40, h, std::string(R"({"ramp": ")") + ramp + R"("})", ice));
                    CHECK(blanks(c) == 0);
                    if (!ice)
                        for (int y = 0; y < c.height(); ++y)
                            for (int x = 0; x < c.width(); ++x)
                                CHECK(c.at(x, y).bg.index < 8);
                }
    // without texture or ripples each row is one cell repeated
    for (const auto& [kind, params] : {std::pair{"ground", R"({"texture": false})"},
                                       std::pair{"water", R"({"ripples": 0})"}}) {
        INFO(kind);
        const Canvas c = prefab::render(kind, input(30, 25, params));
        for (int y = 0; y < c.height(); ++y)
            for (int x = 1; x < c.width(); ++x)
                CHECK(c.at(x, y) == c.at(0, y));
    }
}

TEST_CASE("the scenery prefabs refuse what they can't draw, saying why", "[prefab]") {
    const auto refuses = [](const char* kind, const char* params, const std::string& why) {
        INFO(kind << " " << params);
        CHECK_THROWS_WITH(prefab::render(kind, input(20, 10, params)), ContainsSubstring(why));
    };
    refuses("sun-moon", R"({"body": "star"})", "\"body\" is \"star\", not sun or moon");
    refuses("sun-moon", R"({"radius": 0})", "parameter \"radius\"");
    refuses("sun-moon", R"({"radius": 101})", "parameter \"radius\"");
    refuses("sun-moon", R"({"phase": 101})", "parameter \"phase\"");
    refuses("sun-moon", R"({"phase": -1})", "parameter \"phase\"");
    refuses("sun-moon", R"({"halo": 21})", "parameter \"halo\"");
    refuses("sun-moon", R"({"x": 400})", "parameter \"x\"");
    refuses("sun-moon", R"({"glow": "plaid"})", "parameter \"glow\"");
    refuses("mountains", R"({"height": 0})", "parameter \"height\"");
    refuses("mountains", R"({"roughness": 101})", "parameter \"roughness\"");
    refuses("mountains", R"({"ramp": "plaid"})", "parameter \"ramp\"");
    refuses("mountains", R"({"seed": 1.5})", "parameter \"seed\"");
    refuses("tree-line", R"({"depth": "close"})", "\"depth\" is \"close\", not far, mid or near");
    refuses("tree-line", R"({"density": 101})", "parameter \"density\"");
    refuses("ground", R"({"ramp": "plaid"})", "parameter \"ramp\"");
    refuses("ground", R"({"texture": "yes"})", "parameter \"texture\"");
    refuses("water", R"({"ripples": 101})", "parameter \"ripples\"");
    refuses("water", R"({"ramp": 3})", "parameter \"ramp\"");
    refuses("smoke", R"({"height": 0})", "parameter \"height\"");
    refuses("smoke", R"({"drift": 101})", "parameter \"drift\"");
    refuses("smoke", R"({"drift": -101})", "parameter \"drift\"");
    refuses("smoke", R"({"ramp": "plaid"})", "parameter \"ramp\"");
    refuses("smoke", R"({"seed": "one"})", "parameter \"seed\"");
    refuses("fire", R"({"width": 0})", "parameter \"width\"");
    refuses("fire", R"({"width": 401})", "parameter \"width\"");
    refuses("fire", R"({"height": 0})", "parameter \"height\"");
    refuses("fire", R"({"ramp": "plaid"})", "parameter \"ramp\"");
    refuses("figures", R"({"count": 0})", "parameter \"count\"");
    refuses("figures", R"({"count": 51})", "parameter \"count\"");
    refuses("figures", R"({"scale": 0})", "parameter \"scale\"");
    refuses("figures", R"({"scale": 9})", "parameter \"scale\"");
    refuses("figures", R"({"colour": 16})", "parameter \"colour\"");
    refuses("figures", R"({"colour": 0})", "\"colour\" is 0, black, the key colour");
    refuses("figures", R"({"scale": 1})", "3 figures at scale 1 need 27 columns; the layer has 20");
    refuses("figures", R"({"count": 1})", "a figure at scale 2 is 14 rows tall; the layer has 10");
}

TEST_CASE("each prefab at 80x25 is these bytes on every platform", "[prefab][golden]") {
    const fs::path dir = bwtest::dataDir() / "prefab";
    CHECK(prefab::renderAns("sky", input(80, 25)) == bwtest::readFile(dir / "sky-80x25.ans"));
    CHECK(prefab::renderAns("stars", input(80, 25, R"({"seed": 42, "density": 40})")) ==
          bwtest::readFile(dir / "stars-80x25.ans"));
    for (const char* kind : {"sun-moon", "mountains", "tree-line", "ground", "water", "smoke", "fire", "figures"}) {
        INFO(kind);
        CHECK(prefab::renderAns(kind, input(80, 25)) == bwtest::readFile(dir / (std::string(kind) + "-80x25.ans")));
    }
}

namespace {

// What `cli lint` says of a prefab's output (cli/lint.cpp: every named ramp,
// craft pairs, the document's iCE), but for the notes and the key colour
// (trailing black, blank edge rows), one line a finding.
std::vector<std::string> cliLint(const AnsiDocument& doc) {
    lint::LintOptions o;
    o.ramps = namedRamps();
    o.craftPairs = true;
    o.ice = doc.ice;
    std::vector<std::string> out;
    for (const lint::Finding& f : lint::lintCanvas(doc.canvas, o).findings) {
        if (lint::noteKind(f.kind) || f.kind == lint::Finding::Kind::TrailingBlack ||
            f.kind == lint::Finding::Kind::BlankEdgeRows)
            continue;
        out.push_back(std::string(lint::kindName(f.kind)) + " at " + std::to_string(f.x) + "," +
                      std::to_string(f.y) + ": " + f.message);
    }
    return out;
}

} // namespace

TEST_CASE("each prefab at its defaults lints clean but for its key colour and fits an IRC line", "[prefab][lint]") {
    for (const std::string& kind : prefab::kinds())
        for (const auto& [w, h] : {std::pair{80, 25}, std::pair{120, 60}, std::pair{120, 25}}) {
            INFO(kind << " " << w << "x" << h);
            const AnsiDocument doc = parseAnsi(prefab::renderAns(kind, input(w, h)));
            for (const std::string& f : cliLint(doc))
                FAIL_CHECK(f);
            const std::vector<std::string> lines = irc::encodeCanvas(doc.canvas, {.pad = true});
            CHECK(irc::overBudget(lines, irc::kEfnetWeechatBudget).empty());
        }
}

TEST_CASE("smoke and fire lint clean under any seed, with iCE or without", "[prefab][smoke][fire][lint]") {
    for (const char* kind : {"smoke", "fire"})
        for (bool ice : {false, true})
            for (int seed = 1; seed <= 20; ++seed) {
                INFO(kind << " ice " << ice << " seed " << seed);
                const std::string params = R"({"seed": )" + std::to_string(seed) + "}";
                for (const std::string& f : cliLint(parseAnsi(prefab::renderAns(kind, input(80, 25, params, ice)))))
                    FAIL_CHECK(f);
            }
}

TEST_CASE("smoke lints clean in a strong drift, tall on a big layer; fire clean at a wide width", "[prefab][smoke][fire][lint]") {
    struct Case {
        const char* kind;
        int w, h;
        std::string params;
        bool ice;
    };
    const std::vector<Case> cases{
        {"smoke", 80, 25, R"({"drift": 60, "seed": 8})", true},
        {"smoke", 80, 25, R"({"drift": -60, "seed": 0})", true},
        {"smoke", 200, 120, R"({"seed": 0, "height": 110})", true},
        {"fire", 200, 120, R"({"seed": 3, "width": 150, "height": 100})", false},
    };
    for (const Case& c : cases) {
        INFO(c.kind << " " << c.w << "x" << c.h << " " << c.params);
        for (const std::string& f : cliLint(parseAnsi(prefab::renderAns(c.kind, input(c.w, c.h, c.params, c.ice)))))
            FAIL_CHECK(f);
    }
}

TEST_CASE("a fire wider than its layer is the layer's width, with no gap or wide rung", "[prefab][fire][lint]") {
    // the layer's edge used to cut a wider flame, and narrowing its wide rungs
    // then opened a one-cell break (#652)
    for (const bool ice : {false, true})
        for (const int w : {40, 80})
            for (const int width : {w + 1, 150, 198, 400})
                for (int seed = 0; seed < 12; ++seed) {
                    const std::string wide = R"({"seed": )" + std::to_string(seed) + R"(, "height": 100, "width": )" + std::to_string(width) + "}";
                    const std::string fit = R"({"seed": )" + std::to_string(seed) + R"(, "height": 100, "width": )" + std::to_string(w) + "}";
                    INFO("layer " << w << "x25, ice " << ice << ", " << wide);
                    const std::string ans = prefab::renderAns("fire", input(w, 25, wide, ice));
                    CHECK(ans == prefab::renderAns("fire", input(w, 25, fit, ice)));
                    for (const std::string& f : cliLint(parseAnsi(ans)))
                        CHECK(f.find(" gap ") == std::string::npos);
                    for (const std::string& f : cliLint(parseAnsi(ans)))
                        CHECK(f.find("wide-rung") == std::string::npos);
                }
}

TEST_CASE("figures one column apart's worth of spacing lint clean at every scale", "[prefab][figures][lint]") {
    struct Case {
        int w, h;
        std::string params;
    };
    const std::vector<Case> cases{
        {80, 25, R"({"scale": 1, "count": 3, "seed": 9})"},
        {80, 25, R"({"scale": 3, "count": 3, "seed": 9})"},
        {120, 25, R"({"scale": 1, "count": 10})"},
        {60, 25, R"({"scale": 1, "count": 5})"},
        {80, 25, R"({"scale": 2, "count": 5})"},
        {100, 30, R"({"scale": 4, "count": 3})"},
        {100, 45, R"({"scale": 6, "count": 2})"},
        {100, 60, R"({"scale": 8, "count": 1})"},
    };
    for (const Case& c : cases)
        for (int seed = 0; seed < 10; ++seed) {
            const std::string params = c.params.substr(0, c.params.size() - 1) +
                                       (c.params.find("seed") == std::string::npos ? ", \"seed\": " + std::to_string(seed) : "") + "}";
            INFO(c.w << "x" << c.h << " " << params);
            for (const std::string& f : cliLint(parseAnsi(prefab::renderAns("figures", input(c.w, c.h, params)))))
                FAIL_CHECK(f);
        }
}

TEST_CASE("figures at scale 1 lint clean: the neck is no lone block in the shoulders' line", "[prefab][figures][lint]") {
    for (int count : {1, 2, 3, 5})
        for (int seed = 1; seed <= 5; ++seed) {
            const std::string params = R"({"scale": 1, "count": )" + std::to_string(count) + R"(, "seed": )" +
                                       std::to_string(seed) + "}";
            INFO(params);
            for (const std::string& f : cliLint(parseAnsi(prefab::renderAns("figures", input(80, 25, params)))))
                FAIL_CHECK(f);
        }
}

TEST_CASE("a prefab new moon with a glow shows nothing in the disc's colour", "[prefab][sun-moon]") {
    const Canvas c = prefab::render("sun-moon", input(40, 16, R"({"radius": 9, "halo": 4, "phase": 0, "x": 20, "y": 8})"));
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x) {
            INFO(x << "," << y);
            CHECK_FALSE(((c.at(x, y).ch == U'\u2580' || c.at(x, y).ch == U'\u2584') &&
                         c.at(x, y).fg == Color::indexed(White)));
        }
}

TEST_CASE("a prefab crescent with a glow leaves no speck where a lone tip cell is taken off", "[prefab][sun-moon]") {
    // the defaults (moon, radius 4, halo 4, steel) at phase 30
    const Canvas c = prefab::render("sun-moon", input(42, 20, R"({"phase": 30, "x": 21, "y": 9})"));
    CHECK(keyBlank(c.at(22, 7)));
    CHECK(keyBlank(c.at(22, 11)));
}

TEST_CASE("a prefab sun just below the layer still glows above its edge", "[prefab][sun-moon]") {
    const Canvas c = prefab::render("sun-moon", input(30, 12, R"({"body": "sun", "radius": 4, "halo": 4, "x": 15, "y": 14})"));
    CHECK_FALSE(keyBlank(c.at(15, 11)));
}

TEST_CASE("checkPreset refuses what render refuses, and keys the kind doesn't declare", "[prefab]") {
    CHECK_NOTHROW(prefab::checkPreset("sky", R"({"time":"night","horizon":12,"ramp":"violet"})"));
    CHECK_NOTHROW(prefab::checkPreset("stars", "{}"));
    const auto refused = [](std::string_view kind, std::string_view params, const std::string& why) {
        INFO(kind << " " << params);
        CHECK_THROWS_WITH(prefab::checkPreset(kind, params), Catch::Matchers::ContainsSubstring(why));
        const std::string in = R"({"canvas":{"width":4,"height":2},"params":)" + std::string(params) + "}";
        if (why.find("is not one") == std::string::npos)
            CHECK_THROWS_WITH(prefab::render(kind, in), Catch::Matchers::ContainsSubstring(why));
    };
    refused("sky", R"({"time":"noon"})", "\"time\" is \"noon\"");
    refused("sun-moon", R"({"body":"star"})", "\"body\" is \"star\", not sun or moon");
    refused("tree-line", R"({"depth":"deep"})", "\"depth\" is \"deep\", not far, mid or near");
    CHECK_NOTHROW(prefab::checkPreset("sun-moon", R"({"body":"sun"})"));
    CHECK_NOTHROW(prefab::checkPreset("tree-line", R"({"depth":"near"})"));
    refused("stars", R"({"colour":0})", "\"colour\" is 0");
    refused("stars", R"({"density":1001})", "density");
    refused("stars", R"({"args":"-x"})", "\"args\" is not one stars takes");
    refused("sky", R"({"densty":40})", "\"densty\" is not one sky takes");
    CHECK_NOTHROW(prefab::checkPreset("smoke", R"({"drift":-40,"height":20,"ramp":"steel"})"));
    CHECK_NOTHROW(prefab::checkPreset("fire", R"({"width":12,"ramp":"sunset"})"));
    CHECK_NOTHROW(prefab::checkPreset("figures", R"({"count":5,"scale":1,"colour":7})"));
    refused("smoke", R"({"drift":200})", "drift");
    refused("smoke", R"({"wind":10})", "\"wind\" is not one smoke takes");
    refused("fire", R"({"ramp":"plaid"})", "ramp");
    refused("fire", R"({"colour":4})", "\"colour\" is not one fire takes");
    refused("figures", R"({"colour":0})", "\"colour\" is 0");
    refused("figures", R"({"pose":"sit"})", "\"pose\" is not one figures takes");
    CHECK_THROWS_AS(prefab::checkPreset("lava", "{}"), prefab::PrefabError);
}

namespace {

int rungSkips(const Canvas& c, const Ramp& ramp, bool ice) {
    lint::LintOptions o;
    o.ramps = {ramp};
    o.ice = ice;
    int n = 0;
    for (const lint::Finding& f : lint::lintCanvas(c, o).findings)
        n += f.kind == lint::Finding::Kind::RungSkip;
    return n;
}

} // namespace

TEST_CASE("a sky without iCE skips no rung it could have drawn", "[prefab][sky][lint]") {
    int withIce = 0;  // the same cells judged as if iCE could draw every rung
    for (const Ramp& ramp : namedRamps())
        for (const char* time : {"dawn", "day", "dusk", "night"}) {
            INFO(ramp.name << " " << time);
            const std::string params = std::string(R"({"ramp": ")") + ramp.name + R"(", "time": ")" + time + "\"}";
            const Canvas c = parseAnsi(prefab::renderAns("sky", input(80, 25, params, false))).canvas;
            CHECK(rungSkips(c, ramp, false) == 0);
            withIce += rungSkips(c, ramp, true);
        }
    CHECK(withIce > 0);
}

TEST_CASE("a sun's glow without iCE skips no rung it could have drawn", "[prefab][sun-moon][lint]") {
    if (!prefab::known("sun-moon"))
        SKIP("no sun-moon prefab in this build");
    // the halos from which these ramps' glows meet two bright colours
    const std::vector<std::pair<std::string, int>> from = {{"fire", 6},  {"sunset", 6}, {"ice", 6},   {"toxic", 6},
                                                           {"grass", 5}, {"skin", 5},   {"violet", 5}};
    for (const Ramp& ramp : namedRamps())
        for (int halo = 0; halo <= 8; ++halo) {
            INFO(ramp.name << " halo " << halo);
            const std::string params = std::string(R"({"body": "sun", "glow": ")") + ramp.name +
                                       R"(", "halo": )" + std::to_string(halo) + R"(, "x": 40, "y": 12})";
            const Canvas c = parseAnsi(prefab::renderAns("sun-moon", input(80, 25, params, false))).canvas;
            CHECK(rungSkips(c, ramp, false) == 0);
            for (const auto& [name, h] : from)
                if (name == ramp.name && halo == h)
                    CHECK(rungSkips(c, ramp, true) > 0);  // what lint reported before
        }
}

namespace {

// The rung of each cell on `ramp`, -1 for a key-colour blank; fails the
// test for a cell that is neither.
std::vector<std::vector<int>> rungs(const Canvas& c, const Ramp& ramp) {
    std::vector<std::vector<int>> r(std::size_t(c.height()), std::vector<int>(std::size_t(c.width()), -1));
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x) {
            if (keyBlank(c.at(x, y)))
                continue;
            const std::optional<int> at = rungOf(ramp, c.at(x, y));
            INFO(x << "," << y);
            REQUIRE(at.has_value());
            CHECK(*at > 0);
            r[std::size_t(y)][std::size_t(x)] = *at;
        }
    return r;
}

// The cells' groups that touch side by side or at a corner.
int groups(const Canvas& c) {
    std::vector<int> seen(std::size_t(c.width() * c.height()), 0);
    int n = 0;
    for (int y0 = 0; y0 < c.height(); ++y0)
        for (int x0 = 0; x0 < c.width(); ++x0) {
            if (keyBlank(c.at(x0, y0)) || seen[std::size_t(y0 * c.width() + x0)])
                continue;
            ++n;
            std::vector<std::pair<int, int>> todo{{x0, y0}};
            seen[std::size_t(y0 * c.width() + x0)] = 1;
            while (!todo.empty()) {
                const auto [x, y] = todo.back();
                todo.pop_back();
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= c.width() || ny >= c.height() || keyBlank(c.at(nx, ny)) ||
                            seen[std::size_t(ny * c.width() + nx)])
                            continue;
                        seen[std::size_t(ny * c.width() + nx)] = 1;
                        todo.push_back({nx, ny});
                    }
            }
        }
    return n;
}

} // namespace

TEST_CASE("smoke stays inside its height, its undrawn cells the key colour", "[prefab][smoke]") {
    const Ramp steel = *findRamp("steel");
    for (int height : {1, 2, 5, 12, 24, 40})
        for (int drift : {-100, -25, 0, 60, 100})
            for (int seed : {1, 2, 3}) {
                const std::string params = R"({"height": )" + std::to_string(height) + R"(, "drift": )" +
                                           std::to_string(drift) + R"(, "seed": )" + std::to_string(seed) + "}";
                INFO(params);
                const Canvas c = prefab::render("smoke", input(80, 25, params));
                CHECK(reach(c) == std::min(height, 25));
                CHECK(blanks(c) > 0);
                rungs(c, steel);  // every cell a rung on the ramp or a blank
            }
}

TEST_CASE("smoke thins as it rises: its cells are lighter on the ramp the higher they are", "[prefab][smoke]") {
    for (const char* ramp : {"steel", "sea", "fire"})
        for (int seed : {1, 2, 3, 4})
            for (int drift : {-60, 0, 25}) {
                const std::string params = std::string(R"({"height": 24, "ramp": ")") + ramp + R"(", "seed": )" +
                                           std::to_string(seed) + R"(, "drift": )" + std::to_string(drift) + "}";
                INFO(params);
                const Canvas c = prefab::render("smoke", input(80, 25, params));
                const std::vector<std::vector<int>> r = rungs(c, *findRamp(ramp));
                // the mean rung of the drawn cells in each third of the plume, bottom first
                double mean[3] = {};
                for (int third = 0; third < 3; ++third) {
                    long sum = 0, n = 0;
                    for (int t = third * 8; t < third * 8 + 8; ++t)
                        for (int v : r[std::size_t(24 - t)])
                            if (v > 0) {
                                sum += v;
                                ++n;
                            }
                    REQUIRE(n > 0);
                    mean[third] = double(sum) / double(n);
                }
                CHECK(mean[0] > mean[1]);
                CHECK(mean[1] > mean[2]);
            }
}

TEST_CASE("fire stays inside its width and height, its core hotter than its edge", "[prefab][fire]") {
    const Ramp fire = *findRamp("fire");
    for (int width : {1, 2, 7, 20, 80, 400})
        for (int height : {1, 3, 10, 24, 40})
            for (int seed : {1, 2, 3}) {
                const std::string params = R"({"width": )" + std::to_string(width) + R"(, "height": )" +
                                           std::to_string(height) + R"(, "seed": )" + std::to_string(seed) + "}";
                INFO(params);
                const Canvas c = prefab::render("fire", input(80, 25, params));
                CHECK(reach(c) <= std::min(height, 25));
                CHECK(reach(c) > 0);
                const std::vector<std::vector<int>> r = rungs(c, fire);
                int lo = c.width(), hi = -1;
                for (int y = 0; y < c.height(); ++y)
                    for (int x = 0; x < c.width(); ++x)
                        if (r[std::size_t(y)][std::size_t(x)] > 0) {
                            lo = std::min(lo, x);
                            hi = std::max(hi, x);
                        }
                CHECK(hi - lo + 1 <= std::min(width, 80));
                // every cell on the flame's edge is its coolest colour, solid
                for (int y = 0; y < c.height(); ++y)
                    for (int x = 0; x < c.width(); ++x) {
                        const int v = r[std::size_t(y)][std::size_t(x)];
                        if (v <= 0)
                            continue;
                        const bool edge = x == 0 || x == c.width() - 1 || y == 0 ||
                                          r[std::size_t(y)][std::size_t(x - 1)] < 0 ||
                                          r[std::size_t(y)][std::size_t(x + 1)] < 0 ||
                                          r[std::size_t(y - 1)][std::size_t(x)] < 0;
                        if (edge)
                            CHECK(v == kRungsPerStep);
                    }
            }
    // a wide fire's hottest cells are white, low and in the middle
    const Canvas c = prefab::render("fire", input(80, 25, R"({"width": 40, "height": 20})"));
    const std::vector<std::vector<int>> r = rungs(c, fire);
    int top = 0, hx = 0, hy = 0;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (r[std::size_t(y)][std::size_t(x)] > top) {
                top = r[std::size_t(y)][std::size_t(x)];
                hx = x;
                hy = y;
            }
    CHECK(top == fire.topRung());
    CHECK(hy >= 25 - 20 / 2);
    CHECK(hx >= 20);
    CHECK(hx < 60);
}

TEST_CASE("smoke and fire without iCE skip no rung; with iCE none either", "[prefab][smoke][fire][lint]") {
    for (const char* kind : {"smoke", "fire"})
        for (const Ramp& ramp : namedRamps())
            for (bool ice : {false, true})
                for (int seed : {1, 2}) {
                    INFO(kind << " " << ramp.name << " ice " << ice << " seed " << seed);
                    const std::string params = std::string(R"({"ramp": ")") + ramp.name + R"(", "seed": )" +
                                               std::to_string(seed) + R"(, "height": 20})";
                    const Canvas c = parseAnsi(prefab::renderAns(kind, input(80, 25, params, ice))).canvas;
                    CHECK(rungSkips(c, ramp, ice) == 0);
                }
}

TEST_CASE("figures are count separate silhouettes in one colour, or refused when they don't fit", "[prefab][figures]") {
    for (int count : {1, 2, 3, 5, 10})
        for (int scale : {1, 2, 3})
            for (int seed : {1, 2, 3}) {
                const std::string params = R"({"count": )" + std::to_string(count) + R"(, "scale": )" +
                                           std::to_string(scale) + R"(, "seed": )" + std::to_string(seed) +
                                           R"(, "colour": 12})";
                INFO(params);
                const int need = count * (7 * scale + (scale % 2 == 1 ? 2 : 1));
                if (need > 80) {
                    CHECK_THROWS_WITH(prefab::render("figures", input(80, 25, params)),
                                      ContainsSubstring("need " + std::to_string(need) + " columns; the layer has 80"));
                    continue;
                }
                const Canvas c = prefab::render("figures", input(80, 25, params));
                CHECK(groups(c) == count);
                CHECK(reach(c) == 7 * scale);
                CHECK(blanks(c) > 0);
                for (int y = 0; y < c.height(); ++y)
                    for (int x = 0; x < c.width(); ++x) {
                        const Cell& cell = c.at(x, y);
                        if (keyBlank(cell))
                            continue;
                        INFO(x << "," << y);
                        // a full or half block in the colour, the rest of the cell the key colour
                        CHECK((cell.ch == kFullBlock || cell.ch == U'▀' || cell.ch == U'▄'));
                        CHECK(cell.fg == Color::indexed(12));
                        CHECK(cell.bg == Color::indexed(Black));
                    }
                // the bottom row is where they stand
                bool stands = false;
                for (int x = 0; x < c.width(); ++x)
                    stands |= !keyBlank(c.at(x, 24));
                CHECK(stands);
            }
    CHECK_THROWS_WITH(prefab::render("figures", input(20, 40, R"({"count": 1, "scale": 3})")),
                      ContainsSubstring("1 figure at scale 3 needs 23 columns; the layer has 20"));
    CHECK_THROWS_WITH(prefab::render("figures", input(80, 25, R"({"scale": 4})")),
                      ContainsSubstring("a figure at scale 4 is 28 rows tall; the layer has 25"));
    // ten at scale 1 fill 90 columns exactly
    CHECK(groups(prefab::render("figures", input(90, 25, R"({"count": 10, "scale": 1})"))) == 10);
}
