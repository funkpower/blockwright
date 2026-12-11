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

#include <filesystem>
#include <fstream>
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
    CHECK(prefab::kinds() == std::vector<std::string>{"sky", "stars"});
    for (const std::string& kind : prefab::kinds()) {
        INFO(kind);
        const gen::Spec s = gen::parseSpec(prefab::spec(kind));
        CHECK(s.command == std::vector<std::string>{"blockwright-cli", "prefab", kind});
        CHECK(s.key == Black);
        CHECK_FALSE(s.params.empty());
        CHECK(prefab::isPrefabCommand(s.command));
    }
    CHECK_THROWS_WITH(prefab::spec("moon"), ContainsSubstring("the kinds are sky or stars"));
}

TEST_CASE("a prefab command is exactly blockwright-cli prefab and a known kind", "[prefab][trust]") {
    using C = std::vector<std::string>;
    CHECK(prefab::isPrefabCommand(C{"blockwright-cli", "prefab", "sky"}));
    CHECK(prefab::isPrefabCommand(C{"blockwright-cli", "prefab", "stars"}));
    for (const C& c : {
             C{"blockwright-cli", "prefab", "sky", "--x"},          // an extra argument
             C{"blockwright-cli", "prefab", "stars", "--spec"},     // even one the CLI knows
             C{"blockwright-cli", "prefab", "moon"},                // an unknown kind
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
        const Canvas l = prefab::render(kind, R"({"canvas": {"width": 80, "height": 25},
                                                  "layer": {"width": 12, "height": 3}})");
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
    CHECK_THROWS_WITH(prefab::render("moon", input(10, 5)), ContainsSubstring("the kinds are sky or stars"));
    CHECK_THROWS_WITH(prefab::render("sky", "not json"), ContainsSubstring("not a JSON object"));
    CHECK_THROWS_WITH(prefab::render("sky", R"({"layer": {}})"), ContainsSubstring("no \"canvas\""));
    CHECK_THROWS_WITH(prefab::render("sky", input(0, 5)), ContainsSubstring("the width is 0"));
    CHECK_THROWS_WITH(prefab::render("sky", R"({"canvas": {"width": 4, "height": 2}, "params": [1]})"),
                      ContainsSubstring("\"params\" is not an object"));
    // a key nothing declares is left alone, as a generator's params.json keeps it
    CHECK_NOTHROW(prefab::render("stars", input(10, 5, R"({"bright": true})")));
}

TEST_CASE("sky and stars at 80x25 are these bytes on every platform", "[prefab][golden]") {
    const fs::path dir = bwtest::dataDir() / "prefab";
    CHECK(prefab::renderAns("sky", input(80, 25)) == bwtest::readFile(dir / "sky-80x25.ans"));
    CHECK(prefab::renderAns("stars", input(80, 25, R"({"seed": 42, "density": 40})")) ==
          bwtest::readFile(dir / "stars-80x25.ans"));
}

TEST_CASE("each prefab at its defaults lints clean but for its key colour and fits an IRC line", "[prefab][lint]") {
    for (const std::string& kind : prefab::kinds())
        for (const auto& [w, h] : {std::pair{80, 25}, std::pair{120, 60}}) {
            INFO(kind << " " << w << "x" << h);
            const AnsiDocument doc = parseAnsi(prefab::renderAns(kind, input(w, h)));
            const lint::LintReport report = lint::lintCanvas(doc.canvas);
            for (const lint::Finding& f : report.findings) {
                if (lint::noteKind(f.kind) || f.kind == lint::Finding::Kind::TrailingBlack ||
                    f.kind == lint::Finding::Kind::BlankEdgeRows)
                    continue;
                FAIL_CHECK(std::string(lint::kindName(f.kind)) << " at " << f.x << "," << f.y << ": " << f.message);
            }
            const std::vector<std::string> lines = irc::encodeCanvas(doc.canvas, {.pad = true});
            CHECK(irc::overBudget(lines, irc::kEfnetWeechatBudget).empty());
        }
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
    refused("stars", R"({"colour":0})", "\"colour\" is 0");
    refused("stars", R"({"density":1001})", "density");
    refused("stars", R"({"args":"-x"})", "\"args\" is not one stars takes");
    refused("sky", R"({"densty":40})", "\"densty\" is not one sky takes");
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
