#include "blockwright/prefab.h"

#include "prefab_kit.h"

#include "blockwright/ansi.h"
#include "blockwright/generator.h"
#include "blockwright/halfblock.h"
#include "blockwright/ramp.h"
#include "blockwright/sauce.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace bw::prefab {

namespace detail {

void fail(const std::string& what) { throw PrefabError(what); }
void failSize(const std::string& what) { throw PrefabSizeError(what); }

int intParam(const Input& in, const std::string& name) { return int(std::get<double>(in.params.at(name))); }
bool boolParam(const Input& in, const std::string& name) { return std::get<bool>(in.params.at(name)); }
const std::string& textParam(const Input& in, const std::string& name) {
    return std::get<std::string>(in.params.at(name));
}
Ramp rampParam(const Input& in, const std::string& name) { return *findRamp(textParam(in, name)); }

Cell blank() {
    Cell c;
    c.ch = U' ';
    c.fg = Color::indexed(Grey);
    c.bg = Color::indexed(Black);
    return c;
}

bool brightBackground(const Cell& c) { return c.bg.isIndexed() && c.bg.index >= 8; }

std::vector<int> bandRungs(int rows, int lo, int hi) {
    std::vector<int> out;
    const int n = hi - lo + 1;
    if (rows <= 0)
        return out;
    if (rows <= n) {
        for (int y = 0; y < rows; ++y)
            out.push_back(hi - (rows - 1 - y));
        return out;
    }
    std::vector<int> width(std::size_t(n), 0);
    bool tooWide = false;
    for (int i = 0; i < n; ++i) {
        width[std::size_t(i)] = rows * (i + 1) / n - rows * i / n;
        if ((lo + i) % kRungsPerStep != 0 && width[std::size_t(i)] > 3)
            tooWide = true;
    }
    if (tooWide) {
        // 3 rows a shade; the solid colours share the rest evenly.
        int solids = 0;
        for (int i = 0; i < n; ++i)
            solids += (lo + i) % kRungsPerStep == 0;
        const int rest = rows - 3 * (n - solids);
        int j = 0;
        for (int i = 0; i < n; ++i) {
            if ((lo + i) % kRungsPerStep != 0) {
                width[std::size_t(i)] = 3;
                continue;
            }
            width[std::size_t(i)] = rest * (j + 1) / solids - rest * j / solids;
            ++j;
        }
    }
    for (int i = 0; i < n; ++i)
        out.insert(out.end(), std::size_t(width[std::size_t(i)]), lo + i);
    return out;
}

Cell rungCellFor(const Ramp& ramp, int r, bool ice) {
    Cell cell = rungCell(ramp, r);
    if (!ice && brightBackground(cell)) {
        // the nearer solid colour; a medium shade goes to the darker
        const int base = r - r % kRungsPerStep;
        cell = rungCell(ramp, r % kRungsPerStep <= 2 ? base : base + kRungsPerStep);
    }
    return cell;
}

std::uint64_t hashAt(std::uint64_t seed, std::uint64_t stream, std::int64_t a, std::int64_t b) {
    return mix64(seed ^ mix64(stream << 48 ^ std::uint64_t(a) << 24 ^ std::uint64_t(b)));
}

int valueNoise(std::uint64_t seed, std::uint64_t stream, int at, int period, int amplitude) {
    const auto value = [&](std::int64_t i) {
        return int(hashAt(seed, stream, i) % std::uint64_t(amplitude + 1));
    };
    // floor division, so the knots run on below 0 the same way
    const std::int64_t i = at >= 0 ? at / period : -((-std::int64_t(at) + period - 1) / period);
    const int t = int(std::int64_t(at) - i * period);
    const int a = value(i), b = value(i + 1);
    return a + (b - a) * t / period;
}

void lowerLonePeaks(std::vector<int>& r, int w, int h, int floor) {
    const auto at = [&](int x, int y) { return r[std::size_t(y) * std::size_t(w) + std::size_t(x)]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int v = at(x, y);
            if (v <= floor)
                continue;
            int seen = 0, lower = 0;
            for (const auto [nx, ny] : {std::pair{x - 1, y}, std::pair{x + 1, y}, std::pair{x, y - 1}, std::pair{x, y + 1}})
                if (nx >= 0 && ny >= 0 && nx < w && ny < h) {
                    ++seen;
                    lower += at(nx, ny) < v;
                }
            // one pass is enough: the cell's neighbours are level with it now
            if (seen >= 3 && lower == seen)
                r[std::size_t(y) * std::size_t(w) + std::size_t(x)] = v - 1;
        }
}

void narrowWideRungs(std::vector<int>& r, int w, int h, int floor) {
    const auto at = [&](int x, int y) -> int& { return r[std::size_t(y) * std::size_t(w) + std::size_t(x)]; };
    const auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h; };
    const auto val = [&](int x, int y) { return in(x, y) ? at(x, y) : 0; };
    // each cell lowered ends a run, and values only fall, so this ends
    for (bool changed = true; changed;) {
        changed = false;
        for (int pass = 0; pass < 2; ++pass) {  // along rows, then down columns
            const int lines = pass == 0 ? h : w, len = pass == 0 ? w : h;
            const auto cell = [&](int line, int i) -> int& { return pass == 0 ? at(i, line) : at(line, i); };
            for (int line = 0; line < lines; ++line)
                for (int a = 0, b = 0; a < len; a = b) {
                    const int v = cell(line, a);
                    for (b = a + 1; b < len && cell(line, b) == v; ++b) {}
                    if (v <= floor || b - a <= 3)
                        continue;
                    const int before = a > 0 ? cell(line, a - 1) : 0, after = b < len ? cell(line, b) : 0;
                    if (!((before < v && after > v) || (before > v && after < v)))
                        continue;  // not a step of a gradient
                    // wide only where the rung is also long the other way
                    bool tall = false;
                    for (int i = a; i < b && !tall; ++i) {
                        int n = 1;
                        for (int k = 1; in(pass == 0 ? i : line + k, pass == 0 ? line + k : i) &&
                                        val(pass == 0 ? i : line + k, pass == 0 ? line + k : i) == v; ++k)
                            ++n;
                        for (int k = 1; in(pass == 0 ? i : line - k, pass == 0 ? line - k : i) &&
                                        val(pass == 0 ? i : line - k, pass == 0 ? line - k : i) == v; ++k)
                            ++n;
                        tall = n > 3;
                    }
                    if (!tall)
                        continue;
                    // the cells at the low end drop to the rung below
                    if (before < v)
                        for (int i = a; i < b - 3; ++i)
                            cell(line, i) = v - 1;
                    else
                        for (int i = a + 3; i < b; ++i)
                            cell(line, i) = v - 1;
                    changed = true;
                }
        }
        oneRungApart(r, w, h);
        lowerLonePeaks(r, w, h, floor);
    }
}

void noLoneSpikes(std::vector<int>& v) {
    // each clamp lowers the total variation, so this ends
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t i = 1; i + 1 < v.size(); ++i) {
            const int a = v[i - 1], b = v[i + 1];
            const int c = std::clamp(v[i], std::min(a, b), std::max(a, b));
            changed = changed || c != v[i];
            v[i] = c;
        }
    }
}

void oneRungApart(std::vector<int>& r, int w, int h) {
    const auto at = [&](int x, int y) -> int& { return r[std::size_t(y) * std::size_t(w) + std::size_t(x)]; };
    // two passes give the city-block distance transform exactly
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (x > 0)
                at(x, y) = std::min(at(x, y), at(x - 1, y) + 1);
            if (y > 0)
                at(x, y) = std::min(at(x, y), at(x, y - 1) + 1);
        }
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x) {
            if (x + 1 < w)
                at(x, y) = std::min(at(x, y), at(x + 1, y) + 1);
            if (y + 1 < h)
                at(x, y) = std::min(at(x, y), at(x, y + 1) + 1);
        }
}

Pixels::Pixels(int width, int rows)
    : w(width), h(rows * 2), p(std::size_t(width) * std::size_t(rows) * 2, -1) {}

Canvas Pixels::cells(bool ice) const {
    const int rows = h / 2;
    Canvas cv(w, rows);
    for (int r = 0; r < rows; ++r)
        for (int x = 0; x < w; ++x) {
            const int t = at(x, 2 * r), b = at(x, 2 * r + 1);
            if (t < 0 && b < 0) {
                cv.at(x, r) = blank();
                continue;
            }
            Cell c = halfBlockCell(HalfPair{std::uint8_t(std::max(t, 0)), std::uint8_t(std::max(b, 0))}, ice);
            if (c.ch == U' ' && c.bg == Color::indexed(Black)) {
                // black drawn inside a shape is a black full block, not a hole
                c.ch = kFullBlock;
                c.fg = Color::indexed(Black);
            }
            cv.at(x, r) = c;
        }
    return cv;
}

} // namespace detail

namespace {

using namespace detail;

std::string kindList() {
    std::string s;
    const auto& k = kinds();
    for (std::size_t i = 0; i < k.size(); ++i)
        s += (i == 0 ? "" : i + 1 == k.size() ? " or " : ", ") + k[i];
    return s;
}

void requireKnown(std::string_view kind) {
    if (!known(kind))
        fail("no prefab \"" + std::string(kind) + "\": the kinds are " + kindList());
}

constexpr std::string_view kSkySpec = R"json({
  "command": ["blockwright-cli", "prefab", "sky"],
  "key": 0,
  "params": [
    {"name": "ramp", "type": "ramp", "label": "Ramp", "default": "sunset"},
    {"name": "time", "type": "text", "label": "Time of day (dawn, day, dusk or night)", "default": "dusk"},
    {"name": "horizon", "type": "integer", "label": "Horizon row", "min": 0, "max": 5000, "default": 16}
  ]
}
)json";

constexpr std::string_view kStarsSpec = R"json({
  "command": ["blockwright-cli", "prefab", "stars"],
  "key": 0,
  "params": [
    {"name": "density", "type": "integer", "label": "Stars per 1000 cells", "min": 0, "max": 1000, "default": 15},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1},
    {"name": "colour", "type": "colour", "label": "Colour", "default": 15}
  ]
}
)json";

constexpr std::string_view kSunMoonSpec = R"json({
  "command": ["blockwright-cli", "prefab", "sun-moon"],
  "key": 0,
  "params": [
    {"name": "body", "type": "text", "label": "Body (sun or moon)", "default": "moon"},
    {"name": "radius", "type": "integer", "label": "Radius (columns)", "min": 1, "max": 100, "default": 4},
    {"name": "phase", "type": "integer", "label": "Moon lit (percent, 100 full, 0 new)", "min": 0, "max": 100, "default": 100},
    {"name": "glow", "type": "ramp", "label": "Glow ramp", "default": "steel"},
    {"name": "halo", "type": "integer", "label": "Glow (rows)", "min": 0, "max": 20, "default": 4},
    {"name": "x", "type": "integer", "label": "Centre column", "min": 0, "max": 399, "default": 60},
    {"name": "y", "type": "integer", "label": "Centre row", "min": 0, "max": 4999, "default": 5}
  ]
}
)json";

constexpr std::string_view kMountainsSpec = R"json({
  "command": ["blockwright-cli", "prefab", "mountains"],
  "key": 0,
  "params": [
    {"name": "height", "type": "integer", "label": "Height (rows)", "min": 1, "max": 5000, "default": 10},
    {"name": "roughness", "type": "integer", "label": "Roughness (0 smooth to 100 jagged)", "min": 0, "max": 100, "default": 50},
    {"name": "ramp", "type": "ramp", "label": "Light and shadow", "default": "steel"},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kTreeLineSpec = R"json({
  "command": ["blockwright-cli", "prefab", "tree-line"],
  "key": 0,
  "params": [
    {"name": "depth", "type": "text", "label": "Depth (far, mid or near)", "default": "mid"},
    {"name": "density", "type": "integer", "label": "Density (percent)", "min": 0, "max": 100, "default": 70},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kGroundSpec = R"json({
  "command": ["blockwright-cli", "prefab", "ground"],
  "key": 0,
  "params": [
    {"name": "ramp", "type": "ramp", "label": "Ramp", "default": "grass"},
    {"name": "texture", "type": "boolean", "label": "Texture", "default": true},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kWaterSpec = R"json({
  "command": ["blockwright-cli", "prefab", "water"],
  "key": 0,
  "params": [
    {"name": "ramp", "type": "ramp", "label": "Ramp", "default": "sea"},
    {"name": "ripples", "type": "integer", "label": "Ripples per 100 cells", "min": 0, "max": 100, "default": 12},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kSmokeSpec = R"json({
  "command": ["blockwright-cli", "prefab", "smoke"],
  "key": 0,
  "params": [
    {"name": "height", "type": "integer", "label": "Height (rows)", "min": 1, "max": 5000, "default": 12},
    {"name": "drift", "type": "integer", "label": "Drift (-100 left to 100 right)", "min": -100, "max": 100, "default": 25},
    {"name": "ramp", "type": "ramp", "label": "Ramp", "default": "steel"},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kFireSpec = R"json({
  "command": ["blockwright-cli", "prefab", "fire"],
  "key": 0,
  "params": [
    {"name": "width", "type": "integer", "label": "Width (columns)", "min": 1, "max": 400, "default": 20},
    {"name": "height", "type": "integer", "label": "Height (rows)", "min": 1, "max": 5000, "default": 10},
    {"name": "ramp", "type": "ramp", "label": "Ramp", "default": "fire"},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

constexpr std::string_view kFiguresSpec = R"json({
  "command": ["blockwright-cli", "prefab", "figures"],
  "key": 0,
  "params": [
    {"name": "count", "type": "integer", "label": "Figures", "min": 1, "max": 50, "default": 3},
    {"name": "scale", "type": "integer", "label": "Scale", "min": 1, "max": 8, "default": 2},
    {"name": "colour", "type": "colour", "label": "Colour", "default": 8},
    {"name": "seed", "type": "integer", "label": "Seed", "default": 1}
  ]
}
)json";

// `paramsJson` as `kind` draws with it: checked by the kind's spec
// (generator::checkedParams: types, ranges, defaults), then for the values
// the kind itself can't draw with. Every check on a preset's values is here,
// so render, the CLI and checkPreset refuse the same ones.
std::map<std::string, generator::ParamValue> drawParams(std::string_view kind, std::string_view paramsJson) {
    std::map<std::string, generator::ParamValue> p;
    try {
        p = generator::checkedParams(generator::parseSpec(spec(kind)), paramsJson);
    } catch (const generator::GeneratorError& e) {
        fail(e.what());
    }
    if (kind == "sky") {
        const std::string& time = std::get<std::string>(p.at("time"));
        if (time != "dawn" && time != "day" && time != "dusk" && time != "night")
            fail("parameter \"time\" is \"" + time + "\", not dawn, day, dusk or night");
    } else if (kind == "sun-moon") {
        const std::string& body = std::get<std::string>(p.at("body"));
        if (body != "sun" && body != "moon")
            fail("parameter \"body\" is \"" + body + "\", not sun or moon");
    } else if (kind == "tree-line") {
        const std::string& depth = std::get<std::string>(p.at("depth"));
        if (depth != "far" && depth != "mid" && depth != "near")
            fail("parameter \"depth\" is \"" + depth + "\", not far, mid or near");
    } else if (kind == "stars" || kind == "figures") {
        if (int(std::get<double>(p.at("colour"))) == Black)
            fail("parameter \"colour\" is 0, black, the key colour: the " + std::string(kind) + " would not show");
    }
    return p;
}

using detail::Input;

int sizeFrom(const QJsonObject& o, const char* key, const std::string& where) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull())
        return 0;
    const double d = v.toDouble(-1);
    if (!v.isDouble() || d < 0 || d != std::floor(d) || d > 1e9)
        fail("input: " + where + "." + key + " is not a whole number from 0 up");
    return int(d);
}

Input readInput(std::string_view kind, std::string_view json) {
    QJsonParseError err{};
    const QJsonDocument doc =
        QJsonDocument::fromJson(QByteArray(json.data(), qsizetype(json.size())), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        fail("input is not a JSON object");
    const QJsonObject o = doc.object();
    const QJsonValue canvas = o.value(QLatin1String("canvas"));
    if (!canvas.isObject())
        fail("input has no \"canvas\" object");
    const QJsonObject c = canvas.toObject();
    const QJsonObject l = o.value(QLatin1String("layer")).toObject();
    const QJsonValue params = o.value(QLatin1String("params"));
    if (!params.isUndefined() && !params.isNull() && !params.isObject())
        fail("input: \"params\" is not an object");

    Input in;
    const int lw = sizeFrom(l, "width", "layer"), lh = sizeFrom(l, "height", "layer");
    in.width = lw > 0 ? lw : sizeFrom(c, "width", "canvas");
    in.height = lh > 0 ? lh : sizeFrom(c, "height", "canvas");
    if (in.width < 1 || in.width > kMaxColumns)
        fail("input: the width is " + std::to_string(in.width) + ", not 1 to " + std::to_string(kMaxColumns));
    if (in.height < 1 || in.height > kMaxRows)
        fail("input: the height is " + std::to_string(in.height) + ", not 1 to " + std::to_string(kMaxRows));
    const QJsonValue ice = c.value(QLatin1String("ice"));
    in.ice = ice.isBool() ? ice.toBool() : true;

    const QByteArray p = QJsonDocument(params.toObject()).toJson(QJsonDocument::Compact);
    in.params = drawParams(kind, std::string_view(p.constData(), std::size_t(p.size())));
    return in;
}

Canvas sky(const Input& in) {
    const Ramp ramp = *findRamp(textParam(in, "ramp"));
    const std::string& time = textParam(in, "time");
    const int last = int(ramp.colours.size()) - 1;
    int lo = 0, hi = last;
    if (time == "night") {
        hi = std::max(1, last / 2);
    } else if (time == "dawn") {
        lo = std::min(1, last - 1);
    } else if (time == "day") {
        lo = std::min(last / 2, last - 1);
    }  // dusk: all of it (drawParams refused any other time)
    const int horizon = std::min(intParam(in, "horizon"), in.height);
    const std::vector<int> rungs = bandRungs(horizon, kRungsPerStep * lo, kRungsPerStep * hi);

    Canvas cv(in.width, in.height);
    for (int y = 0; y < in.height; ++y) {
        Cell cell = blank();
        if (y < int(rungs.size())) {
            const int r = rungs[std::size_t(y)];
            cell = rungCellFor(ramp, r, in.ice);
            if (solidColour(cell) == std::optional<std::uint8_t>(Black))
                cell = blank();
        }
        for (int x = 0; x < in.width; ++x)
            cv.at(x, y) = cell;
    }
    return cv;
}

Canvas stars(const Input& in) {
    const int density = intParam(in, "density");
    const auto seed = std::uint64_t(std::int64_t(intParam(in, "seed")));
    const int colour = intParam(in, "colour");  // never 0: drawParams refused it
    const std::uint64_t s = mix64(seed);
    Canvas cv(in.width, in.height);
    for (int y = 0; y < in.height; ++y) {
        bool previous = false;
        for (int x = 0; x < in.width; ++x) {
            Cell cell = blank();
            const std::uint64_t h = mix64(s ^ (std::uint64_t(y) << 32 | std::uint64_t(x)));
            const bool star = !previous && int(h % 1000) < density;
            if (star) {
                const unsigned pick = unsigned(h >> 32) % 16;
                cell.ch = pick < 11 ? U'·' : pick < 14 ? U'.' : pick < 15 ? U'+' : U'*';
                cell.fg = Color::indexed(std::uint8_t(colour));
            }
            previous = star;
            cv.at(x, y) = cell;
        }
    }
    return cv;
}

struct Kind {
    std::string_view name, spec;
    Canvas (*draw)(const Input&);
};

// In the order --list prints them.
const std::vector<Kind>& table() {
    static const std::vector<Kind> t{
        {"sky", kSkySpec, sky},
        {"stars", kStarsSpec, stars},
        {"sun-moon", kSunMoonSpec, sunMoon},
        {"mountains", kMountainsSpec, mountains},
        {"tree-line", kTreeLineSpec, treeLine},
        {"ground", kGroundSpec, ground},
        {"water", kWaterSpec, water},
        {"smoke", kSmokeSpec, smoke},
        {"fire", kFireSpec, fire},
        {"figures", kFiguresSpec, figures},
    };
    return t;
}

const Kind& kindOf(std::string_view kind) {
    requireKnown(kind);
    for (const Kind& k : table())
        if (k.name == kind)
            return k;
    fail("no prefab");  // not reached: requireKnown threw
}

} // namespace

const std::vector<std::string>& kinds() {
    static const std::vector<std::string> k = [] {
        std::vector<std::string> out;
        for (const Kind& t : table())
            out.emplace_back(t.name);
        return out;
    }();
    return k;
}

bool known(std::string_view kind) {
    const auto& k = kinds();
    return std::find(k.begin(), k.end(), kind) != k.end();
}

bool isPrefabCommand(const std::vector<std::string>& command) {
    return command.size() == 3 && command[0] == kProgram && command[1] == kSubcommand && known(command[2]);
}

std::string spec(std::string_view kind) {
    return std::string(kindOf(kind).spec);
}

void checkPreset(std::string_view kind, std::string_view paramsJson) {
    requireKnown(kind);
    drawParams(kind, paramsJson);
    const QJsonObject o =
        QJsonDocument::fromJson(QByteArray(paramsJson.data(), qsizetype(paramsJson.size()))).object();
    const generator::Spec s = generator::parseSpec(spec(kind));
    std::string names;
    for (const generator::Param& p : s.params)
        names += (names.empty() ? "" : ", ") + p.name;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const std::string key = it.key().toStdString();
        if (std::none_of(s.params.begin(), s.params.end(), [&](const generator::Param& p) { return p.name == key; }))
            fail("parameter \"" + key + "\" is not one " + std::string(kind) + " takes (" + names + ")");
    }
}

Canvas render(std::string_view kind, std::string_view input) {
    const Kind& k = kindOf(kind);
    return k.draw(readInput(kind, input));
}

std::string renderAns(std::string_view kind, std::string_view input) {
    AnsiDocument doc;
    doc.canvas = render(kind, input);
    Sauce sauce;  // no date: the same input, the same bytes, any day
    sauce.tinfo1 = std::uint16_t(doc.canvas.width());
    sauce.tinfo2 = std::uint16_t(doc.canvas.height());
    doc.sauce = sauce;
    doc.ice = false;  // on only where a cell has a bright background
    return writeAnsi(doc).bytes;
}

std::uint64_t mix64(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

} // namespace bw::prefab
