// TheDraw fonts in text layers (PLAN §15, #18): font files keyed by their
// sha256, a face reference resolved through the project's copies and the
// fonts folder, the folder's catalogue, and the copies in the project file
// (fonts/<sha256>.tdf, format 1.2).

#include "blockwright/font_store.h"

#include "blockwright/project.h"
#include "blockwright/text.h"
#include "util.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace bw;
using bw::project::Entries;
using bw::project::Project;
using bw::project::ProjectError;
namespace fs = std::filesystem;

namespace {

std::string tdfData(const std::string& name) { return bwtest::readFile(bwtest::dataDir() / "tdf" / name); }

FontFilePtr fontFile(const std::string& name) { return loadFontFile(tdfData(name)); }

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "font-store" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void writeFile(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << bytes;
}

FaceRef tdfRef(const FontFile& file, int index) {
    FaceRef ref;
    ref.kind = FaceRef::Kind::Tdf;
    ref.file = file.sha256;
    ref.index = index;
    ref.name = file.names.at(static_cast<std::size_t>(index));
    return ref;
}

TextSource tdfSource(std::u32string text, const FontFile& file, int index = 0) {
    TextSource s;
    s.text = std::move(text);
    s.face = tdfRef(file, index);
    return s;
}

QJsonObject object(const std::string& text) {
    return QJsonDocument::fromJson(QByteArray(text.data(), static_cast<qsizetype>(text.size()))).object();
}

std::string json(const QJsonObject& o) {
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

std::string layerPath(const Layer& l) { return "layers/" + std::to_string(l.props.id) + ".json"; }
std::string fontPath(const FontFile& f) { return "fonts/" + f.sha256 + ".tdf"; }

// A project with one TheDraw text layer in bw-block, its file copied in.
Project blockProject(FontFilePtr* fileOut = nullptr) {
    const FontFilePtr file = fontFile("bw-block.tdf");
    Project p;
    p.layers = LayerStack(80, 25);
    p.fonts.add(file);
    p.layers.add(makeTextLayer(tdfSource(U"Funk", *file), "Title", 2, 1, {&p.fonts, nullptr}));
    if (fileOut)
        *fileOut = file;
    return p;
}

std::string refusal(const Entries& e) {
    try {
        project::decode(e);
    } catch (const ProjectError& err) {
        return err.what();
    }
    return "(read)";
}

void checkSaves(const Project& p, const fs::path& dir) {
    project::writeZip(p, dir / "piece.bwp");
    CHECK(project::read(dir / "piece.bwp") == p);
    project::writeDirectory(p, dir / "piece");
    CHECK(project::read(dir / "piece") == p);
}

} // namespace

TEST_CASE("a TheDraw text layer's font is copied into the project and reads back", "[tdf][fonts][project]") {
    FontFilePtr file;
    const Project p = blockProject(&file);
    const Layer& l = p.layers[0];
    const Entries e = project::encode(p);
    CHECK(object(e.at("manifest.json")).value("version").toString() == "1.3");
    CHECK(e.at(fontPath(*file)) == file->bytes);
    const QJsonObject layer = object(e.at(layerPath(l)));
    CHECK_FALSE(layer.contains("source"));
    const QJsonObject face = layer.value("tdfSource").toObject().value("face").toObject();
    CHECK(face.value("kind").toString() == "tdf");
    CHECK(face.value("file").toString().toStdString() == file->sha256);
    CHECK(face.value("index").toInt() == 0);
    CHECK(face.value("name").toString() == "BW Block");

    const Project back = project::decode(e);
    CHECK(back == p);
    CHECK(back.layers[0].cells == l.cells);
    CHECK(back.layers[0].props.text == l.props.text);
    REQUIRE(back.fonts.file(file->sha256));
    CHECK(back.fonts.file(file->sha256)->bytes == file->bytes);
    checkSaves(p, scratch("round-trip"));

    // a pixel source stays under "source"
    Project pixel = p;
    TextSource s;
    s.text = U"x";
    pixel.layers.add(makeTextLayer(s, "pixel"));
    const QJsonObject pl = object(project::encode(pixel).at(layerPath(pixel.layers[1])));
    CHECK(pl.contains("source"));
    CHECK_FALSE(pl.contains("tdfSource"));
}

TEST_CASE("a tampered or missing font copy is refused cleanly", "[tdf][fonts][project]") {
    FontFilePtr file;
    const Project p = blockProject(&file);
    const Entries good = project::encode(p);
    REQUIRE(refusal(good) == "(read)");

    // a byte changed: the copy no longer hashes to its name
    Entries tampered = good;
    tampered[fontPath(*file)][100] ^= 1;
    CHECK(refusal(tampered).find("its bytes hash to") != std::string::npos);

    // bytes that hash to their name but aren't a TheDraw file
    Entries garbage = good;
    garbage["fonts/" + sha256Hex("not a font") + ".tdf"] = "not a font";
    CHECK(refusal(garbage).find("fonts/" + sha256Hex("not a font") + ".tdf: ") != std::string::npos);

    // over the size a .tdf file may be
    Entries big = good;
    const std::string huge(kMaxTdfBytes + 1, '\0');
    big["fonts/" + sha256Hex(huge) + ".tdf"] = huge;
    CHECK(refusal(big).find("is over") != std::string::npos);

    // the copy a layer names is gone
    Entries missing = good;
    missing.erase(fontPath(*file));
    CHECK(refusal(missing).find("no " + fontPath(*file) + " in the project") != std::string::npos);

    // the copy is there but the font the layer names isn't in it
    const auto withFace = [&](auto change) {
        Entries e = good;
        QJsonObject o = object(e.at(layerPath(p.layers[0])));
        QJsonObject s = o.value("tdfSource").toObject();
        QJsonObject f = s.value("face").toObject();
        change(f);
        s["face"] = f;
        o["tdfSource"] = s;
        e[layerPath(p.layers[0])] = json(o);
        return refusal(e);
    };
    CHECK(withFace([](QJsonObject&) {}) == "(read)");
    CHECK(withFace([](QJsonObject& f) { f["index"] = 1; }).find("the file has no such font") != std::string::npos);
    CHECK(withFace([](QJsonObject& f) { f["name"] = "BW Blocky"; }).find("the file has no such font") !=
          std::string::npos);
    CHECK(withFace([](QJsonObject& f) { f["file"] = "ABC"; }).find("not a sha256") != std::string::npos);
    CHECK(withFace([](QJsonObject& f) { f["index"] = -1; }) != "(read)");
    CHECK(withFace([](QJsonObject& f) { f.remove("file"); }) != "(read)");
}

TEST_CASE("the copy is what a project opens with when the fonts folder no longer has the font",
          "[tdf][fonts][project]") {
    const fs::path dir = scratch("folder-gone");
    writeFile(dir / "fonts" / "block.tdf", tdfData("bw-block.tdf"));
    const auto folder = std::make_unique<FontCatalogue>(scanFontsFolder(dir / "fonts"));
    REQUIRE(folder->fonts.size() == 1);
    const FaceRef ref = folder->fonts[0].ref;

    // set from the folder, copied into the project as the app does
    Project p;
    p.layers = LayerStack(80, 25);
    TextSource s;
    s.text = U"Funk";
    s.face = ref;
    p.layers.add(makeTextLayer(s, "Title", 0, 0, {&p.fonts, &folder->store}));
    p.fonts.add(folder->store.file(ref.file));
    project::writeZip(p, dir / "piece.bwp");
    project::writeDirectory(p, dir / "piece");

    fs::remove_all(dir / "fonts");
    for (const fs::path& path : {dir / "piece.bwp", dir / "piece"}) {
        Project back = project::read(path);
        CHECK(back == p);
        const FontCatalogue empty = scanFontsFolder(dir / "fonts");
        const FontSources fonts{&back.fonts, &empty.store};
        CHECK_FALSE(textSourceProblem(*back.layers[0].props.text, fonts));
        // and its text is edited with the copy
        TextSource next = s;
        next.text = U"Power";
        Layer& l = back.layers[0];
        CHECK(applyEdit(l, textEdit(l, next), false, fonts));
        CHECK(l.cells == renderText(next, *back.fonts.face(ref)).cells);
    }
}

TEST_CASE("a 1.1 reader drops a TheDraw source and shows the saved cells", "[tdf][fonts][project]") {
    FontFilePtr file;
    const Project p = blockProject(&file);
    Entries e = project::encode(p);
    // what a 1.1 reader does with the layer: "tdfSource" is a key it doesn't
    // know and drops; fonts/ is a file it doesn't know and keeps
    QJsonObject o = object(e.at(layerPath(p.layers[0])));
    o.remove("tdfSource");
    e[layerPath(p.layers[0])] = json(o);
    const Project old = project::decode(e);
    CHECK(old.layers[0].props.kind == LayerKind::Text);
    CHECK_FALSE(old.layers[0].props.text);
    CHECK(old.layers[0].cells == p.layers[0].cells);

    // and the keys can't be mixed up
    const auto withLayer = [&](auto change) {
        Entries x = project::encode(p);
        QJsonObject l = object(x.at(layerPath(p.layers[0])));
        change(l);
        x[layerPath(p.layers[0])] = json(l);
        return refusal(x);
    };
    CHECK(withLayer([](QJsonObject& l) {
              l["source"] = l.value("tdfSource");
              l.remove("tdfSource");
          }).find("a tdf face under \"source\"") != std::string::npos);
    CHECK(withLayer([](QJsonObject& l) { l["source"] = l.value("tdfSource"); }).find("both") != std::string::npos);
    CHECK(withLayer([](QJsonObject& l) {
              QJsonObject s = l.value("tdfSource").toObject();
              s["face"] = QJsonObject{{"kind", "pixel"}, {"name", "block"}};
              l["tdfSource"] = s;
          }).find("a pixel face under \"tdfSource\"") != std::string::npos);
}
