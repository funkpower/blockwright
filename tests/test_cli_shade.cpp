// `blockwright-cli shade` and the editor's ramp brush (issue #44): the CLI
// shades with the document's iCE colours, as the editor does, and turns them
// on only with --ice. Its form, despeckle and rim-light modes (issue #107)
// against the core's form, the despeckle rule and the rim light.

#include "read_file.h"
#include "shade.h"

#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/bevel.h"
#include "blockwright/brushes/crease.h"
#include "blockwright/brushes/despeckle.h"
#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/form.h"
#include "blockwright/brushes/glow.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/lint.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <set>
#include <string>
#include <utility>

using namespace bw;

namespace {

std::filesystem::path scratch(const std::string& name) {
    const std::filesystem::path dir = std::filesystem::path(BW_TEST_TMP) / "cli-shade" / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

Ramp fire() { return *findRamp("fire"); }  // Black Red LightRed Yellow White

// A row of every rung of the ramp, then a blank, as a file with iCE colours
// `ice` holds it once parsed: with them off a bright background is stored as
// its dark colour, blinking (iceCell).
AnsiDocument ladder(const Ramp& r, bool ice) {
    AnsiDocument d;
    d.ice = ice;
    d.canvas = Canvas(r.topRung() + 2, 1);
    for (int i = 0; i <= r.topRung(); ++i)
        d.canvas.at(i, 0) = iceCell(rungCell(r, i), ice);
    return d;
}

// The editor's ramp brush (RampShadeTool): a stroke of RampShadeBrush moving
// a whole colour at full strength, scaled by the dock's strength, with the
// document's iCE colours, dragged along each row of the box. The editor
// itself, opening a file and shading it through the view, is compared with
// the CLI in test_app_cli_shade.cpp.
Canvas editorShade(const AnsiDocument& doc, const Ramp& r, ShadeDirection dir, int steps, const lint::Box& box) {
    const RampShadeBrush brush(r, dir, kRungsPerStep);
    BrushSettings s{1, Tip::Square, double(steps) / kRungsPerStep, PressureTo::Nothing};
    StrokeOptions o;
    o.ice = doc.ice;
    Stroke stroke(doc.canvas, brush, s, o);
    for (int y = box.y0; y <= box.y1; ++y)
        for (int x = box.x0; x <= box.x1; ++x)
            stroke.addDab(Dab{x, y}, x != box.x0);
    Canvas c = doc.canvas;
    stroke.edit().apply(c);
    return c;
}

bwcli::ShadeOptions options(const Ramp& r, ShadeDirection dir = ShadeDirection::Lighten, int steps = 1) {
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.direction = dir;
    o.steps = steps;
    return o;
}

// Two LightRed █ cells, the piece from the #41 review, with iCE `ice`, and
// optionally a blinking cell after them.
AnsiDocument lightRedPair(bool ice, bool blink = false) {
    AnsiDocument d;
    d.ice = ice;
    d.canvas = Canvas(4, 1);
    for (int x = 0; x < 2; ++x)
        d.canvas.at(x, 0) = rungCell(fire(), 8);
    if (blink) {
        Cell& c = d.canvas.at(3, 0);
        c.ch = U'A';
        c.fg = Color::indexed(4);
        c.attrs = attr::Blink;
    }
    return d;
}

bool anyBrightBackground(const Canvas& c) {
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            if (c.at(x, y).bg.paletteIndex() >= 8)
                return true;
    return false;
}

// `body` as a file with SAUCE and its iCE flag off, parsed.
AnsiDocument parseIceOff(const std::string& body) {
    Sauce s = Sauce::fresh(80, 1);
    s.setIce(false);
    return parseAnsi(body + encodeSauce(s, std::uint32_t(body.size())));
}

} // namespace

TEST_CASE("cli shade gives the cells the editor's ramp brush gives, iCE on and off", "[cli][shade]") {
    for (const Ramp& r : namedRamps())
        for (const bool ice : {true, false})
            for (const ShadeDirection dir : {ShadeDirection::Lighten, ShadeDirection::Darken})
                for (int steps = 1; steps <= kRungsPerStep; ++steps) {
                    INFO(r.name << (ice ? " iCE on" : " iCE off")
                                << (dir == ShadeDirection::Lighten ? " lighten " : " darken ") << steps);
                    AnsiDocument doc = ladder(r, ice);
                    const lint::Box all{0, 0, doc.canvas.width() - 1, 0};
                    const Canvas want = editorShade(doc, r, dir, steps, all);
                    const bwcli::Shaded got = bwcli::shadeDocument(doc, options(r, dir, steps));
                    CHECK(doc.canvas == want);
                    CHECK(doc.ice == ice);
                    CHECK_FALSE(got.iceTurnedOn);
                    CHECK(got.why.empty());
                    if (!ice)
                        CHECK_FALSE(anyBrightBackground(doc.canvas));
                }
}

TEST_CASE("cli shade keeps a piece without iCE colours without them", "[cli][shade]") {
    // fire --box 0,0,1,0 on a LightRed pair: the next rung is a LightRed /
    // Yellow shade, a bright background either way round
    AnsiDocument doc = lightRedPair(false);
    bwcli::ShadeOptions o = options(fire());
    o.box = lint::Box{0, 0, 1, 0};
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(r.edit.empty());
    CHECK_FALSE(r.iceTurnedOn);
    CHECK(r.why.empty());
    CHECK_FALSE(doc.ice);
    const AnsiOutput out = writeAnsi(doc);
    CHECK_FALSE(out.lossy());
    CHECK_FALSE(parseAnsi(out.bytes).ice);
    CHECK(doc.canvas == lightRedPair(false).canvas);

    SECTION("and keeps a blinking cell blinking") {
        AnsiDocument blinking = lightRedPair(false, true);
        const bwcli::Shaded b = bwcli::shadeDocument(blinking, o);
        CHECK(b.why.empty());
        CHECK_FALSE(b.iceTurnedOn);
        const AnsiOutput w = writeAnsi(blinking);
        CHECK_FALSE(w.lossy());
        CHECK(parseAnsi(w.bytes).canvas.at(3, 0).attrs & attr::Blink);
    }
}

TEST_CASE("cli shade --ice turns iCE colours on and shades past the dark backgrounds", "[cli][shade]") {
    AnsiDocument doc = lightRedPair(false);
    bwcli::ShadeOptions o = options(fire());
    o.box = lint::Box{0, 0, 1, 0};
    o.ice = true;
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(r.edit.changes.size() == 2);
    CHECK(doc.canvas.at(0, 0) == rungCell(fire(), 9));
    CHECK(doc.canvas.at(0, 0).bg.paletteIndex() >= 8);
    CHECK(r.iceTurnedOn);
    CHECK(r.why.empty());
    CHECK(doc.ice);
    const AnsiOutput out = writeAnsi(doc);
    CHECK_FALSE(out.lossy());
    CHECK(parseAnsi(out.bytes).ice);

    SECTION("a blinking cell would lose its blink: the reason says so") {
        AnsiDocument blinking = lightRedPair(false, true);
        const bwcli::Shaded b = bwcli::shadeDocument(blinking, o);
        CHECK(b.why == "--ice turns iCE colours on, and 1 blinking cell would lose its blink");
        CHECK(writeAnsi(blinking).blinkDropped == 1);
    }
    SECTION("on a piece that has iCE colours it changes nothing") {
        AnsiDocument on = lightRedPair(true);
        AnsiDocument plain = lightRedPair(true);
        bwcli::ShadeOptions p = o;
        p.ice = false;
        const bwcli::Shaded a = bwcli::shadeDocument(on, o);
        bwcli::shadeDocument(plain, p);
        CHECK(on.canvas == plain.canvas);
        CHECK_FALSE(a.iceTurnedOn);
    }
}

TEST_CASE("cli shade reads a piece without the iCE flag but with bright backgrounds as the editor opens it", "[cli][shade]") {
    // a bright background the parser kept (SGR 100-107): writeAnsi writes it
    // with iCE on, and the editor opens the file with iCE on
    AnsiDocument doc = lightRedPair(false);
    doc.canvas.at(2, 0) = rungCell(fire(), 10);
    AnsiDocument editor = doc;
    REQUIRE(openAsEditor(editor).iceInferred);
    const Canvas want = editorShade(editor, fire(), ShadeDirection::Lighten, 1, {0, 0, 1, 0});
    bwcli::ShadeOptions o = options(fire());
    o.box = lint::Box{0, 0, 1, 0};
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(doc.canvas == want);
    CHECK(doc.canvas.at(0, 0) == rungCell(fire(), 9));
    CHECK(r.iceTurnedOn);
}

TEST_CASE("cli shade refuses a box off the canvas", "[cli][shade]") {
    AnsiDocument doc = lightRedPair(true);
    bwcli::ShadeOptions o = options(fire());
    o.box = lint::Box{4, 0, 6, 0};
    try {
        bwcli::shadeDocument(doc, o);
        FAIL("no Failure thrown");
    } catch (const bwcli::Failure& f) {
        CHECK(f.message == "the box 4,0,6,0 is off the 4x1 canvas");
    }
}

TEST_CASE("cli shade opens a piece as the editor does: inferred iCE colours stay on, blink lost is counted",
          "[cli][shade]") {
    // A LightRed space (a bright background, iCE flag off) and a blinking
    // red block, as parsed: darkening the space leaves no bright background
    AnsiDocument doc = parseIceOff("\x1b[0;101m \x1b[0;5;31m\xdb");
    REQUIRE_FALSE(doc.ice);
    REQUIRE(doc.canvas.at(1, 0).attrs & attr::Blink);
    bwcli::ShadeOptions o = options(fire(), ShadeDirection::Darken);
    o.box = lint::Box{0, 0, 0, 0};
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(rungOf(fire(), doc.canvas.at(0, 0)) == 7);
    CHECK_FALSE(anyBrightBackground(doc.canvas));
    CHECK(doc.ice);
    CHECK(doc.sauce->ice());
    CHECK(r.iceTurnedOn);
    CHECK(r.blinkDropped == 1);
    CHECK(r.why.empty());
    CHECK_FALSE(doc.canvas.at(1, 0).attrs & attr::Blink);
    const AnsiOutput out = writeAnsi(doc);
    CHECK(out.blinkDropped == 0);
    CHECK(parseAnsi(out.bytes).ice);
}

TEST_CASE("cli shade doesn't count a cell that lost its blink on open once it shades it, as the editor doesn't",
          "[cli][shade]") {
    // #82: the shade writes the cell afresh as a rung, which has no blink
    // with iCE colours off or on, so its claim ends with it
    AnsiDocument doc = parseIceOff("\x1b[0;101m \x1b[0;5;31m\xdb\x1b[0;5;31m\xdb");
    bwcli::ShadeOptions o = options(fire(), ShadeDirection::Darken);
    o.box = lint::Box{1, 0, 1, 0};
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(rungOf(fire(), doc.canvas.at(1, 0)) == 3);
    CHECK_FALSE(doc.canvas.at(1, 0).lostBlink);
    CHECK(doc.canvas.at(2, 0).lostBlink);
    CHECK(r.blinkDropped == 1);
}

TEST_CASE("cli shade counts no blink lost on a blank glyph, as the editor doesn't", "[cli][shade]") {
    // #42: a blinking black space beside a bright background loses nothing
    // on open, so the shaded piece isn't lossy
    AnsiDocument doc = parseIceOff("\x1b[0;5;40m \x1b[0;37;104mB");
    REQUIRE(doc.canvas.at(0, 0).attrs & attr::Blink);
    bwcli::ShadeOptions o = options(fire());
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(r.iceTurnedOn);
    CHECK(r.blinkDropped == 0);
    CHECK(r.why.empty());
    CHECK_FALSE(writeAnsi(doc).lossy());
}

namespace {

Ramp steel() { return *findRamp("steel"); }  // k K w W

Cell blackCell() {
    Cell k;
    k.fg = Color::indexed(Black);
    k.bg = Color::indexed(Black);
    return k;
}

// A black w x h piece with iCE colours on.
AnsiDocument blackDoc(int w, int h) {
    AnsiDocument d;
    d.ice = true;
    d.canvas = Canvas(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            d.canvas.at(x, y) = blackCell();
    return d;
}

Mask ellipse(int w, int h, double cx, double cy, double rx, double ry) {
    Mask m(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (std::pow((x - cx) / rx, 2) + std::pow((y - cy) / ry, 2) <= 1)
                m.set(x, y);
    return m;
}

// A disc `across` columns, half as many rows, three cells in from the edge.
Mask disc(int across) {
    const int w = across + 6, h = across / 2 + 6;
    return ellipse(w, h, (w - 1) / 2.0, (h - 1) / 2.0, across / 2.0, across / 4.0);
}

// A sw x sh rectangle three cells in from the edge of its canvas.
Mask rectangle(int sw, int sh) { return Mask::rect(sw + 6, sh + 6, 3, 3, sw + 2, sh + 2); }

// The mask as a piece: its cells white blocks, the rest black spaces.
Canvas maskPiece(const Mask& m) {
    Canvas c(m.width(), m.height());
    for (int y = 0; y < m.height(); ++y)
        for (int x = 0; x < m.width(); ++x)
            c.at(x, y) = m.contains(x, y) ? rungCell(steel(), steel().topRung()) : blackCell();
    return c;
}

bwcli::ShadeOptions formOptions(FormShape shape, const Mask& m, Compass light = Compass::NW, bool glint = false) {
    bwcli::ShadeOptions o;
    o.ramp = steel();
    o.mode = bwcli::ShadeMode::Form;
    o.form = shape;
    o.light = light;
    o.glint = glint;
    o.mask = bwcli::maskOf(maskPiece(m));
    return o;
}

using Place = std::pair<int, std::pair<int, int>>;  // kind, x, y
std::set<Place> places(const lint::LadderReport& r) {
    std::set<Place> s;
    for (const auto& f : r.findings)
        s.insert({int(f.kind), {f.x, f.y}});
    return s;
}

// Checks the shaded piece against the core's form for the mask: every cell
// of the mask at its tone, nothing else changed, and no ladder finding the
// input didn't have. Returns how many cells the form laid.
int checkForm(const AnsiDocument& before, const AnsiDocument& after, const Mask& m, const FormOptions& fo,
              Compass light) {
    const std::vector<int> tones = formRungs(steel(), m, fo, light);
    int laid = 0;
    for (int y = 0; y < m.height(); ++y)
        for (int x = 0; x < m.width(); ++x) {
            INFO(x << "," << y);
            const int t = tones[size_t(y) * m.width() + x];
            if (m.contains(x, y) && t >= 0) {
                CHECK(rungOf(steel(), after.canvas.at(x, y)) == t);
                laid += after.canvas.at(x, y) != before.canvas.at(x, y);
            } else {
                CHECK(after.canvas.at(x, y) == before.canvas.at(x, y));
            }
        }
    const auto was = places(lint::checkLadder(before.canvas, steel()));
    for (const Place& p : places(lint::checkLadder(after.canvas, steel()))) {
        INFO("finding " << p.first << " at " << p.second.first << "," << p.second.second);
        CHECK(was.count(p));
    }
    return laid;
}

} // namespace

TEST_CASE("cli shade's mask is the piece's cells that aren't blank", "[cli][shade]") {
    Canvas c(4, 1);
    c.at(0, 0) = blackCell();                    // a black space: blank
    c.at(1, 0) = rungCell(steel(), 4);           // K block
    c.at(2, 0) = blackCell();
    c.at(2, 0).ch = U'.';                        // a glyph on black
    c.at(3, 0) = blackCell();
    c.at(3, 0).attrs = attr::Blink;              // a blinking space: not blank
    const Mask m = bwcli::maskOf(c);
    CHECK_FALSE(m.contains(0, 0));
    CHECK(m.contains(1, 0));
    CHECK(m.contains(2, 0));
    CHECK(m.contains(3, 0));
}

TEST_CASE("cli shade --form dome on a disc mask lays the core's form, adding no finding", "[cli][shade][form]") {
    const Mask m = disc(30);
    for (const Compass light : {Compass::NW, Compass::SE, Compass::N})
        for (const bool glint : {false, true}) {
            INFO("light " << int(light) << (glint ? " glint" : ""));
            const AnsiDocument before = blackDoc(m.width(), m.height());
            AnsiDocument doc = before;
            const bwcli::Shaded r = bwcli::shadeDocument(doc, formOptions(FormShape::Dome, m, light, glint));
            const int laid = checkForm(before, doc, m, FormOptions{FormShape::Dome, false, glint}, light);
            CHECK(laid > 100);
            CHECK(int(r.edit.changes.size()) == laid);
            CHECK(r.box.x0 == 3);
            CHECK(r.box.x1 == 32);
        }
    // lit from the north-west: the top left lighter than the bottom right
    AnsiDocument doc = blackDoc(m.width(), m.height());
    bwcli::shadeDocument(doc, formOptions(FormShape::Dome, m));
    CHECK(*rungOf(steel(), doc.canvas.at(11, 6)) > *rungOf(steel(), doc.canvas.at(25, 14)));
}

TEST_CASE("cli shade --form on a project lit from E gives the cells --light E gives", "[cli][shade][form][light]") {
    const Mask m = disc(30);
    project::Project p = project::fromAnsi(blackDoc(m.width(), m.height()));
    p.light = Compass::E;
    const std::filesystem::path path = scratch("form-light") / "light.bwp";
    project::writeZip(p, path);
    const project::Project read = project::read(path);
    std::filesystem::remove(path);
    REQUIRE(read.light == Compass::E);

    // no --light: the project's own
    bwcli::ShadeOptions own = formOptions(FormShape::Dome, m);
    own.light.reset();
    bwcli::takeProjectLight(own, read);
    CHECK(own.light == Compass::E);
    AnsiDocument byProject = project::toAnsi(read);
    bwcli::shadeDocument(byProject, own);

    // --light e on the same input
    AnsiDocument byOption = project::toAnsi(read);
    bwcli::shadeDocument(byOption, formOptions(FormShape::Dome, m, Compass::E));
    CHECK(byProject.canvas == byOption.canvas);

    // and not the north-west's
    AnsiDocument byDefault = project::toAnsi(read);
    bwcli::shadeDocument(byDefault, formOptions(FormShape::Dome, m, Compass::NW));
    CHECK_FALSE(byProject.canvas == byDefault.canvas);

    // --light wins over the project's
    bwcli::ShadeOptions given = formOptions(FormShape::Dome, m, Compass::NW);
    bwcli::takeProjectLight(given, read);
    CHECK(given.light == Compass::NW);
    // and with neither, the default light
    bwcli::ShadeOptions none = formOptions(FormShape::Dome, m);
    none.light.reset();
    AnsiDocument unset = project::toAnsi(read);
    bwcli::shadeDocument(unset, none);
    CHECK(unset.canvas == byDefault.canvas);
}

TEST_CASE("cli shade --form cylinder and plane on a strip and a rectangle", "[cli][shade][form]") {
    struct Case {
        const char* name;
        Mask mask;
    };
    const Case cases[] = {{"strip", rectangle(40, 4)}, {"rectangle", rectangle(24, 10)}};
    for (const Case& k : cases) {
        std::vector<Canvas> shaded;
        for (const FormShape shape : {FormShape::Cylinder, FormShape::Plane, FormShape::Dome}) {
            INFO(k.name << " shape " << int(shape));
            const AnsiDocument before = blackDoc(k.mask.width(), k.mask.height());
            AnsiDocument doc = before;
            bwcli::shadeDocument(doc, formOptions(shape, k.mask));
            CHECK(checkForm(before, doc, k.mask, FormOptions{shape, false, false}, Compass::NW) > 20);
            shaded.push_back(doc.canvas);
        }
        INFO(k.name);
        CHECK(shaded[0] != shaded[1]);
        CHECK(shaded[0] != shaded[2]);
        CHECK(shaded[1] != shaded[2]);
    }
}

TEST_CASE("cli shade --form over a box is the box's form; a mask and a box intersect", "[cli][shade][form]") {
    const Mask rect = rectangle(24, 10);
    const AnsiDocument before = blackDoc(rect.width(), rect.height());
    bwcli::ShadeOptions o = formOptions(FormShape::Plane, rect);
    o.mask.reset();
    o.box = lint::Box{3, 3, 26, 12};
    AnsiDocument byBox = before;
    bwcli::shadeDocument(byBox, o);
    checkForm(before, byBox, rect, FormOptions{FormShape::Plane, false, false}, Compass::NW);

    // the disc's left half
    const Mask m = disc(30);
    Mask half(m.width(), m.height());
    for (int y = 0; y < m.height(); ++y)
        for (int x = 0; x <= 18; ++x)
            if (m.contains(x, y))
                half.set(x, y);
    const AnsiDocument black = blackDoc(m.width(), m.height());
    bwcli::ShadeOptions h = formOptions(FormShape::Dome, m);
    h.box = lint::Box{0, 0, 18, m.height() - 1};
    AnsiDocument doc = black;
    const bwcli::Shaded r = bwcli::shadeDocument(doc, h);
    CHECK(checkForm(black, doc, half, FormOptions{}, Compass::NW) > 50);
    CHECK(r.box.x0 == 3);
    CHECK(r.box.x1 == 18);
}

TEST_CASE("cli shade refuses a mask that isn't the canvas's size", "[cli][shade]") {
    AnsiDocument doc = blackDoc(10, 4);
    bwcli::ShadeOptions o = formOptions(FormShape::Dome, rectangle(4, 1));
    try {
        bwcli::shadeDocument(doc, o);
        FAIL("no Failure thrown");
    } catch (const bwcli::Failure& f) {
        CHECK(f.message == "the mask is 10x7, the canvas 10x4");
    }
}

TEST_CASE("cli shade --despeckle clears a planted speck and leaves a clean gradient", "[cli][shade][despeckle]") {
    // steel climbing a rung every two columns
    const Ramp r = steel();
    AnsiDocument clean;
    clean.ice = true;
    clean.canvas = Canvas(2 * (r.topRung() + 1), 6);
    for (int y = 0; y < clean.canvas.height(); ++y)
        for (int x = 0; x < clean.canvas.width(); ++x)
            clean.canvas.at(x, y) = rungCell(r, x / 2);
    REQUIRE(lint::checkLadder(clean.canvas, r).clean());
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Despeckle;

    AnsiDocument doc = clean;
    CHECK(bwcli::shadeDocument(doc, o).edit.empty());
    CHECK(doc.canvas == clean.canvas);

    AnsiDocument speck = clean;
    speck.canvas.at(12, 3) = rungCell(r, 9);  // in the rung-6 band
    REQUIRE_FALSE(lint::checkLadder(speck.canvas, r).clean());
    const bwcli::Shaded s = bwcli::shadeDocument(speck, o);
    CHECK(s.edit.changes.size() == 1);
    CHECK(speck.canvas == clean.canvas);

    // outside the box it stays
    AnsiDocument boxed = clean;
    boxed.canvas.at(12, 3) = rungCell(r, 9);
    o.box = lint::Box{0, 0, 9, 5};
    CHECK(bwcli::shadeDocument(boxed, o).edit.empty());
    CHECK(rungOf(r, boxed.canvas.at(12, 3)) == 9);
}

TEST_CASE("cli shade --rim lights the edge facing the light and nothing on the far side", "[cli][shade][rim]") {
    // a w block on black
    const Ramp r = steel();
    AnsiDocument block = blackDoc(24, 12);
    for (int y = 3; y <= 8; ++y)
        for (int x = 5; x <= 18; ++x)
            block.canvas.at(x, y) = rungCell(r, 8);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Rim;
    for (const Compass light : {Compass::NW, Compass::SE}) {
        INFO("light " << int(light));
        const bool nw = light == Compass::NW;
        o.light = light;
        AnsiDocument doc = block;
        const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
        CHECK(s.edit.changes.size() > 10);
        for (const CellChange& ch : s.edit.changes) {
            INFO(ch.x << "," << ch.y);
            CHECK((nw ? (ch.y == 3 || ch.x == 5) : (ch.y == 8 || ch.x == 18)));
            CHECK(rungOf(r, doc.canvas.at(ch.x, ch.y)) == 9);
        }
        // the middle of the near edges lit, the far edges not
        CHECK(rungOf(r, doc.canvas.at(11, nw ? 3 : 8)) == 9);
        CHECK(rungOf(r, doc.canvas.at(nw ? 5 : 18, 5)) == 9);
        CHECK(rungOf(r, doc.canvas.at(11, nw ? 8 : 3)) == 8);
        CHECK(rungOf(r, doc.canvas.at(nw ? 18 : 5, 5)) == 8);
    }
    // the same as the editor's rim light over the canvas
    o.light = Compass::NW;
    AnsiDocument doc = block;
    bwcli::shadeDocument(doc, o);
    Canvas want = block.canvas;
    paintRegion(block.canvas, RimLightBrush(r, Compass::NW), {}).apply(want);
    CHECK(doc.canvas == want);
}

TEST_CASE("cli shade --bevel raises the edges facing the light and darkens the far side by the bevel's rules", "[cli][shade][bevel]") {
    // a 20 x 8 block of a shade of K and w (rung 6, ▒) on black, as the
    // editor's default runs the bevel: an accent the lint checks, so the far
    // edges of a face this wide go dark too
    const Ramp r = steel();
    AnsiDocument block = blackDoc(30, 14);
    for (int y = 3; y <= 10; ++y)
        for (int x = 5; x <= 24; ++x)
            block.canvas.at(x, y) = rungCell(r, 6);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Bevel;
    o.box = lint::Box{0, 0, 29, 13};
    for (const Compass light : {Compass::NW, Compass::SE}) {
        INFO("light " << int(light));
        const bool nw = light == Compass::NW;
        o.light = light;
        for (const int width : {1, 2}) {
            INFO("width " << width);
            o.bevelWidth = width;
            AnsiDocument doc = block;
            const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
            CHECK(s.edit.changes.size() > 40);
            // the near edges raised a rung, the far edges lowered one
            CHECK(rungOf(r, doc.canvas.at(14, nw ? 3 : 10)) == 7);
            CHECK(rungOf(r, doc.canvas.at(nw ? 5 : 24, 6)) == 7);
            CHECK(rungOf(r, doc.canvas.at(14, nw ? 10 : 3)) == 5);
            CHECK(rungOf(r, doc.canvas.at(nw ? 24 : 5, 6)) == 5);
            for (const CellChange& ch : s.edit.changes) {
                INFO(ch.x << "," << ch.y);
                CHECK((ch.x >= 5 && ch.x <= 24 && ch.y >= 3 && ch.y <= 10));
            }
            // each change the bevel's step of the cell, and every cell with a
            // step stepped
            for (const CellChange& ch : s.edit.changes) {
                INFO(ch.x << "," << ch.y);
                const int step = bevelStep(block.canvas, r, ch.x, ch.y, light, width);
                CHECK(step != 0);
                CHECK(rungOf(r, doc.canvas.at(ch.x, ch.y)) == 6 + step);
            }
            for (int y = 3; y <= 10; ++y)
                for (int x = 5; x <= 24; ++x) {
                    INFO(x << "," << y);
                    CHECK(rungOf(r, doc.canvas.at(x, y)) == 6 + bevelStep(block.canvas, r, x, y, light, width));
                }
            // the same as the editor's Bevel Brush with its default settings
            Canvas want = block.canvas;
            paintRegion(block.canvas, BevelBrush(r, light, width, false), {}).apply(want);
            CHECK(doc.canvas == want);
        }
    }
    // outside the box it stays
    o.light = Compass::NW;
    o.bevelWidth = 1;
    o.box = lint::Box{0, 0, 4, 13};
    AnsiDocument doc = block;
    CHECK(bwcli::shadeDocument(doc, o).edit.empty());
}

TEST_CASE("cli shade --crease draws the editor's crease along its path", "[cli][shade][crease]") {
    const Ramp r = steel();
    AnsiDocument block = blackDoc(30, 14);
    for (int y = 3; y <= 10; ++y)
        for (int x = 5; x <= 24; ++x)
            block.canvas.at(x, y) = rungCell(r, 6);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Crease;
    o.light = Compass::NW;
    o.path = {{7, 6}, {20, 6}};
    for (const int strength : {1, 2}) {
        for (const bool ink : {false, true}) {
            INFO("strength " << strength << " ink " << ink);
            o.creaseStrength = strength;
            o.inkTrough = ink;
            AnsiDocument doc = block;
            const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
            CHECK(s.edit.changes.size() == 28);
            for (int x = 7; x <= 20; ++x) {
                CHECK(rungOf(r, doc.canvas.at(x, 6)) == 7);
                CHECK(rungOf(r, doc.canvas.at(x, 7)) == (ink ? 0 : 6 - strength));
            }
            // the same as one stroke of the editor's Crease Brush
            Canvas want = block.canvas;
            const CreaseBrush crease(r, Compass::NW, strength, ink, false);
            Stroke st(block.canvas, crease, BrushSettings{});
            st.addDab({7, 6});
            st.addDab({20, 6});
            st.edit().apply(want);
            CHECK(doc.canvas == want);
        }
    }
    // a box keeps it inside
    o.creaseStrength = 1;
    o.inkTrough = false;
    o.box = lint::Box{0, 0, 12, 13};
    AnsiDocument doc = block;
    for (const CellChange& ch : bwcli::shadeDocument(doc, o).edit.changes)
        CHECK(ch.x <= 12);
}

TEST_CASE("cli shade --glow spills the lamps' light into the dark beside them as the editor's Glow Brush does", "[cli][shade][glow]") {
    // two W lamps and a w lamp on black, with a K cell beside one: the glow
    // lifts the dark around them and leaves the lamps alone
    const Ramp r = steel();
    AnsiDocument block = blackDoc(30, 12);
    block.canvas.at(8, 5) = rungCell(r, 12);
    block.canvas.at(9, 5) = rungCell(r, 12);
    block.canvas.at(20, 6) = rungCell(r, 11);
    block.canvas.at(11, 5) = rungCell(r, 4);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Glow;
    o.box = lint::Box{0, 0, 29, 11};
    for (const int reach : {1, 2, 6}) {
        for (const int source : {1, 2}) {
            INFO("reach " << reach << " source " << source);
            o.glowReach = reach;
            o.glowSource = source;
            AnsiDocument doc = block;
            const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
            CHECK_FALSE(s.edit.empty());
            CHECK(doc.canvas.at(8, 5) == block.canvas.at(8, 5));
            CHECK(doc.canvas.at(9, 5) == block.canvas.at(9, 5));
            // each change lifts a cell to the glow's rung, never darkens
            for (const CellChange& ch : s.edit.changes) {
                INFO(ch.x << "," << ch.y);
                const auto g = glowRung(block.canvas, r, ch.x, ch.y, reach, source);
                REQUIRE(g.has_value());
                CHECK(rungOf(r, doc.canvas.at(ch.x, ch.y)) == *g);
                CHECK(*g > *rungOf(r, block.canvas.at(ch.x, ch.y)));
            }
            // the same as the editor's Glow Brush with its default settings
            Canvas want = block.canvas;
            paintRegion(block.canvas, GlowBrush(r, reach, source, false), {}).apply(want);
            CHECK(doc.canvas == want);
        }
    }
    // outside the box it stays
    o.glowReach = 2;
    o.glowSource = 2;
    o.box = lint::Box{0, 0, 4, 11};
    AnsiDocument doc = block;
    CHECK(bwcli::shadeDocument(doc, o).edit.empty());
}

TEST_CASE("cli shade --glow never darkens a cell of another ramp, iCE on or off", "[cli][shade][glow]") {
    // a Yellow sunset lamp (rung 20) beside White, and a Yellow skin lamp
    // (rung 16) beside light cyan, the top of sea: both stay as they are
    for (const bool ice : {false, true}) {
        INFO("ice " << ice);
        AnsiDocument block = blackDoc(12, 3);
        block.ice = ice;
        block.canvas.at(1, 0) = rungCell(*findRamp("sunset"), 20);
        block.canvas.at(2, 0) = rungCell(steel(), 12);
        block.canvas.at(3, 0) = rungCell(steel(), 12);
        block.canvas.at(1, 2) = rungCell(*findRamp("skin"), 16);
        block.canvas.at(2, 2) = rungCell(*findRamp("sea"), 12);
        for (const char* ramp : {"sunset", "skin"}) {
            INFO(ramp);
            bwcli::ShadeOptions o;
            o.ramp = *findRamp(ramp);
            o.mode = bwcli::ShadeMode::Glow;
            o.box = lint::Box{0, 0, 11, 2};
            AnsiDocument doc = block;
            bwcli::shadeDocument(doc, o);
            CHECK(doc.ice == ice);
            CHECK(doc.canvas.at(2, 0) == block.canvas.at(2, 0));
            CHECK(doc.canvas.at(3, 0) == block.canvas.at(3, 0));
            CHECK(doc.canvas.at(2, 2) == block.canvas.at(2, 2));
        }
    }
}

TEST_CASE("cli shade --glow runs without the lint guard, as the editor's default does", "[cli][shade][glow]") {
    // a W lamp with a dim grey cell (rung 6) a column past its reach: the
    // glow's ladder meeting it adds a finding the guard refuses
    const Ramp r = steel();
    AnsiDocument block = blackDoc(12, 3);
    block.canvas.at(3, 1) = rungCell(r, 12);
    block.canvas.at(6, 1) = rungCell(r, 6);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Glow;
    o.box = lint::Box{0, 0, 11, 2};
    AnsiDocument doc = block;
    REQUIRE_FALSE(bwcli::shadeDocument(doc, o).edit.empty());
    Canvas plain = block.canvas, guarded = block.canvas;
    paintRegion(block.canvas, GlowBrush(r, 2, 2, false), {}).apply(plain);
    paintRegion(block.canvas, GlowBrush(r, 2, 2, true), {}).apply(guarded);
    REQUIRE_FALSE(plain == guarded);
    CHECK(doc.canvas == plain);
}

TEST_CASE("cli shade --rim over a selection wider and taller than one dab reaches every cell", "[cli][shade][rim]") {
    // a w block 596 by 300 on black: more than two 255-cell dabs across and
    // more than one down
    const Ramp r = steel();
    AnsiDocument block = blackDoc(600, 304);
    for (int y = 2; y <= 301; ++y)
        for (int x = 2; x <= 597; ++x)
            block.canvas.at(x, y) = rungCell(r, 8);
    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Rim;
    o.light = Compass::SE;
    AnsiDocument doc = block;
    const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
    CHECK(s.box.x0 == 0);
    CHECK(s.box.x1 == 599);
    // the far corner's edges, out of the first dab's reach, are lit
    CHECK(rungOf(r, doc.canvas.at(500, 301)) == 9);
    CHECK(rungOf(r, doc.canvas.at(597, 290)) == 9);
    Canvas want = block.canvas;
    paintRegion(block.canvas, RimLightBrush(r, Compass::SE), {}).apply(want);
    CHECK(doc.canvas == want);
}

TEST_CASE("cli shade --form dome over a selection wider than one dab is one dome over the whole box",
          "[cli][shade][form]") {
    // a 300 by 20 box: the first dab covers columns 0 to 254, the second
    // the rest
    const Mask box = Mask::rect(300, 20, 0, 0, 299, 19);
    const AnsiDocument before = blackDoc(300, 20);
    bwcli::ShadeOptions o = formOptions(FormShape::Dome, box);
    o.mask.reset();
    AnsiDocument doc = before;
    const bwcli::Shaded r = bwcli::shadeDocument(doc, o);
    CHECK(r.box.x1 == 299);
    // every cell, either side of column 255, at its tone of the whole box's dome
    const FormOptions dome{FormShape::Dome, false, false};
    const int laid = checkForm(before, doc, box, dome, Compass::NW);
    CHECK(laid > 3000);
    CHECK(int(r.edit.changes.size()) == laid);
    // and that isn't the first dab's own dome: a form per dab would differ
    const std::vector<int> whole = formRungs(steel(), box, dome, Compass::NW);
    const std::vector<int> first = formRungs(steel(), Mask::rect(300, 20, 0, 0, 254, 19), dome, Compass::NW);
    int differ = 0;
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x <= 254; ++x)
            differ += whole[size_t(y) * 300 + x] != first[size_t(y) * 300 + x];
    CHECK(differ > 100);
}

TEST_CASE("cli shade --despeckle over a selection wider than one dab clears specks either side of the seam as "
          "one pass does",
          "[cli][shade][despeckle]") {
    // steel up and down a rung every two columns, 320 by 20, shaded in a
    // box 300 wide: the first dab covers columns 0 to 254, the second 150
    // to 299 (its tip reaches to 404; the selection stops it)
    const Ramp r = steel();
    const int top = r.topRung();
    auto band = [&](int x) {
        const int p = (x / 2) % (2 * top);
        return p <= top ? p : 2 * top - p;
    };
    AnsiDocument clean;
    clean.ice = true;
    clean.canvas = Canvas(320, 20);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 320; ++x)
            clean.canvas.at(x, y) = rungCell(r, band(x));
    REQUIRE(lint::checkLadder(clean.canvas, r).clean());

    // a speck three rungs off its band, lighter in the dark half, darker in
    // the light: in the first dab only, on each side of column 255, and in
    // the second only
    const std::pair<int, int> specks[] = {{110, 4}, {254, 7}, {255, 12}, {296, 15}};
    AnsiDocument speck = clean;
    for (const auto& [x, y] : specks) {
        const int b = band(x);
        REQUIRE(b >= 4);
        REQUIRE(b <= top - 4);
        speck.canvas.at(x, y) = rungCell(r, b <= top / 2 ? b + 3 : b - 3);
    }
    // and one past the box, under the second dab's tip
    speck.canvas.at(305, 9) = rungCell(r, band(305) <= top / 2 ? band(305) + 3 : band(305) - 3);
    REQUIRE(lint::checkLadder(speck.canvas, r).findings.size() >= 5);

    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Despeckle;
    o.box = lint::Box{0, 0, 299, 19};
    AnsiDocument doc = speck;
    const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
    CHECK(s.edit.changes.size() == 4);
    for (const auto& [x, y] : specks) {
        INFO(x << "," << y);
        CHECK(doc.canvas.at(x, y) == clean.canvas.at(x, y));
    }
    CHECK(doc.canvas.at(305, 9) == speck.canvas.at(305, 9));

    // the same as one pass of the despeckle brush over the selection
    StrokeOptions so;
    so.selection = std::make_shared<Mask>(Mask::rect(320, 20, 0, 0, 299, 19));
    Canvas want = speck.canvas;
    paintRegion(speck.canvas, DespeckleBrush(r), {}, so).apply(want);
    CHECK(doc.canvas == want);
}

TEST_CASE("cli shade --despeckle reads a speck's neighbour across the seam between two dabs",
          "[cli][shade][despeckle]") {
    // the same bands, 510 by 20: the first dab covers columns 0 to 254, the
    // second 255 to 509, with no overlap
    const Ramp r = steel();
    const int top = r.topRung();
    auto band = [&](int x) {
        const int p = (x / 2) % (2 * top);
        return p <= top ? p : 2 * top - p;
    };
    AnsiDocument clean;
    clean.ice = true;
    clean.canvas = Canvas(510, 20);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 510; ++x)
            clean.canvas.at(x, y) = rungCell(r, band(x));
    REQUIRE(band(253) == 6);
    REQUIRE(band(254) == 7);
    REQUIRE(band(255) == 7);
    REQUIRE(band(256) == 8);

    // Specks on the edge rows, so each has one vertical neighbour: three
    // neighbours are the fewest a fix needs, so neither is fixed unless its
    // dab reads the cell across the seam (the left one for column 255, in
    // the second dab; the right one for column 254, in the first).
    const std::pair<int, int> specks[] = {{255, 0}, {254, 19}};
    AnsiDocument speck = clean;
    for (const auto& [x, y] : specks)
        speck.canvas.at(x, y) = rungCell(r, 4);

    bwcli::ShadeOptions o;
    o.ramp = r;
    o.mode = bwcli::ShadeMode::Despeckle;
    o.box = lint::Box{0, 0, 509, 19};
    AnsiDocument doc = speck;
    const bwcli::Shaded s = bwcli::shadeDocument(doc, o);
    CHECK(s.edit.changes.size() == 2);
    for (const auto& [x, y] : specks) {
        INFO(x << "," << y);
        CHECK(doc.canvas.at(x, y) == clean.canvas.at(x, y));
    }
    CHECK(doc.canvas == clean.canvas);
}

TEST_CASE("cli shade over half a pair settles the pair (PLAN §16)", "[cli][shade][wide]") {
    // a row of LightRed █ with a pair at columns 3-4; the box ends on the
    // pair's lead, so a mode that writes the lead leaves its continuation
    // cut off
    for (const bwcli::ShadeMode mode : {bwcli::ShadeMode::Step, bwcli::ShadeMode::Form, bwcli::ShadeMode::Despeckle, bwcli::ShadeMode::Rim}) {
        INFO("mode " << int(mode));
        AnsiDocument d;
        d.ice = true;
        d.canvas = Canvas(8, 3);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 8; ++x)
                d.canvas.at(x, y) = rungCell(fire(), 8);
        Cell lead = rungCell(fire(), 8);
        lead.ch = U'中';
        Cell cont = lead;
        cont.ch = Glyph::continuation();
        d.canvas.at(3, 1) = lead;
        d.canvas.at(4, 1) = cont;
        bwcli::ShadeOptions o = options(fire());
        o.mode = mode;
        o.form = FormShape::Plane;
        o.box = lint::Box{0, 0, 3, 2};
        bwcli::shadeDocument(d, o);
        const Cell& l = d.canvas.at(3, 1);
        const Cell& r = d.canvas.at(4, 1);
        if (r.ch.isContinuation()) {
            // the pair stayed whole, in the lead's colours
            CHECK(l.ch == Glyph(U'中'));
            CHECK(r.fg == l.fg);
            CHECK(r.bg == l.bg);
        } else {
            // or its lead was written over and the other half is a space
            CHECK(l.ch != Glyph(U'中'));
            CHECK(r.ch == Glyph(U' '));
        }
    }
}

TEST_CASE("cli shade --form --back-light --open-edge lays the core's form with them (#541)", "[cli][shade][form]") {
    // a log whose bottom runs off the canvas
    Mask m(36, 11);
    for (int y = 4; y < 11; ++y)
        for (int x = 3; x < 33; ++x)
            m.set(x, y);
    for (const bool back : {false, true})
        for (const bool open : {false, true}) {
            INFO("back light " << back << " open edge " << open);
            const AnsiDocument before = blackDoc(m.width(), m.height());
            AnsiDocument doc = before;
            bwcli::ShadeOptions o = formOptions(FormShape::Cylinder, m, Compass::N);
            o.backLight = back;
            o.openEdge = open;
            bwcli::shadeDocument(doc, o);
            FormOptions fo{FormShape::Cylinder, false, false};
            fo.backLight = back;
            fo.openCanvasEdge = open;
            // a back-lit form is mostly black, which the black canvas has
            CHECK(checkForm(before, doc, m, fo, Compass::N) > (back ? 20 : 100));
            if (back || open) {
                AnsiDocument plain = before;
                bwcli::shadeDocument(plain, formOptions(FormShape::Cylinder, m, Compass::N));
                CHECK(!(plain.canvas == doc.canvas));
            }
        }
}
