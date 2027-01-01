// Text styles (PLAN §15): each effect's mask on a fixture word in a bundled
// pixel face and in the TheDraw test fonts, the fixed draw order, iCE on and
// off, lint, property undo, the project file, Bake, and the stacks refused.

#include "blockwright/text_style.h"

#include "blockwright/big_text.h"
#include "blockwright/composite.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/halfblock.h"
#include "blockwright/lint.h"
#include "blockwright/lint_rules.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"
#include "blockwright/style_draw.h"
#include "blockwright/tdf.h"
#include "blockwright/text.h"
#include "util.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>
#include <zip.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace bw;
using bw::project::Entries;
using bw::project::Project;
using bw::project::ProjectError;
namespace fs = std::filesystem;

namespace {

constexpr int kNone = -1;   // no pixel: transparent, or black

// The colour each half-block pixel of a canvas shows, two pixel rows a cell.
struct Pixels {
    int width = 0, height = 0;
    std::vector<int> colours;
    int at(int x, int y) const {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return kNone;
        return colours[static_cast<std::size_t>(y) * width + x];
    }
    bool ink(int x, int y) const { return at(x, y) != kNone; }
    bool cellInk(int x, int y) const { return ink(x, 2 * y) || ink(x, 2 * y + 1); }
    bool fullCell(int x, int y) const { return ink(x, 2 * y) && ink(x, 2 * y + 1); }
};

TextSource word(std::u32string text, std::string face = "block", std::uint8_t colour = White) {
    TextSource s;
    s.text = std::move(text);
    s.face.name = std::move(face);
    s.colour = colour;
    return s;
}

Effect on(EffectSettings s) { return Effect{true, std::move(s)}; }

TextStyle styleOf(std::vector<EffectSettings> settings) {
    TextStyle s;
    for (EffectSettings& e : settings)
        s.effects.push_back(on(std::move(e)));
    return s;
}

const Ramp& steel() {
    static const Ramp r = *findRamp("steel");
    return r;
}

Canvas plain(const TextSource& s, const Face& face) { return renderText(s, face).cells; }
Canvas plain(const TextSource& s) { return plain(s, *findFace(s.face)); }
Canvas styled(const TextSource& s, const TextStyle& style, const Face& face, bool ice = true) {
    return renderStyledText(s, style, face, ice).cells;
}
Canvas styled(const TextSource& s, const TextStyle& style, bool ice = true) {
    return styled(s, style, *findFace(s.face), ice);
}

// The TheDraw test font in `file` (tests/data/tdf).
std::unique_ptr<Face> tdf(const char* file) {
    auto fonts = readTdfFile(bwtest::dataDir() / "tdf" / file);
    REQUIRE(fonts.size() == 1);
    return tdfFace(std::move(fonts[0]));
}

// A stack of every effect, as an app would offer it.
TextStyle everyEffect() {
    return styleOf({PlateEffect{Blue, 1}, GlowEffect{"steel", 2, 2}, ShadowEffect{ShadowForm::Drop, Compass::SE, 1, DarkGrey},
                    OutlineEffect{OutlineForm::Pixels, Cyan}, FillEffect{FillMode::Rows, Grey, "steel"},
                    ShadeEffect{"steel", Compass::N}, BevelEffect{"steel", Compass::NW}});
}

// A cells layer of two full-block letters' worth of cells, for the styles
// the compositor draws.
Layer blockLayer(int x = 10, int y = 5) {
    Layer l = makeLayer(LayerKind::Cells, 7, 4, "blocks", x, y);
    for (int cy = 1; cy <= 2; ++cy)
        for (int cx : {1, 2, 4, 5})
            l.cells.at(cx, cy) = Cell{kFullBlock, Color::indexed(Grey), Color::indexed(Black), 0, false};
    return l;
}

Layer pixelLayer() {
    Layer l = makeLayer(LayerKind::Pixels, 6, 4, "pixels", 3, 3);
    for (int py = 2; py <= 5; ++py)
        for (int px = 2; px <= 3; ++px)
            l.cells.at(px, py / 2) = setLayerPixel(l.cells.at(px, py / 2), py & 1, Yellow);
    return l;
}

Layer liveStyled(const TextSource& s, const TextStyle& style, int x = 2, int y = 1) {
    Layer l = makeTextLayer(s, "title", x, y);
    LayerProperties p = l.props;
    p.style = style;
    applyLayerProperties(l, p);
    return l;
}

std::string json(const QJsonObject& o) {
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

QJsonObject object(const std::string& text) {
    return QJsonDocument::fromJson(QByteArray(text.data(), static_cast<qsizetype>(text.size()))).object();
}

std::string layerPath(const Layer& l) { return "layers/" + std::to_string(l.props.id) + ".json"; }

// The cells 04dac94's Glow draws round a cells layer's ink, as that build
// drew them: each cell `d` cells (Chebyshev) from the nearest ink lights
// rung d of the ring, counters included, the ring next to the ink at the
// width's rung. Its rungs are the ones the current Glow walks with the
// brightness at the width, so each is read off a dot whose rings all reach
// the halo's edge, where the two builds draw alike.
Canvas olderGlow(const Canvas& source, const GlowEffect& g, bool ice) {
    const int n = 2 * g.width + 3, c = g.width + 1;
    LayerStack dotStack(n, n);
    Layer dot = makeLayer(LayerKind::Cells, n, n, "dot", 0, 0);
    dot.cells.at(c, c) = Cell{kFullBlock, Color::indexed(White), Color::indexed(Black), 0, false};
    const LayerId dotId = dotStack.add(dot);
    dotStack.find(dotId)->props.style = styleOf({GlowEffect{g.ramp, g.width, g.width}});
    const Canvas rings = composite(dotStack, CompositeOptions{ice, Cell{}});

    Canvas out = source;
    for (int y = 0; y < source.height(); ++y)
        for (int x = 0; x < source.width(); ++x) {
            if (!source.at(x, y).transparent)
                continue;
            int d = g.width + 1;
            for (int sy = 0; sy < source.height(); ++sy)
                for (int sx = 0; sx < source.width(); ++sx)
                    if (!source.at(sx, sy).transparent)
                        d = std::min(d, std::max(std::abs(sx - x), std::abs(sy - y)));
            if (d <= g.width)
                out.at(x, y) = rings.at(c + d, c);
        }
    return out;
}

// What 04dac94's reader, the last before 3.0, shows of a file: nothing when
// its version gate refuses it (it reads 1.x and 2.x), else the file read as
// that reader reads it, each Glow's "brightness" dropped so the ring next to
// the letters lights at the width's rung, and a cells layer's Glow drawn as
// olderGlow draws it. Live text's saved cells already show its Glow. It
// simulates a Glow alone on a cells layer of full blocks and transparent
// cells, and fails the test on anything else.
std::optional<Canvas> olderReaderShows(Entries e, bool ice) {
    const int major = object(e.at("manifest.json")).value("version").toString().section('.', 0, 0).toInt();
    if (major != 1 && major != 2)
        return std::nullopt;
    const auto strip = [](QJsonObject style) {
        QJsonArray effects = style.value("effects").toArray();
        for (auto&& v : effects) {
            QJsonObject effect = v.toObject();
            effect.remove("brightness");
            v = effect;
        }
        style["effects"] = effects;
        return style;
    };
    for (auto& [path, bytes] : e) {
        if (!path.starts_with("layers/") || !path.ends_with(".json"))
            continue;
        QJsonObject layer = object(bytes);
        if (layer.contains("style"))
            layer["style"] = strip(layer.value("style").toObject());
        for (const char* key : {"bigSource", "bigRainbowSource"})
            if (QJsonObject big = layer.value(key).toObject(); big.contains("style")) {
                big["style"] = strip(big.value("style").toObject());
                layer[key] = big;
            }
        bytes = json(layer);
    }
    Project q = project::decode(e);
    std::vector<LayerId> ids;
    for (const Layer& l : q.layers.layers())
        ids.push_back(l.props.id);
    for (const LayerId id : ids) {
        Layer& l = *q.layers.find(id);
        if (!l.props.style || l.props.text)
            continue;
        const auto* g = l.props.style->get<GlowEffect>();  // the enabled one
        if (!g)
            continue;
        const auto enabled = std::count_if(l.props.style->effects.begin(), l.props.style->effects.end(),
                                           [](const Effect& x) { return x.enabled; });
        REQUIRE(enabled == 1);
        REQUIRE(l.props.kind == LayerKind::Cells);
        for (int y = 0; y < l.cells.height(); ++y)
            for (int x = 0; x < l.cells.width(); ++x) {
                const Cell& cell = l.cells.at(x, y);
                REQUIRE((cell.transparent || (cell.ch == kFullBlock && cell.fg != Color::indexed(Black))));
            }
        l.cells = olderGlow(l.cells, *g, ice);
        l.props.style.reset();
    }
    return composite(q.layers, CompositeOptions{ice, Cell{}});
}

// The entries a zip or directory save wrote.
Entries savedEntries(const fs::path& path) {
    Entries out;
    if (fs::is_directory(path)) {
        for (const auto& f : fs::recursive_directory_iterator(path))
            if (f.is_regular_file())
                out[fs::relative(f.path(), path).generic_string()] = bwtest::readFile(f.path());
        return out;
    }
    int err = 0;
    zip_t* z = zip_open(path.string().c_str(), ZIP_RDONLY, &err);
    REQUIRE(z);
    bool ok = true;
    for (zip_int64_t i = 0; ok && i < zip_get_num_entries(z, 0); ++i) {
        zip_stat_t st;
        zip_stat_init(&st);
        ok = zip_stat_index(z, zip_uint64_t(i), 0, &st) == 0;
        if (!ok || std::string_view(st.name).ends_with('/'))
            continue;
        std::string bytes(static_cast<std::size_t>(st.size), '\0');
        zip_file_t* f = zip_fopen_index(z, zip_uint64_t(i), 0);
        ok = f && zip_fread(f, bytes.data(), st.size) == zip_int64_t(st.size);
        if (f)
            zip_fclose(f);
        out[st.name] = std::move(bytes);
    }
    zip_discard(z);
    REQUIRE(ok);
    return out;
}

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "text_style" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("Bake keeps the styled cells and drops the style; undo gives the style back", "[style][bake][undo]") {
    LayerStack stack(80, 25);
    const LayerId textId = stack.add(liveStyled(word(U"funk", "block"), everyEffect(), 2, 1));
    const LayerId cellsId = stack.add(blockLayer(40, 10));
    {
        Layer& c = *stack.find(cellsId);
        LayerProperties p = c.props;
        p.style = everyEffect();
        applyLayerProperties(c, p);
    }
    const LayerId pixelsId = stack.add(pixelLayer());
    {
        Layer& c = *stack.find(pixelsId);
        LayerProperties p = c.props;
        p.style = styleOf({OutlineEffect{OutlineForm::Pixels, Blue}});
        // clear of the text: baked, it is a cells layer, which covers text
        // as a pixel layer doesn't
        p.x = 60;
        p.y = 15;
        applyLayerProperties(c, p);
    }
    for (const bool ice : {true, false}) {
        const Canvas before = composite(stack, CompositeOptions{ice, Cell{}});
        for (const LayerId id : {textId, cellsId, pixelsId}) {
            INFO(int(id) << " iCE " << ice);
            const Layer live = *stack.find(id);
            const LayerPropsEdit e = bakeEdit(live, ice);
            applyEdit(stack, e);
            const Layer baked = *stack.find(id);
            CHECK(baked.props.kind == LayerKind::Cells);
            CHECK_FALSE(baked.props.style);
            CHECK_FALSE(baked.props.text);
            // a live text layer's style is in its cells already
            CHECK(baked.cells == (styledAtComposite(live.props) ? styledCells(live, ice) : live.cells));
            CHECK(baked == bake(live, ice));
            CHECK(composite(stack, CompositeOptions{ice, Cell{}}) == before);
            applyEdit(stack, e, true);
            CHECK(*stack.find(id) == live);
            applyEdit(stack, e);
            CHECK(*stack.find(id) == baked);
            applyEdit(stack, e, true);
        }
    }
}

TEST_CASE("the stack is saved in the layer file and reopens to the same cells", "[style][project]") {
    Project p;
    p.layers = LayerStack(80, 25);
    TextStyle listed = everyEffect();
    std::reverse(listed.effects.begin(), listed.effects.end());  // kept in its order
    listed.effects[2].enabled = false;
    const LayerId textId = p.layers.add(liveStyled(word(U"funk", "block"), listed));

    Entries e = project::encode(p);
    CHECK(object(e.at("manifest.json")).value("version").toString() == "1.3");
    const QJsonObject layer = object(e.at(layerPath(*p.layers.find(textId))));
    const QJsonArray effects = layer.value("style").toObject().value("effects").toArray();
    REQUIRE(effects.size() == 7);
    CHECK(effects[0].toObject().value("kind").toString() == "bevel");
    CHECK(effects[0].toObject().value("light").toString() == "nw");
    CHECK(effects[2].toObject().value("kind").toString() == "fill");
    CHECK(effects[2].toObject().value("enabled").toBool() == false);
    CHECK(effects[2].toObject().value("mode").toString() == "rows");
    CHECK(effects[4].toObject().value("kind").toString() == "shadow");
    CHECK(effects[4].toObject().value("direction").toString() == "se");
    CHECK(effects[4].toObject().value("form").toString() == "drop");
    CHECK(effects[6].toObject().value("kind").toString() == "plate");
    CHECK(effects[6].toObject().value("padding").toInt() == 1);
    CHECK(project::decode(e) == p);

    // a 1.2 reader drops the style and shows the same cells
    QJsonObject dropped = layer;
    dropped.remove("style");
    e[layerPath(*p.layers.find(textId))] = json(dropped);
    const Project old = project::decode(e);
    CHECK(old.layers.find(textId)->cells == p.layers.find(textId)->cells);

    // a styled cells or pixels layer makes it 2.0
    const LayerId cellsId = p.layers.add(blockLayer(40, 10));
    p.layers.find(cellsId)->props.style = styleOf({OutlineEffect{OutlineForm::Cells, Blue}, ShadeEffect{"steel", Compass::N}});
    const LayerId pixelsId = p.layers.add(pixelLayer());
    p.layers.find(pixelsId)->props.style = styleOf({ShadowEffect{ShadowForm::Drop, Compass::SE, 1, DarkGrey}});
    const Entries v2 = project::encode(p);
    CHECK(object(v2.at("manifest.json")).value("version").toString() == "2.0");
    const Project back = project::decode(v2);
    CHECK(back == p);
    for (const bool ice : {true, false})
        CHECK(composite(back.layers, CompositeOptions{ice, Cell{}}) == composite(p.layers, CompositeOptions{ice, Cell{}}));

    const fs::path dir = scratch("roundtrip");
    project::writeZip(p, dir / "piece.bwp");
    CHECK(project::read(dir / "piece.bwp") == p);
    project::writeDirectory(p, dir / "piece");
    CHECK(project::read(dir / "piece") == p);

    // a Glow brightness apart from its width needs 1.8; a file without one
    // reads at the width
    Project g;
    g.layers = LayerStack(80, 25);
    const LayerId glowId = g.layers.add(liveStyled(word(U"funk", "block"), styleOf({GlowEffect{"steel", 2, 6}})));
    Entries ge = project::encode(g);
    CHECK(object(ge.at("manifest.json")).value("version").toString() == "1.8");
    CHECK(project::decode(ge) == g);
    std::string& file = ge[layerPath(*g.layers.find(glowId))];
    QJsonObject glowLayer = object(file);
    QJsonObject glow{{"kind", "glow"}, {"enabled", true}, {"ramp", "steel"}, {"width", 2}};
    QJsonObject style = glowLayer.value("style").toObject();
    style["effects"] = QJsonArray{glow};
    glowLayer["style"] = style;
    file = json(glowLayer);
    const Project old18 = project::decode(ge);
    REQUIRE(old18.layers.find(glowId)->props.style->get<GlowEffect>());
    CHECK(*old18.layers.find(glowId)->props.style->get<GlowEffect>() == GlowEffect{"steel", 2, 2});
}

TEST_CASE("a Glow round a counter on a cells layer saves as 3.0, which an older reader refuses",
          "[style][project][glow][version]") {
    // a transparent 7x7 cells layer, white full blocks round the square
    // (1,1)-(5,5) and its inside transparent: (3, 3) is two cells from the
    // ink and can't reach the halo's edge without crossing the inner ring
    Project p;
    p.ice = true;
    p.layers = LayerStack(7, 7);
    Layer square = makeLayer(LayerKind::Cells, 7, 7, "square", 0, 0);
    for (int i = 1; i <= 5; ++i)
        for (const auto [x, y] : {std::pair{i, 1}, {i, 5}, {1, i}, {5, i}})
            square.cells.at(x, y) = Cell{kFullBlock, Color::indexed(White), Color::indexed(Black), 0, false};
    const LayerId squareId = p.layers.add(square);
    p.layers.find(squareId)->props.style = styleOf({GlowEffect{"steel", 2, 2}});
    const auto version = [](const Entries& e) { return object(e.at("manifest.json")).value("version").toString(); };
    const auto shows = [&](const Project& q, bool ice) { return composite(q.layers, CompositeOptions{ice, Cell{}}); };

    // the counter holds the inner ring's rung, which 04dac94 drew a rung
    // darker; elsewhere the two draw alike
    for (const bool ice : {true, false}) {
        INFO("ice " << ice);
        Entries as20 = project::encode(p);
        QJsonObject m = object(as20.at("manifest.json"));
        m["version"] = "2.0";
        as20["manifest.json"] = json(m);
        const Project read = project::decode(as20);  // a 2.0 file from before 3.0 still opens
        CHECK(shows(read, ice) == shows(p, ice));
        const std::optional<Canvas> older = olderReaderShows(as20, ice);
        REQUIRE(older);
        const Canvas now = shows(p, ice);
        CHECK(now.at(3, 3) == now.at(2, 2));
        CHECK(older->at(3, 3) != now.at(3, 3));
        Canvas same = *older;
        same.at(3, 3) = now.at(3, 3);
        CHECK(same == now);
    }

    const fs::path dir = scratch("glow-counter");
    project::writeZip(p, dir / "square.bwp");
    project::writeDirectory(p, dir / "square");
    for (const fs::path& saved : {dir / "square.bwp", dir / "square"}) {
        INFO(saved.filename().string());
        const Entries e = savedEntries(saved);
        CHECK(version(e) == "3.0");
        CHECK(project::read(saved) == p);
        for (const bool ice : {true, false}) {
            INFO("ice " << ice);
            const std::optional<Canvas> older = olderReaderShows(e, ice);
            CHECK((!older || *older == shows(p, ice)));
        }
    }

    // switched off it draws nothing, but it is saved and still counts
    TextStyle off = styleOf({GlowEffect{"steel", 2, 2}});
    off.effects[0].enabled = false;
    p.layers.find(squareId)->props.style = off;
    CHECK(version(project::encode(p)) == "3.0");

    // 2.x files from before 3.0 with a Glow there open, the brightness
    // absent or the width's, but not one apart from it
    p.layers.find(squareId)->props.style = styleOf({GlowEffect{"steel", 2, 2}});
    Entries e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));
    m["version"] = "2.3";
    e["manifest.json"] = json(m);
    CHECK(project::decode(e) == p);
    const std::string path = layerPath(*p.layers.find(squareId));
    QJsonObject layer = object(e.at(path));
    QJsonObject style = layer.value("style").toObject();
    QJsonArray effects = style.value("effects").toArray();
    QJsonObject glow = effects[0].toObject();
    const auto withBrightness = [&](std::optional<int> b) {
        QJsonObject g = glow;
        g.remove("brightness");
        if (b)
            g["brightness"] = *b;
        QJsonArray fx = effects;
        fx[0] = g;
        QJsonObject st = style;
        st["effects"] = fx;
        QJsonObject l = layer;
        l["style"] = st;
        Entries out = e;
        out[path] = json(l);
        return out;
    };
    CHECK(project::decode(withBrightness(std::nullopt)) == p);
    CHECK(project::decode(withBrightness(2)) == p);
    CHECK_THROWS_AS(project::decode(withBrightness(1)), ProjectError);
}

TEST_CASE("a reader refuses a malformed or misplaced stack with a clear error", "[style][project][refuse]") {
    Project p;
    p.layers = LayerStack(80, 25);
    const LayerId id = p.layers.add(liveStyled(word(U"funk", "block"), everyEffect()));
    const Entries good = project::encode(p);
    const std::string path = "layers/" + std::to_string(id) + ".json";

    const auto refuses = [&](auto edit) {
        Entries e = good;
        QJsonObject o = object(e.at(path));
        edit(o);
        e[path] = json(o);
        try {
            project::decode(e);
        } catch (const ProjectError& err) {
            return std::string(err.what());
        }
        return std::string("(read)");
    };
    const auto inEffects = [&](auto change) {
        return refuses([&](QJsonObject& o) {
            QJsonObject s = o.value("style").toObject();
            QJsonArray a = s.value("effects").toArray();
            change(a);
            s["effects"] = a;
            o["style"] = s;
        });
    };
    // the effect at `i` (everyEffect's order) changed
    const auto inEffect = [&](int i, auto change) {
        return inEffects([&](QJsonArray& a) {
            QJsonObject e = a[i].toObject();
            change(e);
            a[i] = e;
        });
    };
    const auto has = [](const std::string& what, const char* text) {
        INFO(what);
        return what.find(text) != std::string::npos;
    };
    CHECK(refuses([](QJsonObject&) {}) == "(read)");
    CHECK(has(inEffects([](QJsonArray& a) { a.append(a[0]); }), "over 7 effects"));
    // a long list is refused by count, a huge one by the layer file's size,
    // before either is read
    CHECK(has(inEffects([](QJsonArray& a) {
              const QJsonValue v = a[0];
              for (int i = 0; i < 500; ++i)
                  a.append(v);
          }),
          "over 7 effects"));
    CHECK(has(inEffects([](QJsonArray& a) {
              const QJsonValue v = a[0];
              for (int i = 0; i < 100000; ++i)
                  a.append(v);
          }),
          " KiB"));
    CHECK(has(inEffects([](QJsonArray& a) { a[1] = a[0]; }), "two plate effects"));
    CHECK(has(inEffects([](QJsonArray& a) { a[0] = 3; }), "effect 1 is not an object"));
    CHECK(has(inEffect(0, [](QJsonObject& e) { e["kind"] = "sparkle"; }), "unknown kind \"sparkle\""));
    CHECK(has(inEffect(0, [](QJsonObject& e) { e.remove("enabled"); }), "has no \"enabled\""));
    CHECK(has(inEffect(0, [](QJsonObject& e) { e["padding"] = 17; }), "\"padding\" is not a whole number from 0 to 16"));
    CHECK(has(inEffect(0, [](QJsonObject& e) { e["colour"] = 16; }), "\"colour\""));
    CHECK(has(inEffect(0, [](QJsonObject& e) { e["colour"] = 1.5; }), "\"colour\""));
    CHECK(has(inEffect(1, [](QJsonObject& e) { e["ramp"] = "neon"; }), "\"neon\" is not a named ramp"));
    CHECK(has(inEffect(1, [](QJsonObject& e) { e["width"] = 13; }), "over ramp \"steel\"'s 12 rungs"));
    CHECK(has(inEffect(1, [](QJsonObject& e) { e["width"] = 0; }), "\"width\""));
    CHECK(has(inEffect(1, [](QJsonObject& e) { e["brightness"] = 13; }), "over ramp \"steel\"'s 12 rungs"));
    CHECK(has(inEffect(1, [](QJsonObject& e) { e["brightness"] = 0; }), "\"brightness\""));
    CHECK(has(inEffect(2, [](QJsonObject& e) { e["direction"] = "north"; }), "unknown direction \"north\""));
    CHECK(has(inEffect(2, [](QJsonObject& e) { e["form"] = "soft"; }), "unknown form \"soft\""));
    CHECK(has(inEffect(2, [](QJsonObject& e) { e["distance"] = 17; }), "\"distance\""));
    CHECK(has(inEffect(3, [](QJsonObject& e) { e["form"] = "dotted"; }), "unknown form \"dotted\""));
    CHECK(has(inEffect(4, [](QJsonObject& e) { e["mode"] = "gradient"; }), "unknown mode \"gradient\""));
    CHECK(has(inEffect(5, [](QJsonObject& e) { e["light"] = 3; }), "\"light\" is not a string"));
    CHECK(has(inEffect(6, [](QJsonObject& e) { e.remove("ramp"); }), "has no \"ramp\""));
    CHECK(has(refuses([](QJsonObject& o) { o["style"] = "fancy"; }), "\"style\" is not an object"));
    CHECK(has(refuses([](QJsonObject& o) { o["style"] = QJsonObject{{"effects", 1}}; }), "\"effects\" is not a list"));
    // misplaced: a text layer without a source, a generator
    CHECK(has(refuses([](QJsonObject& o) { o.remove("source"); }), "without a text source has no style"));
    CHECK(has(refuses([](QJsonObject& o) {
              o.remove("source");
              o["kind"] = "generator";
          }),
          "generator layer has no style"));
    // a style the compositor draws in a 1.x project
    CHECK(has(refuses([](QJsonObject& o) {
              o.remove("source");
              o["kind"] = "cells";
          }),
          "a styled cells layer in a 1.x project"));
    // a 6.x project: refused before any layer is read
    Entries newer = good;
    QJsonObject m = object(newer.at("manifest.json"));
    m["version"] = "6.0";
    newer["manifest.json"] = json(m);
    CHECK_THROWS_AS(project::decode(newer), ProjectError);
}
