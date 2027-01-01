// Reference layers in the main window (#178): File > Open Reference Image
// adds one, the view draws each visible one at its own place, size and
// opacity, Layer > Reference Opacity sets it, and tools leave it alone
// (moving and resizing it: test_app_reference_transform.cpp). Each is drawn
// in its place in the stack, under the visible art layers above it.

#include "canvas_view.h"
#include "document.h"
#include "exif_jpeg.h"
#include "main_window.h"
#include "reference_scale.h"
#include "tool.h"

#include "blockwright/palette.h"
#include "blockwright/project.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QDataStream>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStatusBar>
#include <QTemporaryDir>
#include "undo_stack.h"

#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace bw;

namespace {

QImage filled(int w, int h, QColor c) {
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(c);
    return image;
}

} // namespace

TEST_CASE("Open Reference Image adds a reference layer across the canvas, one undo step", "[reference]") {
    MainWindow w;
    Document* d = w.document();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const LayerId art = d->activeLayer();
    const int steps = d->undoStack()->count();
    const QString png = dir.filePath(QStringLiteral("wide.png"));
    REQUIRE(filled(200, 50, Qt::green).save(png));
    QString error;
    REQUIRE(w.loadReferenceImage(png, &error));

    // on top, active, the canvas's width at the picture's aspect, half opacity
    const Layer* l = d->active();
    REQUIRE(l);
    CHECK(l->props.kind == LayerKind::Reference);
    CHECK(d->layers()[d->layers().size() - 1].props.id == l->props.id);
    CHECK(l->props.name == "Reference 1");
    REQUIRE(l->props.reference);
    const ReferenceImage& r = *l->props.reference;
    CHECK(r.x == 0);
    CHECK(r.y == 0);
    CHECK(r.width == w.canvasView()->canvasPixels().width());
    CHECK(r.height == r.width / 4);
    CHECK(r.opacity == 50);
    CHECK(referenceImageType(*r.bytes) == "png");
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(d->undoStack()->undoText() == QStringLiteral("New Reference Layer"));

    d->undoStack()->undo();
    CHECK(d->layers().size() == 1);
    CHECK(d->activeLayer() == art);
    d->undoStack()->redo();
    REQUIRE(d->active()->props.reference);

    // a picture in another format is kept as a PNG of it
    const QString bmp = dir.filePath(QStringLiteral("pic.bmp"));
    REQUIRE(filled(10, 10, Qt::blue).save(bmp));
    REQUIRE(w.loadReferenceImage(bmp, &error));
    CHECK(referenceImageType(*d->active()->props.reference->bytes) == "png");
    CHECK(d->active()->props.name == "Reference 2");
    // one that won't decode is refused, and adds nothing
    const QString junk = dir.filePath(QStringLiteral("junk.png"));
    {
        QFile f(junk);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("not a picture");
    }
    CHECK_FALSE(w.loadReferenceImage(junk, &error));
    CHECK_FALSE(error.isEmpty());
    CHECK(d->layers().size() == 3);

    // saved with the project and opened again
    const QString bwp = dir.filePath(QStringLiteral("refs.bwp"));
    REQUIRE(w.saveFile(bwp, &error));
    MainWindow again;
    REQUIRE(again.openFile(bwp, &error));
    REQUIRE(again.document()->layers().size() == 3);
    CHECK(again.document()->project().layers == d->project().layers);
}
