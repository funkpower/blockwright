// The Scene Starter (scene_starter.h, PLAN §12): the layers File > New from
// Scene… builds for a time of day, a horizon row and a set of bands, each a
// smart prefab's generator layer running the built-in command.

#include "blockwright/generator.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/lint_rules.h"
#include "blockwright/prefab.h"
#include "blockwright/project.h"
#include "blockwright/scene_starter.h"

#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFile>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace bw;
namespace fs = std::filesystem;
namespace ss = bw::sceneStarter;
namespace gen = bw::generator;

namespace {

// The CLI a prefab layer runs, as the app sets it from the one it ships.
struct BundledCli {
    fs::path old = gen::bundledCli();
    BundledCli() { gen::setBundledCli(fs::path(BW_CLI)); }
    ~BundledCli() { gen::setBundledCli(old); }
};

ss::Options night() {
    ss::Options o;
    o.time = ss::Time::Night;
    o.bands = {.sky = true, .sunMoon = true, .stars = true, .mountains = false, .treeLines = true, .ground = false,
               .water = false};
    return o;
}

std::vector<Layer> all(const project::Project& p) {
    std::vector<Layer> out;
    for (std::size_t i = 0; i < p.layers.size(); ++i)
        out.push_back(p.layers[i]);
    return out;
}

std::vector<std::string> names(const project::Project& p) {
    std::vector<std::string> out;
    for (const Layer& l : all(p))
        out.push_back(l.props.name);
    return out;
}

std::map<std::string, double> numbers(const project::Project& p, LayerId id) {
    const std::string json = p.files.at(gen::directory(id) + "params.json");
    const gen::Spec spec = gen::layerSpec(p, id);
    std::map<std::string, double> out;
    for (const auto& [k, v] : gen::paramValues(spec, json))
        if (const double* d = std::get_if<double>(&v))
            out[k] = *d;
    return out;
}

std::string text(const project::Project& p, LayerId id, const std::string& name) {
    const gen::Spec spec = gen::layerSpec(p, id);
    return std::get<std::string>(gen::paramValues(spec, p.files.at(gen::directory(id) + "params.json")).at(name));
}

const Layer& named(const project::Project& p, const std::string& name) {
    for (std::size_t i = 0; i < p.layers.size(); ++i)
        if (p.layers[i].props.name == name)
            return p.layers[i];
    FAIL("no layer " << name);
    throw 0;
}

} // namespace

TEST_CASE("a night scene is sky, moon, stars and three tree lines, in that order", "[scene-starter]") {
    BundledCli cli;
    const project::Project p = ss::build(night());
    CHECK(names(p) == std::vector<std::string>{"Sky", "Moon", "Stars", "Tree line (far)", "Tree line (mid)",
                                               "Tree line (near)"});
    CHECK(p.layers.width() == 80);
    CHECK(p.layers.height() == 25);
    CHECK(p.ice);
    for (const Layer& l : all(p)) {
        INFO(l.props.name);
        CHECK(l.props.kind == LayerKind::Generator);
        const gen::Spec spec = gen::layerSpec(p, l.props.id);
        CHECK(spec.command.size() == 3);
        CHECK(prefab::isPrefabCommand(spec.command));
        // exactly the built-in command, so the trust question is skipped
        CHECK(gen::runsBundledPrefab(spec));
        CHECK(p.files.at(gen::directory(l.props.id) + "generator.json") ==
              prefab::spec(spec.command[2]));
        prefab::checkPreset(spec.command[2], p.files.at(gen::directory(l.props.id) + "params.json"));
    }

    const LayerId sky = named(p, "Sky").props.id;
    CHECK(text(p, sky, "time") == "night");
    CHECK(numbers(p, sky).at("horizon") == 16);
    const Layer& moon = named(p, "Moon");
    CHECK(text(p, moon.props.id, "body") == "moon");
    const auto m = numbers(p, moon.props.id);
    CHECK(m.at("y") < 16);

    // nothing but the sky is drawn below the horizon, stars and moon included
    for (const char* n : {"Moon", "Stars"}) {
        const Layer& l = named(p, n);
        CHECK(l.props.y + l.height() <= 16);
    }
    const Canvas flat = project::toAnsi(p).canvas;
    for (int y = 16; y < flat.height(); ++y)
        for (int x = 0; x < flat.width(); ++x)
            CHECK(flat.at(x, y).ch == U' ');
    int moonCells = 0;
    for (int y = 0; y < moon.height(); ++y)
        for (int x = 0; x < moon.width(); ++x)
            if (!(moon.cells.at(x, y).ch == U' ' && moon.cells.at(x, y).bg == Color::indexed(Black)))
                ++moonCells;
    CHECK(moonCells > 0);

    // the composite lints clean and fits an IRC line
    const lint::LintReport report = lint::lintCanvas(flat);
    for (const lint::Finding& f : report.findings) {
        if (lint::noteKind(f.kind) || f.kind == lint::Finding::Kind::TrailingBlack ||
            f.kind == lint::Finding::Kind::BlankEdgeRows)
            continue;
        FAIL_CHECK(std::string(lint::kindName(f.kind)) << " at " << f.x << "," << f.y << ": " << f.message);
    }
    CHECK(irc::overBudget(irc::encodeCanvas(flat, {.pad = true}), irc::kEfnetWeechatBudget).empty());
}

TEST_CASE("every band builds, in order, for each time of day at 80 and 120 columns", "[scene-starter]") {
    BundledCli cli;
    const auto time = GENERATE(ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night);
    const int width = GENERATE(80, 120);
    ss::Options o;
    o.time = time;
    o.width = width;
    o.rows = 40;
    o.horizon = 26;
    INFO(ss::timeName(time) << " " << width);
    const project::Project p = ss::build(o);
    CHECK(p.layers.width() == width);
    const std::string body = time == ss::Time::Night ? "Moon" : "Sun";
    const std::vector<std::string> want{"Sky",  body,
                                        "Stars", "Mountains",
                                        "Tree line (far)", "Tree line (mid)",
                                        "Tree line (near)", "Ground",
                                        "Water"};
    CHECK(names(p) == want);
    CHECK(ss::layerNames(o) == want);
    CHECK(text(p, named(p, "Sky").props.id, "time") == std::string(ss::timeName(time)));
    CHECK(text(p, named(p, body).props.id, "body") == (time == ss::Time::Night ? "moon" : "sun"));
    // trees and mountains stand on the horizon, ground and water start there
    for (const char* n : {"Mountains", "Tree line (far)", "Tree line (mid)", "Tree line (near)"})
        CHECK(named(p, n).props.y + named(p, n).height() == 26);
    CHECK(named(p, "Ground").props.y == 26);
    CHECK(named(p, "Water").props.y + named(p, "Water").height() == 40);
    for (const Layer& l : all(p))
        CHECK(l.width() == width);
}

TEST_CASE("time of day sets the body, the sky's time and the star density", "[scene-starter]") {
    BundledCli cli;
    ss::Options o;
    o.bands = {.sky = true, .sunMoon = true, .stars = true, .mountains = false, .treeLines = false, .ground = false,
               .water = false};
    double nightDensity = 0, duskDensity = 0;
    double dawnX = 0, duskX = 0;
    for (ss::Time t : {ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night}) {
        o.time = t;
        const project::Project p = ss::build(o);
        const std::string body = t == ss::Time::Night ? "Moon" : "Sun";
        CHECK(text(p, named(p, "Sky").props.id, "time") == std::string(ss::timeName(t)));
        CHECK(text(p, named(p, body).props.id, "body") == (t == ss::Time::Night ? "moon" : "sun"));
        const double d = numbers(p, named(p, "Stars").props.id).at("density");
        const double x = numbers(p, named(p, body).props.id).at("x");
        const double y = numbers(p, named(p, body).props.id).at("y");
        CHECK(y < o.horizon);
        if (t == ss::Time::Night) nightDensity = d;
        if (t == ss::Time::Dusk) duskDensity = d;
        if (t == ss::Time::Dawn) dawnX = x;
        if (t == ss::Time::Dusk) duskX = x;
    }
    CHECK(nightDensity > duskDensity);
    CHECK(dawnX < duskX);
    // a dawn or dusk sun sits lower than the day's
    ss::Options d = o;
    d.time = ss::Time::Day;
    ss::Options s = o;
    s.time = ss::Time::Dusk;
    const project::Project pd = ss::build(d), ps = ss::build(s);
    CHECK(numbers(pd, named(pd, "Sun").props.id).at("y") < numbers(ps, named(ps, "Sun").props.id).at("y"));
}

TEST_CASE("only dusk and night start with stars checked", "[scene-starter]") {
    CHECK_FALSE(ss::defaultBands(ss::Time::Dawn).stars);
    CHECK_FALSE(ss::defaultBands(ss::Time::Day).stars);
    CHECK(ss::defaultBands(ss::Time::Dusk).stars);
    CHECK(ss::defaultBands(ss::Time::Night).stars);
    for (ss::Time t : {ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night}) {
        const ss::Bands b = ss::defaultBands(t);
        CHECK((b.sky && b.sunMoon && b.mountains && b.treeLines && b.ground && b.water));
    }
}

TEST_CASE("leaving a band out leaves its layer out and keeps the rest in order", "[scene-starter]") {
    BundledCli cli;
    ss::Options o;
    o.time = ss::Time::Day;
    o.bands.stars = false;
    o.bands.mountains = false;
    o.bands.water = false;
    CHECK(names(ss::build(o)) ==
          std::vector<std::string>{"Sky", "Sun", "Tree line (far)", "Tree line (mid)", "Tree line (near)", "Ground"});
    o.bands.treeLines = false;
    o.bands.sunMoon = false;
    CHECK(names(ss::build(o)) == std::vector<std::string>{"Sky", "Ground"});
    o.bands = {false, false, false, false, false, false, true};
    const project::Project p = ss::build(o);
    CHECK(names(p) == std::vector<std::string>{"Water"});
    // water alone takes all the rows below the horizon
    CHECK(p.layers[0].props.y == o.horizon);
    CHECK(p.layers[0].height() == o.rows - o.horizon);
    o.bands = {false, false, false, false, false, false, false};
    CHECK_THROWS_AS(ss::build(o), ss::SceneStarterError);
}

TEST_CASE("the horizon row is held to the rows, and every edge builds", "[scene-starter]") {
    BundledCli cli;
    ss::Options o;
    o.time = ss::Time::Night;
    o.rows = 25;
    for (int bad : {-3, 0, 25, 26, 1000}) {
        o.horizon = bad;
        INFO(bad);
        CHECK_THROWS_AS(ss::build(o), ss::SceneStarterError);
        CHECK_THROWS_AS(ss::layerNames(o), ss::SceneStarterError);
    }
    for (int width : {79, 81, 0, 100}) {
        o.horizon = 16;
        o.width = width;
        CHECK_THROWS_AS(ss::build(o), ss::SceneStarterError);
    }
    o.width = 80;
    for (int rows : {-1, 0, 1, 121}) {
        o.rows = rows;
        o.horizon = 1;
        CHECK_THROWS_AS(ss::build(o), ss::SceneStarterError);
    }
    // the first and the last row, on a tall and a two-row canvas
    for (const auto& [rows, horizon] :
         {std::pair{25, 1}, std::pair{25, 24}, std::pair{2, 1}, std::pair{120, 1}, std::pair{120, 119}}) {
        for (ss::Time t : {ss::Time::Dawn, ss::Time::Night}) {
            o.time = t;
            o.rows = rows;
            o.horizon = horizon;
            o.bands = {};
            INFO(rows << " rows, horizon " << horizon << ", " << ss::timeName(t));
            const project::Project p = ss::build(o);
            CHECK(p.layers.height() == rows);
            // with one row below the horizon Water is left out so Ground stays visible
            const bool water = horizon < rows - 1;
            CHECK(p.layers.size() == (water ? 9u : 8u));
            for (const Layer& l : all(p)) {
                INFO(l.props.name);
                CHECK(l.props.y >= 0);
                CHECK(l.props.y + l.height() <= rows);
                CHECK(l.height() >= 1);
            }
            // nothing above the ground reaches below the horizon, and the
            // ground and water are on and below it
            for (const char* n : {"Moon", "Sun", "Stars", "Mountains", "Tree line (far)", "Tree line (mid)",
                                  "Tree line (near)"}) {
                bool found = false;
                for (const Layer& l : all(p))
                    if (l.props.name == n) {
                        found = true;
                        CHECK(l.props.y + l.height() <= horizon);
                    }
                CHECK(found == (std::string(n) != (t == ss::Time::Night ? "Sun" : "Moon")));
            }
            CHECK(named(p, "Ground").props.y == horizon);
            if (water) {
                CHECK(named(p, "Water").props.y >= horizon);
                CHECK(named(p, "Water").props.y + named(p, "Water").height() == rows);
            } else {
                const auto n = names(p);
                CHECK(std::find(n.begin(), n.end(), "Water") == n.end());
            }
        }
    }
}

TEST_CASE("a built scene saves, reopens and flattens to the same composite without running anything",
          "[scene-starter]") {
    const fs::path file = fs::path(BW_TEST_TMP) / "scene-starter" / "scene.bwp";
    fs::create_directories(file.parent_path());
    Canvas before;
    {
        BundledCli cli;
        const project::Project p = ss::build(night());
        before = project::toAnsi(p).canvas;
        project::writeZip(p, file);
    }
    // no bundled CLI and none on PATH needed: reading runs no generator
    BundledCli none;
    gen::setBundledCli({});
    const project::Project q = project::read(file);
    CHECK(names(q) == std::vector<std::string>{"Sky", "Moon", "Stars", "Tree line (far)", "Tree line (mid)",
                                               "Tree line (near)"});
    CHECK(project::toAnsi(q).canvas == before);
    fs::remove(file);
}

TEST_CASE("with one row below the horizon Water leaves Ground visible", "[scene-starter]") {
    BundledCli cli;
    ss::Options o;
    o.time = ss::Time::Day;
    o.horizon = o.rows - 1;
    o.bands.ground = true;
    o.bands.water = true;
    const auto n = names(ss::build(o));
    CHECK(std::find(n.begin(), n.end(), "Ground") != n.end());
    CHECK(std::find(n.begin(), n.end(), "Water") == n.end());
    // two rows below: both fit
    o.horizon = o.rows - 2;
    const auto two = names(ss::build(o));
    CHECK(std::find(two.begin(), two.end(), "Water") != two.end());
    // Water alone still takes the row
    o.bands = {false, false, false, false, false, false, true};
    o.horizon = o.rows - 1;
    CHECK(names(ss::build(o)) == std::vector<std::string>{"Water"});
}

TEST_CASE("every 80-column scene fits the IRC budget; 120 columns reports its lines over", "[scene-starter]") {
    BundledCli cli;
    const auto time = GENERATE(ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night);
    const int width = GENERATE(80, 120);
    ss::Options o;
    o.time = time;
    o.width = width;
    o.rows = 25;
    o.horizon = ss::defaultHorizon(25);
    o.bands = ss::defaultBands(time);
    INFO(ss::timeName(time) << " " << width);
    const project::Project p = ss::build(o);
    const auto over = ss::linesOverBudget(p, irc::kEfnetWeechatBudget);
    // the same check, written out
    const auto lines = irc::encodeCanvas(project::toAnsi(p).canvas, {.pad = true});
    CHECK(over.size() == irc::txtOverBudget(lines, irc::kEfnetWeechatBudget).size());
    if (width == 80) {
        CHECK(over.empty());
    } else {
        // Sky rows are one 3-byte shade 120 times (360 bytes), so a tree line
        // or star over them pushes a row past 407: the dialog warns of these.
        CHECK_FALSE(over.empty());
        for (const auto& l : over) {
            CHECK(l.bytes > irc::kEfnetWeechatBudget);
            CHECK(l.line >= 1);
            CHECK(l.line <= 25);
        }
    }
}

namespace {

// The 80-column scene check the issue asks for: lint-clean (the notes and
// the edge findings the starter's other tests skip aside) and inside the IRC budget.
void checkCleanAndFits(const project::Project& p) {
    const Canvas flat = project::toAnsi(p).canvas;
    const lint::LintReport report = lint::lintCanvas(flat);
    for (const lint::Finding& f : report.findings) {
        if (lint::noteKind(f.kind) || f.kind == lint::Finding::Kind::TrailingBlack ||
            f.kind == lint::Finding::Kind::BlankEdgeRows)
            continue;
        FAIL_CHECK(std::string(lint::kindName(f.kind)) << " at " << f.x << "," << f.y << ": " << f.message);
    }
    CHECK(ss::linesOverBudget(p, irc::kEfnetWeechatBudget).empty());
}

int drawnCells(const Layer& l) {
    int n = 0;
    for (int y = 0; y < l.height(); ++y)
        for (int x = 0; x < l.width(); ++x)
            if (!(l.cells.at(x, y).ch == U' ' && l.cells.at(x, y).bg == Color::indexed(Black)))
                ++n;
    return n;
}

} // namespace

TEST_CASE("smoke, fire and figures are off by default and add no layer", "[scene-starter]") {
    BundledCli cli;
    const ss::Bands b;
    CHECK_FALSE(b.smoke);
    CHECK_FALSE(b.fire);
    CHECK_FALSE(b.figures);
    for (ss::Time t : {ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night}) {
        CHECK_FALSE(ss::defaultBands(t).smoke);
        CHECK_FALSE(ss::defaultBands(t).fire);
        CHECK_FALSE(ss::defaultBands(t).figures);
    }
    // an explicit off is the same project, cell for cell, as the plain options
    ss::Options o;
    o.bands = ss::defaultBands(o.time);
    ss::Options off = o;
    off.bands.smoke = off.bands.fire = off.bands.figures = false;
    CHECK(ss::layerNames(o) == ss::layerNames(off));
    CHECK(project::toAnsi(ss::build(o)).canvas == project::toAnsi(ss::build(off)).canvas);
    CHECK(ss::layerNames(o).size() == 9);
}

TEST_CASE("each of smoke, fire and figures builds alone, on its own layer, clean and in budget", "[scene-starter]") {
    BundledCli cli;
    const auto which = GENERATE(0, 1, 2);
    const auto time = GENERATE(ss::Time::Dawn, ss::Time::Night);
    ss::Options o;
    o.time = time;
    o.width = 80;
    o.bands = ss::defaultBands(time);
    const char* name = which == 0 ? "Smoke" : which == 1 ? "Fire" : "Figures";
    (which == 0 ? o.bands.smoke : which == 1 ? o.bands.fire : o.bands.figures) = true;
    INFO(name << " " << ss::timeName(time));
    const project::Project p = ss::build(o);
    const auto n = names(p);
    CHECK(n.back() == name);
    CHECK(std::count(n.begin(), n.end(), name) == 1);
    const Layer& l = named(p, name);
    CHECK(l.props.y >= 0);
    CHECK(l.props.y + l.height() <= o.rows);
    CHECK(l.props.x >= 0);
    CHECK(l.props.x + l.width() <= o.width);
    CHECK(drawnCells(l) > 0);
    CHECK(numbers(p, l.props.id).at("seed") == 1);
    checkCleanAndFits(p);
}

TEST_CASE("smoke, fire and figures together stack above the scene, clean and in budget", "[scene-starter]") {
    BundledCli cli;
    const auto time = GENERATE(ss::Time::Dawn, ss::Time::Day, ss::Time::Dusk, ss::Time::Night);
    ss::Options o;
    o.time = time;
    o.bands = ss::defaultBands(time);
    o.bands.smoke = o.bands.fire = o.bands.figures = true;
    INFO(ss::timeName(time));
    const project::Project p = ss::build(o);
    const auto n = names(p);
    REQUIRE(n.size() >= 3);
    CHECK(std::vector<std::string>(n.end() - 3, n.end()) == std::vector<std::string>{"Fire", "Smoke", "Figures"});
    // the plume stands on the flames
    const Layer& fire = named(p, "Fire");
    const Layer& smoke = named(p, "Smoke");
    CHECK(smoke.props.y + smoke.height() <= fire.props.y);
    for (const char* b : {"Fire", "Smoke", "Figures"})
        CHECK(drawnCells(named(p, b)) > 0);
    // the figures stand on the canvas's last row, the fire on the ground
    CHECK(named(p, "Figures").props.y + named(p, "Figures").height() == o.rows);
    CHECK(fire.props.y + fire.height() > o.horizon);
    checkCleanAndFits(p);
}

TEST_CASE("the three bands alone fit a 120-column canvas and small canvases degrade", "[scene-starter]") {
    BundledCli cli;
    ss::Options o;
    o.width = 120;
    o.bands = {};
    o.bands.sky = o.bands.sunMoon = o.bands.stars = o.bands.mountains = o.bands.treeLines = o.bands.ground =
        o.bands.water = false;
    o.bands.smoke = o.bands.fire = o.bands.figures = true;
    const project::Project p = ss::build(o);
    CHECK(names(p) == std::vector<std::string>{"Fire", "Smoke", "Figures"});
    CHECK(ss::linesOverBudget(p, irc::kEfnetWeechatBudget).empty());

    // 10 rows: figures drop to scale 1; flames and plume shrink to fit
    o.width = 80;
    o.rows = 10;
    o.horizon = 6;
    const project::Project small = ss::build(o);
    CHECK(numbers(small, named(small, "Figures").props.id).at("scale") == 1);
    for (const Layer& l : all(small)) {
        CHECK(l.props.y >= 0);
        CHECK(l.props.y + l.height() <= 10);
    }
    // under 7 rows the figures don't fit, and the starter says so
    o.rows = 6;
    o.horizon = 3;
    CHECK_THROWS_AS(ss::build(o), ss::SceneStarterError);
    CHECK_THROWS_WITH(ss::build(o), "the standing figures need 7 rows, the canvas has 6");
    o.bands.figures = false;
    CHECK_NOTHROW(ss::build(o));
}
