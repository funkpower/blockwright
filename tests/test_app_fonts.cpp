// TheDraw fonts in the app (PLAN §15, #18): the fonts folder kept in the
// settings and set in Edit > Preferences, a folder font copied into the
// project when a text layer takes it, and the CLI reading a project's copies.

#include "document.h"
#include "main_window.h"
#include "preferences.h"

#include "blockwright/ansi.h"
#include "blockwright/font_store.h"
#include "blockwright/project.h"
#include "blockwright/text.h"

#include "scratch_settings.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include "undo_stack.h"

#include <filesystem>
#include <functional>

using namespace bw;

namespace {

std::string tdfData(const char* name) { return bwtest::readFile(bwtest::dataDir() / "tdf" / name); }

void writeBytes(const QString& path, const std::string& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    REQUIRE(f.write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size()));
}

// A fonts folder in `tmp`: bw-all.tdf, bw-block.tdf in a subfolder and a
// broken.tdf.
QString fontsFolder(const QTemporaryDir& tmp) {
    const QString dir = tmp.filePath(QStringLiteral("fonts"));
    writeBytes(dir + QStringLiteral("/bw-all.tdf"), tdfData("bw-all.tdf"));
    writeBytes(dir + QStringLiteral("/more/bw-block.tdf"), tdfData("bw-block.tdf"));
    writeBytes(dir + QStringLiteral("/broken.tdf"), "not a font");
    return dir;
}

// The folder's font named `name`.
const FontCatalogue::Font& fontNamed(const FontCatalogue& c, const std::string& name) {
    for (const auto& f : c.fonts)
        if (f.ref.name == name)
            return f;
    FAIL("no font " << name);
    return c.fonts.front();
}

} // namespace

TEST_CASE("a font copy no layer uses is no unsaved content: undone, a flat save holds it all", "[fonts][project]") {
    // Codex round 1 (#168): the copy kept for redo made flatHoldsAll false
    // after the step that took it was undone.
    QTemporaryDir tmp;
    const QString dir = tmp.filePath(QStringLiteral("fonts"));
    writeBytes(dir + QStringLiteral("/bw-block.tdf"), tdfData("bw-block.tdf"));
    Document doc;
    doc.setFontsFolder(loadFontsFolder(dir));
    const FontCatalogue::Font block = fontNamed(*doc.fontsFolder(), "BW Block");
    REQUIRE(doc.flatHoldsAll());

    const LayerId id = doc.active()->props.id;
    TextSource s;
    s.text = U"Funk";
    s.face = block.ref;
    LayerProperties p = doc.active()->props;
    p.kind = LayerKind::Text;
    p.text = s;
    REQUIRE(doc.setLayerProperties(id, p, QStringLiteral("Text")));
    CHECK_FALSE(doc.flatHoldsAll());
    const Layer drawn = *doc.active();

    doc.undoStack()->undo();
    CHECK(doc.active()->props.kind == LayerKind::Cells);
    CHECK(doc.flatHoldsAll());
    QString error;
    const QString ans = tmp.filePath(QStringLiteral("piece.ans"));
    REQUIRE(doc.save(ans, doc.encode(), &error));
    CHECK_FALSE(doc.isModified());
    CHECK(doc.path() == ans);

    // redone with the folder gone, the copy kept for it draws the layer
    doc.setFontsFolder(nullptr);
    doc.undoStack()->redo();
    CHECK(*doc.active() == drawn);
    CHECK(doc.active()->cells == renderText(s, *block.resolvedFace()).cells);
    CHECK(doc.isModified());
    CHECK_FALSE(doc.flatHoldsAll());
}

TEST_CASE("a folder font a text layer takes is copied into the project and saved with it", "[fonts][project]") {
    QTemporaryDir tmp;
    const QString dir = fontsFolder(tmp);
    MainWindow w;
    Document& doc = *w.document();
    doc.setFontsFolder(loadFontsFolder(dir));
    // a copy: the catalogue goes when the folder is cleared
    const FontCatalogue::Font colour = fontNamed(*doc.fontsFolder(), "BW Colour");

    const LayerId id = doc.addLayer(LayerKind::Text);
    TextSource s;
    s.text = U"Funk";
    s.face = colour.ref;
    LayerProperties p = doc.active()->props;
    p.text = s;
    CHECK(doc.extras().fonts.empty());
    REQUIRE(doc.setLayerProperties(id, p, QStringLiteral("Text")));
    CHECK(doc.active()->cells == renderText(s, *colour.resolvedFace()).cells);
    REQUIRE(doc.extras().fonts.file(colour.ref.file));
    CHECK(doc.extras().fonts.files().size() == 1);

    // undone and redone with the folder gone: the copy draws it
    doc.setFontsFolder(nullptr);
    const Layer drawn = *doc.active();
    doc.undoStack()->undo();
    CHECK_FALSE(doc.active()->props.text);
    doc.undoStack()->redo();
    CHECK(*doc.active() == drawn);

    // a font neither the project nor the folder has is refused
    TextSource missing = s;
    missing.face.name = "BW Nothing";
    LayerProperties bad = drawn.props;
    bad.text = missing;
    CHECK_FALSE(doc.setLayerProperties(id, bad, QStringLiteral("Text")));

    // saved and opened with no fonts folder, the text is edited with the copy
    QString error;
    const QString zip = tmp.filePath(QStringLiteral("piece.bwp"));
    REQUIRE(w.saveFile(zip, &error, true));
    REQUIRE(QDir(dir).removeRecursively());
    MainWindow w2;
    REQUIRE(w2.openFile(zip, &error));
    Document& d2 = *w2.document();
    CHECK(d2.fontsFolder() == nullptr);
    REQUIRE(d2.extras().fonts.file(colour.ref.file));
    const Layer* opened = d2.layers().find(id);
    REQUIRE(opened);
    CHECK(opened->cells == drawn.cells);
    TextSource next = *opened->props.text;
    next.text = U"Power";
    LayerProperties np = opened->props;
    np.text = next;
    REQUIRE(d2.setLayerProperties(id, np, QStringLiteral("Text")));
    CHECK(d2.layers().find(id)->cells == renderText(next, *d2.extras().fonts.face(colour.ref)).cells);
}
