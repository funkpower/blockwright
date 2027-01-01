// Live text layers (PLAN §15): drawing a source through a face, the
// property-undo steps (typing runs, settings, Bake) and the source in the
// project file.

#include "blockwright/text.h"

#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "util.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

// test_project.cpp's allocation hook: while not 0, an allocation on this
// thread of more bytes than this throws std::bad_alloc.
namespace bwtest {
extern thread_local std::size_t largestAllocation;
}

using namespace bw;
using bw::project::Entries;
using bw::project::Project;
using bw::project::ProjectError;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "text" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

TextSource source(std::u32string text, std::string face = "block") {
    TextSource s;
    s.text = std::move(text);
    s.face.name = std::move(face);
    return s;
}

Project projectWith(Layer layer) {
    Project p;
    p.layers = LayerStack(80, 25);
    p.layers.add(std::move(layer));
    return p;
}

std::string json(const QJsonObject& o) {
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

QJsonObject object(const std::string& text) {
    return QJsonDocument::fromJson(QByteArray(text.data(), static_cast<qsizetype>(text.size()))).object();
}

// The project's single layer's JSON, changed by `edit`, then decoded.
template <typename Edit>
Project decodeEdited(const Project& p, Edit edit) {
    Entries e = project::encode(p);
    const std::string path = "layers/" + std::to_string(p.layers[0].props.id) + ".json";
    QJsonObject o = object(e.at(path));
    edit(o);
    e[path] = json(o);
    return project::decode(e);
}

// The project through a zip and a directory, each read back.
void checkSaves(const Project& p, const fs::path& dir) {
    project::writeZip(p, dir / "piece.bwp");
    CHECK(project::read(dir / "piece.bwp") == p);
    project::writeDirectory(p, dir / "piece");
    CHECK(project::read(dir / "piece") == p);
}

} // namespace

// A live text layer whose cells aren't what its source draws: a project
// saved with `A` whose source was then edited to `B` in its layer file opens
// with the cells it saved (PLAN §15). Codex round 1.
namespace {
Layer openedStale() {
    Layer l = makeTextLayer(source(U"A"), "t", 2, 1);
    l.props.text->text = U"B";
    return l;
}
} // namespace

TEST_CASE("undoing any step gives back the exact cells before it", "[text][undo]") {
    const Layer opened = openedStale();
    const Canvas drawnB = makeTextLayer(source(U"B")).cells, drawnC = makeTextLayer(source(U"C")).cells;

    // a new text redraws; its undo puts the opened cells back, not B drawn
    Layer l = opened;
    TextSource c = *l.props.text;
    c.text = U"C";
    const LayerPropsEdit edit = textEdit(l, c);
    applyEdit(l, edit);
    CHECK(l.cells == drawnC);
    applyEdit(l, edit, true);
    CHECK(l == opened);
    applyEdit(l, edit);
    CHECK(l.cells == drawnC);

    // a run of typing that ends on the text it started from redraws it, and
    // its undo gives the opened cells back
    l = opened;
    TextSource bc = *l.props.text;
    bc.text = U"BC";
    LayerPropsEdit run = textEdit(l, bc, 7);
    applyEdit(l, run);
    const LayerPropsEdit back = textEdit(l, *opened.props.text, 7);
    applyEdit(l, back);
    REQUIRE(mergeEdits(run, back));
    CHECK(l.cells == drawnB);
    const Layer typed = l;
    applyEdit(l, run, true);
    CHECK(l == opened);
    applyEdit(l, run);
    CHECK(l == typed);
    // a run whose first step changed nothing takes the next one's cells
    l = opened;
    LayerPropsEdit idle = textEdit(l, *opened.props.text, 8);
    CHECK_FALSE(idle.cellsBefore);
    applyEdit(l, idle);
    const LayerPropsEdit typedC = textEdit(l, c, 8);
    applyEdit(l, typedC);
    REQUIRE(mergeEdits(idle, typedC));
    applyEdit(l, idle, true);
    CHECK(l == opened);

    // Bake keeps the opened cells; its undo gives the live layer back as it was
    l = opened;
    const LayerPropsEdit baking = bakeEdit(l);
    applyEdit(l, baking);
    CHECK(l.props.kind == LayerKind::Cells);
    CHECK(l.cells == opened.cells);
    applyEdit(l, baking, true);
    CHECK(l == opened);
    applyEdit(l, baking);
    CHECK(l.cells == opened.cells);
}

TEST_CASE("Bake keeps the cells and drops the source; undo gives the live layer back", "[text][undo][bake]") {
    LayerStack stack(80, 25);
    TextSource s = source(U"funkpower", "vga");
    s.colour = LightMagenta;
    const LayerId id = stack.add(makeTextLayer(s, "Title", 5, 2));
    const Layer live = *stack.find(id);

    const LayerPropsEdit e = bakeEdit(live);
    CHECK(e.id == id);
    CHECK(e.before == live.props);
    applyEdit(stack, e);
    const Layer baked = *stack.find(id);
    CHECK(baked.props.kind == LayerKind::Cells);
    CHECK_FALSE(baked.props.text);
    CHECK(baked.props.name == "Title");
    CHECK(baked.props.x == 5);
    CHECK(baked.props.y == 2);
    CHECK(baked.cells == live.cells);
    CHECK(layerPaintable(baked, 5, 2));
    CHECK(bake(live) == baked);

    applyEdit(stack, e, true);
    CHECK(*stack.find(id) == live);
    applyEdit(stack, e);
    CHECK(*stack.find(id) == baked);
}

TEST_CASE("a live text layer's source is saved in its layer file", "[text][project]") {
    TextSource s = source(U"funk\npower é", "mini");
    s.textCase = TextCase::Capitals;
    s.letterSpacing = 2;
    s.lineSpacing = 1;
    s.align = TextAlign::Centre;
    s.wrapWidth = 40;
    s.colour = Yellow;
    const Project p = projectWith(makeTextLayer(s, "Title", 4, 3));
    const Entries e = project::encode(p);
    const QJsonObject layer = object(e.at("layers/" + std::to_string(p.layers[0].props.id) + ".json"));
    CHECK(layer.value("kind").toString() == "text");
    const QJsonObject src = layer.value("source").toObject();
    CHECK(src.value("text").toString() == QString::fromUtf8("funk\npower é"));
    const QJsonObject face = src.value("face").toObject();
    CHECK(face.value("kind").toString() == "pixel");
    CHECK(face.value("name").toString() == "mini");
    CHECK(src.value("case").toString() == "capitals");
    CHECK(src.value("letterSpacing").toInt() == 2);
    CHECK(src.value("lineSpacing").toInt() == 1);
    CHECK(src.value("align").toString() == "centre");
    CHECK(src.value("wrapWidth").toInt() == 40);
    CHECK(src.value("colour").toInt() == Yellow);

    const Project back = project::decode(e);
    CHECK(back == p);
    REQUIRE(back.layers[0].props.text);
    CHECK(*back.layers[0].props.text == s);
    checkSaves(p, scratch("source"));

    // only a live text layer has the key
    Project plain = projectWith(makeLayer(LayerKind::Text, 3, 1, "plain"));
    CHECK_FALSE(object(project::encode(plain).at("layers/" + std::to_string(plain.layers[0].props.id) + ".json")).contains("source"));
}

TEST_CASE("a project whose cells aren't what its source draws opens with its cells", "[text][project]") {
    // what a 1.0 reader shows (PLAN §6, §15): the source is only redrawn when it changes
    const Project saved = projectWith(makeTextLayer(source(U"A"), "t", 2, 1));
    const Project opened = decodeEdited(saved, [](QJsonObject& o) {
        QJsonObject s = o.value("source").toObject();
        s["text"] = "B";
        o["source"] = s;
    });
    const Layer& l = opened.layers[0];
    CHECK(l.cells == saved.layers[0].cells);
    REQUIRE(l.props.text);
    CHECK(l.props.text->text == U"B");
    CHECK(project::decode(project::encode(opened)) == opened);
}

TEST_CASE("a reader refuses a source it can't draw or that is misplaced", "[text][project]") {
    const Project p = projectWith(makeTextLayer(source(U"x"), "t"));
    const auto refuses = [&](auto edit) {
        try {
            decodeEdited(p, edit);
        } catch (const ProjectError& e) {
            return std::string(e.what());
        }
        return std::string("(read)");
    };
    const auto inSource = [&](auto change) {
        return refuses([&](QJsonObject& o) {
            QJsonObject s = o.value("source").toObject();
            change(s);
            o["source"] = s;
        });
    };
    const auto inFace = [&](auto change) {
        return inSource([&](QJsonObject& s) {
            QJsonObject f = s.value("face").toObject();
            change(f);
            s["face"] = f;
        });
    };
    CHECK(refuses([](QJsonObject& o) { o["kind"] = "cells"; }).find("cells layer has a text source") !=
          std::string::npos);
    CHECK(inFace([](QJsonObject& f) { f["name"] = "nope"; }).find("no pixel face \"nope\"") != std::string::npos);
    CHECK(inFace([](QJsonObject& f) { f["kind"] = "truetype"; }).find("unknown face kind") != std::string::npos);
    // a TheDraw face goes under "tdfSource" (test_font_store.cpp)
    CHECK(inFace([](QJsonObject& f) { f["kind"] = "tdf"; }).find("a tdf face under \"source\"") != std::string::npos);
    CHECK(inSource([](QJsonObject& s) { s["case"] = "lower"; }).find("unknown case") != std::string::npos);
    CHECK(inSource([](QJsonObject& s) { s["align"] = "center"; }).find("unknown alignment") != std::string::npos);
    CHECK(inSource([](QJsonObject& s) { s["text"] = 3; }).find("\"text\" is not a string") != std::string::npos);
    CHECK(inSource([](QJsonObject& s) { s["letterSpacing"] = 65; }) != "(read)");
    CHECK(inSource([](QJsonObject& s) { s["lineSpacing"] = -1; }) != "(read)");
    CHECK(inSource([](QJsonObject& s) { s["wrapWidth"] = 65536; }) != "(read)");
    CHECK(inSource([](QJsonObject& s) { s["colour"] = 16; }) != "(read)");
    CHECK(inSource([](QJsonObject& s) { s.remove("face"); }) != "(read)");
    CHECK(refuses([](QJsonObject& o) { o["source"] = "x"; }) != "(read)");
    // and the untouched file reads
    CHECK(refuses([](QJsonObject&) {}) == "(read)");
}
