// Moving and resizing a reference layer (#178): Alt+drag, or a plain drag
// with the Move/Transform tool, moves it by canvas pixels with a live
// preview and one undo step; the tool's corner handles resize it, the
// aspect kept unless Shift is held; Tool Options takes the place, size and
// scale as numbers. It still takes no paint and no export sees it.

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "system_input.h"
#include "tool.h"
#include "tool_options.h"
#include "transform_options.h"

#include "blockwright/composite.h"
#include "blockwright/project.h"

#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabletEvent>
#include <QTemporaryDir>
#include "undo_stack.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace bw;

namespace {

std::shared_ptr<const std::string> encoded(const QImage& image) {
    QByteArray bytes;
    QBuffer out(&bytes);
    REQUIRE(out.open(QIODevice::WriteOnly));
    REQUIRE(image.save(&out, "PNG"));
    return std::make_shared<const std::string>(bytes.toStdString());
}

QImage filled(int w, int h, QColor c) {
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(c);
    return image;
}

// A left-button event at view pixel `at` (these cases set zoom 2: a canvas
// pixel is two view pixels).
void mouse(CanvasView* v, QEvent::Type type, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    const QPointF p = v->toWidget(QRect(at, QSize(1, 1))).center();
    QMouseEvent e(type, p, v->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
    QApplication::sendEvent(v, &e);
}

void drag(CanvasView* v, QPoint from, QPoint to, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    mouse(v, QEvent::MouseButtonPress, from, mods);
    mouse(v, QEvent::MouseMove, to, mods);
    mouse(v, QEvent::MouseButtonRelease, to, mods);
}

QRect place(const Document* d, LayerId id) {
    const ReferenceImage& r = *d->layers().find(id)->props.reference;
    return {r.x, r.y, r.width, r.height};
}

// A red 40x20 picture at (8, 8), 80x40 canvas pixels, fully opaque.
LayerId addPicture(Document* d) {
    const LayerId id = d->addReferenceLayer(ReferenceImage{encoded(filled(40, 20, Qt::red)), 8, 8, 80, 40, 100});
    REQUIRE(id);
    REQUIRE(d->activeLayer() == id);
    return id;
}

// Types `text` over the number a spin box shows, as at the keyboard, and
// leaves it there, not committed.
void type(QAbstractSpinBox* box, const QString& text) {
    box->selectAll();
    for (const QChar c : text) {
        QKeyEvent e(QEvent::KeyPress, c.unicode(), Qt::NoModifier, QString(c));
        QApplication::sendEvent(box, &e);
    }
}

} // namespace

TEST_CASE("a moved and resized reference layer saves and opens where it was put", "[reference]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("placed.bwp"));
    {
        MainWindow w;
        Document* d = w.document();
        CanvasView* v = w.canvasView();
        v->setZoom(2);  // the zoom these cases' view pixels are worked out at
        const LayerId id = addPicture(d);
        w.tools()->setActive(QStringLiteral("move"));
        drag(v, {40, 40}, {20, 30});                        // to (-2, 3)
        drag(v, {156, 86}, {196, 86}, Qt::ShiftModifier);  // the bottom-right corner 20 right
        REQUIRE(place(d, id) == QRect(-2, 3, 100, 40));
        QString error;
        REQUIRE(d->saveProject(path, FileForm::ProjectZip, &error));
    }
    const project::Project read = project::read(path.toStdString());
    const Layer* layer = nullptr;
    for (std::size_t i = 0; i < read.layers.size(); ++i)
        if (read.layers[i].props.kind == LayerKind::Reference)
            layer = &read.layers[i];
    REQUIRE(layer);
    REQUIRE(layer->props.reference);
    CHECK(layer->props.reference->x == -2);
    CHECK(layer->props.reference->y == 3);
    CHECK(layer->props.reference->width == 100);
    CHECK(layer->props.reference->height == 40);
    CHECK(layer->props.reference->opacity == 100);

    // opened again, the view draws it there
    MainWindow w;
    w.document()->replace(read, path, FileForm::ProjectZip);
    REQUIRE(w.document()->setActiveLayer(layer->props.id));
    CHECK(w.canvasView()->referenceFrame() == QRect(-4, 6, 200, 80));
}
