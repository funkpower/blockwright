// The Text tool (PLAN §15, #18): a click makes or edits a text layer,
// typing edits its source a run at a time, the Tool Options set its
// settings, the face picker, and Bake Text.

#include "canvas_view.h"
#include "document.h"
#include "face_picker.h"
#include "layers_dock.h"
#include "main_window.h"
#include "preferences.h"
#include "select_tool.h"
#include "settings.h"
#include "text_options.h"
#include "text_tool.h"
#include "tool.h"
#include "tool_options.h"
#include "toolbox.h"

#include "blockwright/font_store.h"
#include "blockwright/irc.h"
#include "blockwright/big_text.h"
#include "blockwright/layer.h"
#include "blockwright/text.h"

#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QProxyStyle>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyleOptionViewItem>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include "undo_stack.h"

#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

using namespace bw;

// While not 0, an allocation on this thread of more bytes than this throws
// std::bad_alloc. The whole app test binary allocates through this, which
// otherwise is malloc.
namespace bwtest {
thread_local std::size_t largestAllocation = 0;
}

void* operator new(std::size_t size) {
    if (bwtest::largestAllocation && size > bwtest::largestAllocation)
        throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

QAction* act(MainWindow& w, const QString& name) {
    auto* a = w.findChild<QAction*>(name);
    REQUIRE(a);
    return a;
}

void use(MainWindow& w, const char* id) {
    act(w, QString::fromLatin1(id) + QStringLiteral("Tool"))->trigger();
    REQUIRE(w.tools()->active()->id() == QString::fromLatin1(id));
}

// A left click in the middle of canvas cell (x, y).
void click(CanvasView* v, int x, int y) {
    const QPointF at = v->cellRect(QPoint(x, y)).center();
    for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, at, v->mapToGlobal(at), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::MouseButtons(Qt::LeftButton) : Qt::NoButton,
                      Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    }
}

void key(QWidget* w, int k, const QString& text = {}, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress, k, mods, text);
    QApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, mods, text);
    QApplication::sendEvent(w, &release);
}

void type(QWidget* w, const QString& text) {
    for (QChar ch : text)
        key(w, ch.toUpper().unicode(), QString(ch));
}

const TextSource& sourceOf(Document* d) {
    const Layer* l = d->active();
    REQUIRE(l);
    REQUIRE(l->props.text);
    return *l->props.text;
}

TextTool* textTool(MainWindow& w) {
    auto* t = qobject_cast<TextTool*>(w.tools()->find(QStringLiteral("text")));
    REQUIRE(t);
    return t;
}

// A text layer at (2, 1) holding `text`, made with the tool.
void makeText(MainWindow& w, const QString& text) {
    use(w, "text");
    click(w.canvasView(), 2, 1);
    type(w.canvasView(), text);
}

} // namespace

TEST_CASE("typing edits the text layer, a run of it one undo step", "[text]") {
    MainWindow w;
    Document* d = w.document();
    const size_t layers = d->layers().size();
    makeText(w, QStringLiteral("Hi"));
    CHECK(sourceOf(d).text == U"Hi");
    const int steps = d->undoStack()->count();
    const LayerId id = d->activeLayer();

    // Enter is a newline and Backspace deletes, in the same run
    key(w.canvasView(), Qt::Key_Return, QStringLiteral("\r"));
    type(w.canvasView(), QStringLiteral("yo"));
    key(w.canvasView(), Qt::Key_Backspace, QStringLiteral("\b"));
    CHECK(sourceOf(d).text == U"Hi\ny");
    CHECK(d->undoStack()->count() == steps);
    CHECK(textTool(w)->caret() == 4);
    // the cells are drawn from it: two lines of the block face
    const Layer* l = d->layers().find(id);
    CHECK(l->height() == 2 * (blockFace().height() / 2));
    // an input method's text goes in at the cursor too (a missing
    // character, laid out blank); the view draws the box and cursor
    QInputMethodEvent im;
    im.setCommitString(QStringLiteral("é"));
    QApplication::sendEvent(w.canvasView(), &im);
    CHECK(sourceOf(d).text == U"Hi\nyé");
    CHECK(d->undoStack()->count() == steps);
    CHECK_FALSE(w.canvasView()->grab().isNull());

    // undo takes the whole run back; the layer, made by the click, stays
    d->undoStack()->undo();
    REQUIRE(d->layers().find(id));
    CHECK(d->layers().find(id)->props.text->text.empty());
    CHECK(textTool(w)->caret() == 0);
    d->undoStack()->undo();
    CHECK_FALSE(d->layers().find(id));
    CHECK(d->layers().size() == layers);
}

TEST_CASE("Bake Text makes the text layer a cells layer, one undo step", "[text]") {
    MainWindow w;
    Document* d = w.document();
    QAction* bake = act(w, QStringLiteral("bakeLayer"));
    CHECK_FALSE(bake->isEnabled());  // the background isn't a text layer
    makeText(w, QStringLiteral("Hi"));
    REQUIRE(bake->isEnabled());
    const LayerId id = d->activeLayer();
    const Canvas cells = d->active()->cells;
    const TextSource source = sourceOf(d);
    const int steps = d->undoStack()->count();

    bake->trigger();
    CHECK(d->undoStack()->count() == steps + 1);
    const Layer* l = d->layers().find(id);
    REQUIRE(l);
    CHECK_FALSE(l->props.text);
    CHECK(l->props.kind == LayerKind::Cells);
    CHECK(l->cells == cells);
    CHECK_FALSE(bake->isEnabled());
    CHECK(textTool(w)->editing() == 0);
    // the edit is over: a key goes to keyboard mode, the layer kept baked
    w.canvasView()->setCellCursor({2, 1});
    type(w.canvasView(), QStringLiteral("z"));
    CHECK(textTool(w)->editing() == 0);
    CHECK_FALSE(d->layers().find(id)->props.text);
    CHECK(d->undoStack()->index() == steps + 2);
    CHECK(d->layers().find(id)->cells.at(0, 0).ch == U'z');
    d->undoStack()->undo();

    d->undoStack()->undo();
    l = d->layers().find(id);
    REQUIRE(l->props.text);
    CHECK(*l->props.text == source);
    CHECK(l->cells == cells);
    CHECK(bake->isEnabled());

    // the Layer menu has it
    QMenu* layer = nullptr;
    for (QAction* m : w.menuBar()->actions())
        if (m->text() == QStringLiteral("&Layer"))
            layer = m->menu();
    REQUIRE(layer);
    CHECK(layer->actions().contains(bake));
}

TEST_CASE("an empty text layer the edit made goes with all its steps when the edit ends", "[text]") {
    MainWindow w;
    Document* d = w.document();
    const size_t layers = d->layers().size();
    const LayerId background = d->activeLayer();
    const int steps = d->undoStack()->count();
    use(w, "text");
    click(w.canvasView(), 2, 1);
    CHECK(d->layers().size() == layers);
    SECTION("typed and deleted, then Escape") {
        type(w.canvasView(), QStringLiteral("A"));
        key(w.canvasView(), Qt::Key_Backspace, QStringLiteral("\b"));
        key(w.canvasView(), Qt::Key_Escape);
    }
    SECTION("typed and undone, then Escape") {
        type(w.canvasView(), QStringLiteral("A"));
        d->undoStack()->undo();
        REQUIRE(d->layers().size() == layers + 1);
        key(w.canvasView(), Qt::Key_Escape);
    }
    SECTION("typed and deleted, then another tool") {
        type(w.canvasView(), QStringLiteral("A"));
        key(w.canvasView(), Qt::Key_Backspace, QStringLiteral("\b"));
        use(w, "keyboard");
    }
    SECTION("another layer made active") {
        REQUIRE(d->setActiveLayer(background));
    }
    SECTION("typed and deleted, then another layer made active") {
        type(w.canvasView(), QStringLiteral("A"));
        key(w.canvasView(), Qt::Key_Backspace, QStringLiteral("\b"));
        REQUIRE(d->setActiveLayer(background));
    }
    SECTION("typed and undone, then another layer made active") {
        type(w.canvasView(), QStringLiteral("A"));
        d->undoStack()->undo();
        REQUIRE(d->layers().size() == layers + 1);
        REQUIRE(d->setActiveLayer(background));
    }
    CHECK(textTool(w)->editing() == 0);
    CHECK(d->layers().size() == layers);
    CHECK(d->activeLayer() == background);
    CHECK(d->undoStack()->count() == steps);
    CHECK(d->undoStack()->index() == steps);
    CHECK_FALSE(d->undoStack()->canRedo());
}

TEST_CASE("a save or a new document between a click and the edit's end leaves no empty layer", "[text]") {
    MainWindow w;
    Document* d = w.document();
    const size_t layers = d->layers().size();
    const int steps = d->undoStack()->count();
    use(w, "text");
    SECTION("a save, then Escape") {
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        click(w.canvasView(), 2, 1);
        QString error;
        REQUIRE(d->save(tmp.filePath(QStringLiteral("a.ans")), d->encode(), &error));
        QCoreApplication::processEvents();
        key(w.canvasView(), Qt::Key_Escape);
        CHECK(d->layers().size() == layers);
        CHECK(d->undoStack()->count() == steps);
        CHECK_FALSE(d->isModified());
        CHECK(textTool(w)->editing() == 0);
    }
    SECTION("a save, then typing") {
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        click(w.canvasView(), 2, 1);
        QString error;
        REQUIRE(d->save(tmp.filePath(QStringLiteral("a.ans")), d->encode(), &error));
        QCoreApplication::processEvents();
        type(w.canvasView(), QStringLiteral("A"));
        CHECK(d->layers().size() == layers + 1);
        CHECK(sourceOf(d).text == U"A");
        CHECK(d->active()->props.x == 2);
        CHECK(d->isModified());
    }
    SECTION("a new document") {
        click(w.canvasView(), 2, 1);
        project::Project p = d->project();
        d->replace(std::move(p), QString(), FileForm::ProjectZip);
        const size_t replaced = d->layers().size();
        QCoreApplication::processEvents();
        CHECK(textTool(w)->editing() == 0);
        type(w.canvasView(), QStringLiteral("A"));
        CHECK(d->layers().size() == replaced);
        CHECK(textTool(w)->editing() == 0);
        CHECK_FALSE(d->active()->props.text);
    }
}

TEST_CASE("a command from elsewhere leaves an edit whose layer holds text", "[text]") {
    MainWindow w;
    Document* d = w.document();
    makeText(w, QStringLiteral("A"));
    const LayerId made = d->activeLayer();
    const int steps = d->undoStack()->count();
    act(w, QStringLiteral("newCellsLayer"))->trigger();
    CHECK(d->layers().find(made));
    CHECK(d->layers().find(made)->props.text->text == U"A");
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(textTool(w)->editing() == 0);
}

TEST_CASE("a window deleted with an edit in the Big colours box applies it while the document is alive",
          "[text][big-text][teardown]") {
    auto* w = new MainWindow;
    w->resize(900, 700);
    w->show();
    w->activateWindow();
    QApplication::processEvents();
    Document* d = w->document();
    auto* o = w->toolOptions()->textOptions();
    use(*w, "text");
    o->bigStyleBox()->setCurrentIndex(o->bigStyleBox()->findData(int(BigTextStyle::Block)));
    makeText(*w, QStringLiteral("A"));
    REQUIRE(sourceOf(d).bigStyle == BigTextStyle::Block);
    QLineEdit* box = o->bigColoursBox();
    box->setFocus();
    REQUIRE(QApplication::focusWidget() == box);
    box->selectAll();
    type(box, QStringLiteral("4"));
    REQUIRE(box->text() == QStringLiteral("4"));
    // An event filter sees each focus-out before the box's own handling
    // finishes editing on it.
    struct Probe : QObject {
        bool eventFilter(QObject*, QEvent* e) override {
            if (e->type() == QEvent::FocusOut)
                ++(docGone ? late : early);
            return false;
        }
        bool docGone = false;
        int early = 0;
        int late = 0;
    } probe;
    box->installEventFilter(&probe);
    QObject::connect(d, &QObject::destroyed, &probe, [&] { probe.docGone = true; });
    const LayerId id = d->activeLayer();
    int applied = 0;
    QObject::connect(d->undoStack(), &UndoStack::indexChanged, &probe, [&] {
        const Layer* l = d->layers().find(id);
        if (l && l->props.text && l->props.text->bigColours == std::vector<std::uint8_t>{4})
            ++applied;
    });
    // Before #241 the box lost the focus when ~QWidget hid the window, after
    // doc_ was destroyed, and its editingFinished read the dead document.
    delete w;
    CHECK(probe.late == 0);
    CHECK(probe.early == 1);
    CHECK(applied == 1);
}
