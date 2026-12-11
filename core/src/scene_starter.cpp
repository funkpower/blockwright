#include "blockwright/scene_starter.h"

#include "blockwright/irc.h"
#include "blockwright/prefab.h"

#include <algorithm>
#include <map>
#include <utility>

namespace bw::sceneStarter {

namespace {

struct Band {
    std::string name;
    std::string kind;
    CellRect rect;
    std::string params;  // params.json
};

std::string num(int n) { return std::to_string(n); }
std::string str(std::string_view s) { return "\"" + std::string(s) + "\""; }

std::string object(const std::vector<std::pair<std::string, std::string>>& members) {
    std::string out = "{";
    for (std::size_t i = 0; i < members.size(); ++i)
        out += (i ? ", " : "") + str(members[i].first) + ": " + members[i].second;
    return out + "}";
}

void check(const Options& o) {
    if (o.width != 80 && o.width != 120)
        throw SceneStarterError("the width is " + num(o.width) + ", not 80 or 120");
    if (o.rows < kMinRows || o.rows > kMaxRows)
        throw SceneStarterError("the rows are " + num(o.rows) + ", not " + num(kMinRows) + " to " + num(kMaxRows));
    if (o.horizon < 1 || o.horizon > o.rows - 1)
        throw SceneStarterError("the horizon row is " + num(o.horizon) + ", not 1 to " + num(o.rows - 1));
    const Bands& b = o.bands;
    if (!(b.sky || b.sunMoon || b.stars || b.mountains || b.treeLines || b.ground || b.water ||
          b.smoke || b.fire || b.figures))
        throw SceneStarterError("no band is chosen");
}

std::vector<Band> bands(const Options& o) {
    const int w = o.width, rows = o.rows, hz = o.horizon;
    const bool night = o.time == Time::Night;
    std::vector<Band> out;

    if (o.bands.sky)
        out.push_back({"Sky", "sky", {0, 0, w, rows},
                       object({{"ramp", str(night || o.time == Time::Day ? "sea" : "sunset")},
                               {"time", str(timeName(o.time))},
                               {"horizon", num(hz)}})});

    if (o.bands.sunMoon) {
        // The disc is `radius` columns across and half that in rows, its
        // glow `halo` rows around it; both shrink until it fits above the
        // horizon, and the layer ends there in any case.
        int radius = w >= 120 ? 6 : 4;
        int halo = 4;
        const auto room = [&] { return hz - 1 - ((radius + 1) / 2 + halo); };
        while (room() < 0 && halo > 0)
            --halo;
        while (room() < 0 && radius > 1)
            --radius;
        const int low = std::max(0, room());  // the lowest centre row
        int x = w / 2, y = low;
        switch (o.time) {
        case Time::Dawn: x = w / 4; break;
        case Time::Day: y = low / 4; break;
        case Time::Dusk: x = w * 3 / 4; break;
        case Time::Night: x = w * 2 / 3; y = low / 3; break;
        }
        out.push_back({night ? "Moon" : "Sun", "sun-moon", {0, 0, w, hz},
                       object({{"body", str(night ? "moon" : "sun")},
                               {"radius", num(radius)},
                               {"phase", num(night ? 70 : 100)},
                               {"glow", str(night ? "steel" : "sunset")},
                               {"halo", num(halo)},
                               {"x", num(x)},
                               {"y", num(y)}})});
    }

    if (o.bands.stars) {
        const int density = night ? 20 : o.time == Time::Dusk ? 8 : 12;
        out.push_back({"Stars", "stars", {0, 0, w, hz},
                       object({{"density", num(density)}, {"seed", "1"}, {"colour", "15"}})});
    }

    if (o.bands.mountains) {
        const int h = std::max(1, hz / 2);
        out.push_back({"Mountains", "mountains", {0, hz - h, w, h},
                       object({{"height", num(h)}, {"roughness", "50"}, {"ramp", str("steel")}, {"seed", "1"}})});
    }

    if (o.bands.treeLines) {
        struct Line {
            const char* name;
            const char* depth;
            int rows, density, seed;
        };
        for (const Line& l : {Line{"Tree line (far)", "far", 3, 80, 1}, Line{"Tree line (mid)", "mid", 6, 70, 2},
                              Line{"Tree line (near)", "near", 11, 55, 3}}) {
            const int h = std::min(hz, l.rows);
            out.push_back({l.name, "tree-line", {0, hz - h, w, h},
                           object({{"depth", str(l.depth)}, {"density", num(l.density)}, {"seed", num(l.seed)}})});
        }
    }

    const int below = rows - hz;
    if (o.bands.ground)
        out.push_back({"Ground", "ground", {0, hz, w, below},
                       object({{"ramp", str("grass")}, {"texture", "true"}, {"seed", "1"}})});
    // With one row below the horizon Water would cover all of Ground, so
    // Ground keeps it.
    if (o.bands.water && !(o.bands.ground && below < 2)) {
        const int h = o.bands.ground ? std::max(1, below / 2) : below;
        out.push_back({"Water", "water", {0, rows - h, w, h},
                       object({{"ramp", str("sea")}, {"ripples", "12"}, {"seed", "1"}})});
    }

    // Fire, smoke and figures stand in the scene's foreground: on the ground
    // when there is any, on the rows below the horizon either way. Their
    // parameters are the prefabs' defaults, shrunk to fit the canvas.
    const int fireX = w / 3;
    int smokeBottom = std::min(hz, rows - 1);  // the last row the plume may use
    if (o.bands.fire) {
        const int bottom = std::min(rows - 1, hz + below / 2);
        const int fw = std::min(20, w / 2), fh = std::min(10, bottom + 1);
        out.push_back({"Fire", "fire", {fireX - fw / 2, bottom + 1 - fh, fw, fh},
                       object({{"width", num(fw)}, {"height", num(fh)}, {"ramp", str("fire")}, {"seed", "1"}})});
        smokeBottom = std::max(0, bottom - fh);  // on top of the flames
    }
    if (o.bands.smoke) {
        const int sh = std::min(12, smokeBottom + 1);
        const int sw = std::min(w / 4, 24);
        out.push_back({"Smoke", "smoke", {fireX - sw / 2, smokeBottom + 1 - sh, sw, sh},
                       object({{"height", num(sh)}, {"drift", "25"}, {"ramp", str("steel")}, {"seed", "1"}})});
    }
    if (o.bands.figures) {
        // Each figure is 7 rows by 7 columns at scale 1; the default scale 2
        // when the canvas has 14 rows, else 1.
        const int scale = rows >= 14 ? 2 : 1;
        const int fh = 7 * scale;
        if (rows < fh)
            throw SceneStarterError("the standing figures need " + num(fh) + " rows, the canvas has " + num(rows));
        out.push_back({"Figures", "figures", {0, rows - fh, w, fh},
                       object({{"count", "3"}, {"scale", num(scale)}, {"colour", "8"}, {"seed", "1"}})});
    }
    return out;
}

} // namespace

std::string_view timeName(Time time) {
    switch (time) {
    case Time::Dawn: return "dawn";
    case Time::Day: return "day";
    case Time::Dusk: return "dusk";
    case Time::Night: return "night";
    }
    return "night";
}

Bands defaultBands(Time time) {
    Bands b;
    b.stars = time == Time::Dusk || time == Time::Night;
    return b;
}

int defaultHorizon(int rows) { return std::clamp(rows * 16 / 25, 1, std::max(1, rows - 1)); }

std::vector<std::string> layerNames(const Options& options) {
    check(options);
    std::vector<std::string> names;
    for (const Band& b : bands(options))
        names.push_back(b.name);
    return names;
}

project::Project build(const Options& options, const generator::RunOptions& run) {
    check(options);
    project::Project p;
    p.ice = true;
    p.layers = LayerStack(options.width, options.rows);
    for (const Band& b : bands(options)) {
        const std::map<std::string, std::string> files{{std::string(generator::kSpecFile), prefab::spec(b.kind)},
                                                       {std::string(generator::kParamsFile), b.params}};
        generator::add(p, files, b.name, b.rect, run);
    }
    return p;
}

std::vector<irc::TxtLineSize> linesOverBudget(const project::Project& project, std::size_t budget) {
    return irc::txtOverBudget(irc::encodeCanvas(project::toAnsi(project).canvas, {.pad = true}), budget);
}

} // namespace bw::sceneStarter
