#include "blockwright/prefab.h"

#include "blockwright/ansi.h"
#include "blockwright/generator.h"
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

namespace bw::prefab {
namespace {

[[noreturn]] void fail(const std::string& what) { throw PrefabError(what); }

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
    } else if (kind == "stars") {
        if (int(std::get<double>(p.at("colour"))) == Black)
            fail("parameter \"colour\" is 0, black, the key colour: the stars would not show");
    }
    return p;
}

// What render reads of the input: the cells' size, iCE, and the params as
// the kind's spec takes them.
struct Input {
    int width = 0, height = 0;
    bool ice = true;
    std::map<std::string, generator::ParamValue> params;
};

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

int intParam(const Input& in, const std::string& name) { return int(std::get<double>(in.params.at(name))); }
const std::string& textParam(const Input& in, const std::string& name) {
    return std::get<std::string>(in.params.at(name));
}

Cell blank() {
    Cell c;
    c.ch = U' ';
    c.fg = Color::indexed(Grey);
    c.bg = Color::indexed(Black);
    return c;
}

bool brightBackground(const Cell& c) { return c.bg.isIndexed() && c.bg.index >= 8; }

// The rung of each row above the horizon, top to bottom, from `lo` to `hi`
// (rungs on one ramp): each rung a band of rows, darkest at the top, with
// every shade rung at most 3 rows; with fewer rows than rungs, the lightest
// rungs that fit, one row each.
std::vector<int> skyRungs(int rows, int lo, int hi) {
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
    const std::vector<int> rungs = skyRungs(horizon, kRungsPerStep * lo, kRungsPerStep * hi);

    Canvas cv(in.width, in.height);
    for (int y = 0; y < in.height; ++y) {
        Cell cell = blank();
        if (y < int(rungs.size())) {
            const int r = rungs[std::size_t(y)];
            cell = rungCell(ramp, r);
            if (!in.ice && brightBackground(cell)) {
                // the nearer solid colour; a medium shade goes to the darker
                const int base = r - r % kRungsPerStep;
                cell = rungCell(ramp, r % kRungsPerStep <= 2 ? base : base + kRungsPerStep);
            }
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

} // namespace

const std::vector<std::string>& kinds() {
    static const std::vector<std::string> k{"sky", "stars"};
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
    requireKnown(kind);
    return std::string(kind == "sky" ? kSkySpec : kStarsSpec);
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
    requireKnown(kind);
    const Input in = readInput(kind, input);
    return kind == "sky" ? sky(in) : stars(in);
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
