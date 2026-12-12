// File > Export PNG...: the picture the canvas shows, written as
// blockwright-cli render writes it (renderDocument).

#include "util.h"

#include "document.h"
#include "main_window.h"

#include "blockwright/render.h"
#include "blockwright/xbin.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QColor>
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

TEST_CASE("exportPngImage draws cells as the canvas shows them with iCE colours off") {
    QTemporaryDir dir;
    MainWindow w;
    AnsiDocument d;
    d.canvas = Canvas(2, 1);
    d.ice = true;
    d.canvas.at(0, 0).bg = Color::indexed(12);
    d.canvas.at(1, 0).bg = Color::fromRgb(Rgb{250, 10, 10});
    w.document()->replace(d, QString());
    auto* ice = w.findChild<QAction*>(QStringLiteral("iceColours"));
    REQUIRE(ice);
    if (ice->isChecked())
        ice->trigger();
    REQUIRE_FALSE(w.document()->ansi().ice);
    Canvas shown = w.document()->ansi().canvas;
    for (int x = 0; x < 2; ++x)
        shown.at(x, 0) = iceCell(shown.at(x, 0), false);
    const QImage want = renderCanvas(shown, glyphWidth(w.document()->ansi()));
    const QString path = dir.filePath(QStringLiteral("x.png"));
    QString error;
    REQUIRE(w.exportPngImage(path, &error));
    QImage got;
    REQUIRE(got.load(path));
    CHECK(QColor(got.pixel(0, 0)).name().toStdString() == "#aa0000");
    CHECK(QColor(got.pixel(0, 0)).name().toStdString() == QColor(want.pixel(0, 0)).name().toStdString());
    CHECK(QColor(got.pixel(9, 0)).name().toStdString() == QColor(want.pixel(9, 0)).name().toStdString());
    CHECK(got.convertToFormat(QImage::Format_RGB32) == want.convertToFormat(QImage::Format_RGB32));
}

TEST_CASE("exportPngImage keeps a 24-bit background under the Micron target, as the canvas does") {
    QTemporaryDir dir;
    MainWindow w;
    AnsiDocument d;
    d.canvas = Canvas(2, 1);
    d.canvas.at(0, 0).bg = Color::fromRgb(Rgb{250, 10, 10});
    d.canvas.at(1, 0).bg = Color::indexed(12);
    w.document()->replace(d, QString());
    REQUIRE(w.document()->setTarget(Target::Micron));
    const QString path = dir.filePath(QStringLiteral("m.png"));
    QString error;
    REQUIRE(w.exportPngImage(path, &error));
    QImage got;
    REQUIRE(got.load(path));
    CHECK(QColor(got.pixel(0, 0)).name().toStdString() == "#fa0a0a");
    // the indexed cell still goes through iCE as the canvas shows it
    Canvas shown = w.document()->ansi().canvas;
    shown.at(1, 0) = iceCell(shown.at(1, 0), w.document()->ansi().ice);
    const QImage want = renderCanvas(shown, glyphWidth(w.document()->ansi()));
    CHECK(QColor(got.pixel(9, 0)).name().toStdString() == QColor(want.pixel(9, 0)).name().toStdString());
}
