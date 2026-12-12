// File > Export PNG...: the picture the canvas shows, written as
// blockwright-cli render writes it (renderDocument).

#include "util.h"

#include "document.h"
#include "main_window.h"

#include "blockwright/render.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QImage>
#include <QTemporaryDir>

#include <string>

using namespace bw;

namespace {

AnsiDocument tux() {
    const auto p = bwtest::dataDir() / "xbin" / "tux-palette-font.xb";
    const std::string data = bwtest::readFile(p);
    return parseArt(data, artFormatOf(p.string(), data));
}

} // namespace

TEST_CASE("File has an Export PNG action next to the other exports") {
    MainWindow w;
    auto* a = w.findChild<QAction*>(QStringLiteral("exportPng"));
    REQUIRE(a);
    CHECK(a->isEnabled());
    CHECK(a->text().contains(QStringLiteral("PNG")));
}

TEST_CASE("exportPngImage writes what renderDocument draws, at the letter spacing shown") {
    QTemporaryDir dir;
    MainWindow w;
    const AnsiDocument t = tux();
    REQUIRE(t.palette);
    w.document()->replace(t, QString());  // unsaved: no path
    const QString path = dir.filePath(QStringLiteral("tux.png"));
    QString error;
    for (const bool nine : {false, true}) {
        if (nine != (glyphWidth(w.document()->ansi()) == 9))
            w.findChild<QAction*>(QStringLiteral("ninePx"))->trigger();
        REQUIRE(w.exportPngImage(path, &error));
        QImage got;
        REQUIRE(got.load(path));
        const QImage want = renderDocument(w.document()->ansi());
        const int gw = glyphWidth(w.document()->ansi());
        CHECK(gw == (nine ? 9 : 8));
        CHECK(got.width() == t.canvas.width() * gw);
        CHECK(got.size() == want.size());
        CHECK(got.convertToFormat(QImage::Format_RGB32) == want.convertToFormat(QImage::Format_RGB32));
    }
}

TEST_CASE("exportPngImage reports a write failure and leaves no file") {
    QTemporaryDir dir;
    MainWindow w;
    w.document()->replace(tux(), QString());
    QString error;
    CHECK_FALSE(w.exportPngImage(dir.filePath(QStringLiteral("no/such/dir/x.png")), &error));
    CHECK_FALSE(error.isEmpty());
}
