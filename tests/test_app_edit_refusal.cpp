// Edits the active layer refuses (#655, #656): typing, a drawing tool's
// press, and the selection and Edit commands on a locked, hidden, live Text,
// Generator or Reference layer change nothing and say why in the status bar
// (CanvasView::takesEdit, Document::editProblem's reason as a sentence). A
// refused Cut copies nothing; a glyph a Pixels layer can't hold is refused
// with the cursor left where it was.

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "select_tool.h"
#include "tool.h"

#include "util.h"

#include "blockwright/layer.h"
#include "blockwright/project.h"
#include "blockwright/text.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QStatusBar>
#include "undo_stack.h"

using namespace bw;

namespace {

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

void press(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent down(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &down);
    QKeyEvent up(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &up);
}

void mouse(CanvasView* v, QEvent::Type type, QPoint cell) {
    const QPointF at = v->cellRect(cell).center();
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent e(type, at, v->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held,
                  Qt::NoModifier);
    QApplication::sendEvent(v, &e);
}

enum class Refusal { Locked, Hidden, LiveText, Generator, Reference };

// What the status bar says for each.
QString reason(Refusal r) {
    switch (r) {
    case Refusal::Locked: return QStringLiteral("The layer is locked");
    case Refusal::Hidden: return QStringLiteral("The layer is hidden");
    case Refusal::LiveText: return QStringLiteral("A live Text layer is drawn from its text");
    case Refusal::Generator: return QStringLiteral("A Generator layer is drawn by its generator");
    case Refusal::Reference: return QStringLiteral("A Reference layer holds a picture, not cells");
    }
    return {};
}

// A window on a project with art on a Cells layer at the bottom and a live
// Text, a Generator and a Reference layer over it; the active layer is the
// one that refuses edits for `r`.
void refusing(MainWindow& w, Refusal r) {
    project::Project p;
    p.layers = LayerStack(80, 25);
    Layer art = makeLayer(LayerKind::Cells, 80, 25);
    for (int y = 1; y <= 4; ++y)
        for (int x = 2; x <= 11; ++x)
            art.cells.at(x, y).ch = U'a' + char32_t(x);
    const LayerId bottom = p.layers.add(std::move(art));
    TextSource source;
    source.text = U"x";
    source.wrapWidth = TextSource::kMaxWrapWidth;
    const LayerId text = p.layers.add(makeTextLayer(source));
    const LayerId generator = p.layers.add(makeLayer(LayerKind::Generator, 80, 25));
    const LayerId reference = p.layers.add(makeLayer(LayerKind::Reference, 80, 25));
    Document* doc = w.document();
    doc->replace(p, QStringLiteral("refusal.bwp"), FileForm::ProjectZip);
    switch (r) {
    case Refusal::Locked: {
        REQUIRE(doc->setActiveLayer(bottom));
        REQUIRE(doc->setLayerLocked(bottom, true));
        break;
    }
    case Refusal::Hidden: {
        REQUIRE(doc->setActiveLayer(bottom));
        REQUIRE(doc->setLayerVisible(bottom, false));
        break;
    }
    case Refusal::LiveText: REQUIRE(doc->setActiveLayer(text)); break;
    case Refusal::Generator: REQUIRE(doc->setActiveLayer(generator)); break;
    case Refusal::Reference: REQUIRE(doc->setActiveLayer(reference)); break;
    }
    REQUIRE_FALSE(doc->editable());
}

// What a refused edit must leave as it was, and the notices given since.
struct Watch {
    explicit Watch(MainWindow& w)
        : doc(w.document()), view(w.canvasView()), steps(doc->undoStack()->count()), layer(doc->layerCanvas()),
          shown(doc->canvas()), cursor(view->cellCursor()) {
        QObject::connect(view, &CanvasView::statusNotice, view,
                         [this](const QString& text) { notices << text; });
    }
    void unchanged() const {
        CHECK(doc->undoStack()->count() == steps);
        CHECK(doc->layerCanvas() == layer);
        CHECK(doc->canvas() == shown);
    }
    Document* doc;
    CanvasView* view;
    int steps;
    Canvas layer;
    Canvas shown;
    Cursor cursor;
    QStringList notices;
};

} // namespace

TEST_CASE("an edit the active layer refuses says why and changes nothing (#655)", "[layers][refusal]") {
    const Refusal r = GENERATE(Refusal::Locked, Refusal::Hidden, Refusal::LiveText, Refusal::Generator,
                               Refusal::Reference);
    CAPTURE(reason(r).toStdString());
    MainWindow w;
    refusing(w, r);
    CanvasView* v = w.canvasView();

    SECTION("typing") {
        w.tools()->setActive(QStringLiteral("keyboard"));
        v->setCellCursor({5, 5});
        Watch watch(w);
        SECTION("a glyph") {
            press(v, Qt::Key_A, QStringLiteral("a"));
        }
        SECTION("Backspace") {
            press(v, Qt::Key_Backspace);
        }
        SECTION("Del") {
            press(v, Qt::Key_Delete);
        }
        SECTION("a glyph key, F1") {
            press(v, Qt::Key_F1);
        }
        CHECK(watch.notices == QStringList{reason(r)});
        CHECK(w.statusBar()->currentMessage() == reason(r));
        CHECK(v->cellCursor() == watch.cursor);
        watch.unchanged();
    }
    SECTION("a drawing tool's press") {
        SECTION("the half-block brush") {
            w.tools()->setActive(QStringLiteral("halfBlock"));
        }
        SECTION("fill") {
            w.tools()->setActive(QStringLiteral("fill"));
        }
        Watch watch(w);
        mouse(v, QEvent::MouseButtonPress, {3, 2});
        mouse(v, QEvent::MouseMove, {6, 3});
        mouse(v, QEvent::MouseButtonRelease, {6, 3});
        CHECK(watch.notices == QStringList{reason(r)});
        CHECK(w.statusBar()->currentMessage() == reason(r));
        watch.unchanged();
    }
    SECTION("a selection or Edit command") {
        v->setSelection(Selection({2, 1, 10, 4}));
        const char* command = GENERATE("deleteSelection", "flipHorizontal", "flipVertical", "rotateClockwise",
                                       "rotateCounterClockwise");
        CAPTURE(command);
        QAction* a = act(w, command);
        REQUIRE(a->isEnabled());
        Watch watch(w);
        a->trigger();
        CHECK(watch.notices == QStringList{reason(r)});
        CHECK(w.statusBar()->currentMessage() == reason(r));
        CHECK_FALSE(w.selectTool()->floating());
        watch.unchanged();
    }
}

TEST_CASE("Cut on a layer that refuses edits copies nothing and says why (#656)", "[layers][refusal]") {
    const Refusal r = GENERATE(Refusal::Locked, Refusal::Hidden, Refusal::LiveText, Refusal::Generator,
                               Refusal::Reference);
    CAPTURE(reason(r).toStdString());
    MainWindow w;
    refusing(w, r);
    w.canvasView()->setSelection(Selection({2, 1, 10, 4}));
    QAction* cut = act(w, "cut");
    REQUIRE(cut->isEnabled());
    REQUIRE(w.selectTool()->clipboard().empty());
    Watch watch(w);
    cut->trigger();
    CHECK(watch.notices == QStringList{reason(r)});
    CHECK(w.statusBar()->currentMessage() == reason(r));
    CHECK(w.selectTool()->clipboard().empty());
    CHECK_FALSE(act(w, "paste")->isEnabled());
    watch.unchanged();
}

TEST_CASE("Cut on an editable layer still copies and clears", "[layers][refusal]") {
    MainWindow w;
    refusing(w, Refusal::Locked);
    Document* doc = w.document();
    REQUIRE(doc->setLayerLocked(doc->activeLayer(), false));
    w.canvasView()->setSelection(Selection({2, 1, 10, 4}));
    Watch watch(w);
    act(w, "cut")->trigger();
    CHECK(watch.notices.isEmpty());
    CHECK_FALSE(w.selectTool()->clipboard().empty());
    CHECK(doc->undoStack()->count() == watch.steps + 1);
    CHECK(doc->layerCanvas().at(2, 1).ch != watch.layer.at(2, 1).ch);
}

TEST_CASE("a glyph a Pixels layer can't hold is refused, the cursor staying (#655)", "[layers][refusal]") {
    MainWindow w;
    act(w, "newPixelLayer")->trigger();
    REQUIRE(w.document()->active()->props.kind == LayerKind::Pixels);
    w.tools()->setActive(QStringLiteral("keyboard"));
    CanvasView* v = w.canvasView();
    v->setCellCursor({5, 5});
    Watch watch(w);
    press(v, Qt::Key_A, QStringLiteral("a"));
    CHECK(watch.notices == QStringList{QStringLiteral("A Pixels layer holds no \u201ca\u201d")});
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("A Pixels layer holds no \u201ca\u201d"));
    CHECK(v->cellCursor() == watch.cursor);
    watch.unchanged();

    // a blank it holds is typed, and the cursor moves on
    watch.notices.clear();
    press(v, Qt::Key_Space, QStringLiteral(" "));
    CHECK(watch.notices.isEmpty());
    CHECK(v->cellCursor().x == 6);
}

TEST_CASE("the Pixels refusal quotes each glyph, whole, and never names a blank", "[layers][refusal]") {
    MainWindow w;
    act(w, "newPixelLayer")->trigger();
    REQUIRE(w.document()->active()->props.kind == LayerKind::Pixels);
    CanvasView* v = w.canvasView();
    Watch watch(w);
    CellEdit edit;
    int x = 0;
    for (const char32_t cp : {U'a', U'b', U'é', U'☺', U' ', U' ', U'c'}) {
        CellChange c;
        c.x = x++;
        c.y = 3;
        c.after.ch = Glyph(cp);
        edit.changes.push_back(c);
    }
    CHECK_FALSE(v->takesEdit(edit));
    CHECK(watch.notices == QStringList{QStringLiteral(
                               "A Pixels layer holds no “a”, “b”, “é”, “☺”, “c”")});
    watch.unchanged();
}
