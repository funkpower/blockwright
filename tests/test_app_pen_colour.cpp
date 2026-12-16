// The half-block tools (brush, line, rectangle, ellipse, fill) paint the
// pen's own colour, as the glyph and colorize brushes do: an mIRC colour
// 16-98 under IRC and an RGB colour under Micron land in the cells as they
// are, not as the nearest of the 16 (#745), on a pixel layer too (#750).

#include "util.h"

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "tool.h"

#include "blockwright/halfblock.h"
#include "blockwright/target.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QMouseEvent>

#include <string>

using namespace bw;

namespace {

void mouse(CanvasView* v, QEvent::Type type, QPoint cell, Qt::MouseButton button) {
    const QPointF at = v->cellRect(cell).center();
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent e(type, at, v->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held,
                  Qt::NoModifier);
    QApplication::sendEvent(v, &e);
}

void drag(CanvasView* v, QPoint from, QPoint to, Qt::MouseButton button) {
    mouse(v, QEvent::MouseButtonPress, from, button);
    mouse(v, QEvent::MouseMove, to, button);
    mouse(v, QEvent::MouseButtonRelease, to, button);
}

struct Case {
    const char* tool;
    bool filled;
};

// How many pixels (halves of pixel cells) show `c` exactly, and how many
// show `folded` instead.
std::pair<int, int> pixelsOf(const Canvas& cv, Color c, Color folded) {
    int exact = 0, wrong = 0;
    for (int y = 0; y < cv.height(); ++y)
        for (int x = 0; x < cv.width(); ++x)
            if (const auto h = halfColours(cv.at(x, y)))
                for (const Color half : {h->top, h->bottom}) {
                    exact += half == c;
                    wrong += half == folded;
                }
    return {exact, wrong};
}

} // namespace

TEST_CASE("the half-block tools paint an mIRC or RGB pen as it is, not the nearest of the 16 (#745)",
          "[app][draw][halfblock][irc][micron]") {
    const auto [target, colour] = GENERATE(std::pair{Target::Irc, swatchColor(77)},
                                           std::pair{Target::Micron, Color::fromRgb(Rgb{0x22, 0x99, 0x66})});
    const Case tool = GENERATE(Case{"halfBlock", false}, Case{"line", false}, Case{"rectangle", false},
                               Case{"rectangle", true}, Case{"ellipse", false}, Case{"ellipse", true},
                               Case{"fill", false});
    const Qt::MouseButton button = GENERATE(Qt::LeftButton, Qt::RightButton);
    REQUIRE_FALSE(colour.isIndexed());
    // the palette colour it would fold to, which a blank canvas doesn't show
    const Color folded = Color::indexed(colour.paletteIndex());
    REQUIRE(folded != Color::indexed(Black));
    INFO("target " << int(target) << ", tool " << tool.tool << (tool.filled ? " filled" : "") << ", button "
                   << (button == Qt::LeftButton ? "left" : "right"));

    MainWindow w;
    w.resize(1000, 700);
    w.show();
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    doc->setTarget(target);
    REQUIRE(doc->target() == target);
    Pen pen = v->pen();
    (button == Qt::LeftButton ? pen.fg : pen.bg) = colour;
    v->setPen(pen);
    w.tools()->setActive(QString::fromLatin1(tool.tool));
    REQUIRE(w.tools()->active()->id() == QString::fromLatin1(tool.tool));
    if (auto* filled = w.findChild<QAction*>(QStringLiteral("filledShapes")))
        filled->setChecked(tool.filled);

    drag(v, {4, 4}, {12, 8}, button);

    const Canvas& cv = doc->layerCanvas();
    const auto [exact, wrong] = pixelsOf(cv, colour, folded);
    CHECK(exact > 0);
    CHECK(wrong == 0);
    if (tool.filled || std::string(tool.tool) == "fill")
        CHECK(halfColours(cv.at(8, 6)) == HalfColours{colour, colour});
    if (std::string(tool.tool) == "fill")
        CHECK(exact == 2 * cv.width() * cv.height());
}

TEST_CASE("a palette pen paints as it did under ANSI (#745)", "[app][draw][halfblock]") {
    MainWindow w;
    w.resize(1000, 700);
    w.show();
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    Pen pen = v->pen();
    pen.fg = Color::indexed(LightRed);
    v->setPen(pen);
    w.tools()->setActive(QStringLiteral("rectangle"));
    w.findChild<QAction*>(QStringLiteral("filledShapes"))->setChecked(true);
    drag(v, {4, 4}, {12, 8}, Qt::LeftButton);
    Cell want;
    want.ch = kFullBlock;
    want.fg = Color::indexed(LightRed);
    CHECK(doc->layerCanvas().at(8, 6) == want);
}

TEST_CASE("on a pixel layer the half-block tools paint an mIRC or RGB pen as it is (#750)",
          "[app][draw][halfblock][pixels][irc][micron]") {
    const auto [target, colour] = GENERATE(std::pair{Target::Irc, swatchColor(77)},
                                           std::pair{Target::Micron, Color::fromRgb(Rgb{0x22, 0x99, 0x66})},
                                           std::pair{Target::Micron, Color::fromRgb(Rgb{0x12, 0x34, 0x57})});
    const Case tool = GENERATE(Case{"halfBlock", false}, Case{"line", false}, Case{"rectangle", false},
                               Case{"rectangle", true}, Case{"ellipse", false}, Case{"ellipse", true},
                               Case{"fill", false});
    const Qt::MouseButton button = GENERATE(Qt::LeftButton, Qt::RightButton);
    REQUIRE_FALSE(colour.isIndexed());
    const Color folded = Color::indexed(colour.paletteIndex());
    INFO("target " << int(target) << ", tool " << tool.tool << (tool.filled ? " filled" : "") << ", button "
                   << (button == Qt::LeftButton ? "left" : "right"));

    MainWindow w;
    w.resize(1000, 700);
    w.show();
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    doc->setTarget(target);
    w.findChild<QAction*>(QStringLiteral("newPixelLayer"))->trigger();
    REQUIRE(doc->active()->props.kind == LayerKind::Pixels);
    Pen pen = v->pen();
    (button == Qt::LeftButton ? pen.fg : pen.bg) = colour;
    v->setPen(pen);
    w.tools()->setActive(QString::fromLatin1(tool.tool));
    REQUIRE(w.tools()->active()->id() == QString::fromLatin1(tool.tool));
    if (auto* filled = w.findChild<QAction*>(QStringLiteral("filledShapes")))
        filled->setChecked(tool.filled);

    drag(v, {4, 4}, {12, 8}, button);

    // the composite, over a black ground: every painted pixel shows the pen
    const Canvas& shown = doc->canvas();
    const auto [exact, wrong] = pixelsOf(shown, colour, folded);
    CHECK(exact > 0);
    CHECK(wrong == 0);
    const Cell& stored = doc->active()->cells.at(8, 6);
    if (tool.filled || std::string(tool.tool) == "fill") {
        CHECK(halfColours(stored) == HalfColours{colour, colour});
        CHECK(halfColours(shown.at(8, 6)) == HalfColours{colour, colour});
    }
    // fill takes the whole clear layer, which is one region
    if (std::string(tool.tool) == "fill")
        CHECK(exact == 2 * shown.width() * shown.height());
}

TEST_CASE("the eyedropper on a pixel layer picks the pixel's colour as it is (#750)",
          "[app][draw][eyedropper][pixels][irc]") {
    const Qt::MouseButton button = GENERATE(Qt::LeftButton, Qt::RightButton);
    const Color colour = swatchColor(77);
    MainWindow w;
    w.resize(1000, 700);
    w.show();
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    doc->setTarget(Target::Irc);
    w.findChild<QAction*>(QStringLiteral("newPixelLayer"))->trigger();
    Pen pen = v->pen();
    pen.fg = colour;
    v->setPen(pen);
    w.tools()->setActive(QStringLiteral("fill"));
    drag(v, {4, 4}, {4, 4}, Qt::LeftButton);
    REQUIRE(halfColours(doc->active()->cells.at(4, 4)) == HalfColours{colour, colour});

    pen.fg = pen.bg = Color::indexed(Blue);
    v->setPen(pen);
    w.tools()->setActive(QStringLiteral("eyedropper"));
    drag(v, {6, 6}, {6, 6}, button);
    CHECK((button == Qt::LeftButton ? v->pen().fg : v->pen().bg) == colour);
}
