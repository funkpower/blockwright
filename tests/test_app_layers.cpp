// The layer panel and editing the active layer (PLAN §5, Phase 3b): the
// Layers dock and the Layer menu, each change an undo step, the tools
// drawing on the active layer, erase, pixel layers, the alpha lock and
// sample merged.

#include "canvas_view.h"
#include "document.h"
#include "draw_tools.h"
#include "layers_dock.h"
#include "main_window.h"
#include "replay.h"
#include "scratch_settings.h"
#include "system_input.h"
#include "select_tool.h"
#include "tool.h"
#include "tool_options.h"

#include "blockwright/ansi.h"
#include "blockwright/composite.h"
#include "blockwright/halfblock.h"
#include "blockwright/layer.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/steps.h"
#include "blockwright/text.h"
#include "blockwright/text_style.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDockWidget>
#include <QScrollArea>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QStatusBar>
#include <QHeaderView>
#include <QTabletEvent>
#include <QWheelEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include "undo_stack.h"

#include <filesystem>
#include <limits>
#include <string>
#include <type_traits>

using namespace bw;

namespace {

// Opens the active layer's rename editor in a shown, active window (the
// Layers dock's own when it floats) and types `text` over the name, as a
// user would. The editor keeps the focus.
QLineEdit* typeInRenameEditor(MainWindow& w, const QString& text) {
    w.resize(900, 700);
    w.show();
    QWidget* active = w.layersDock()->isFloating() ? static_cast<QWidget*>(w.layersDock()) : &w;
    active->activateWindow();
    QApplication::processEvents();
    REQUIRE(QApplication::activeWindow() == active);
    QTreeWidget* tree = w.layersWidget()->tree();
    QTreeWidgetItem* item = tree->currentItem() ? tree->currentItem() : tree->topLevelItem(0);
    REQUIRE(item);
    tree->editItem(item, LayersDock::NameColumn);
    QApplication::processEvents();
    auto* editor = qobject_cast<QLineEdit*>(QApplication::focusWidget());
    REQUIRE(editor);
    REQUIRE(tree->isAncestorOf(editor));
    editor->selectAll();
    for (QChar ch : text) {
        QKeyEvent press(QEvent::KeyPress, ch.toUpper().unicode(), Qt::NoModifier, QString(ch));
        QApplication::sendEvent(editor, &press);
        QKeyEvent release(QEvent::KeyRelease, ch.toUpper().unicode(), Qt::NoModifier, QString(ch));
        QApplication::sendEvent(editor, &release);
    }
    REQUIRE(editor->text() == text);
    return editor;
}

// A window that closes saves its layout, and the next window opens with
// it. Forgets that layout, from the scratch settings only.
struct ForgetLayout {
    static QString dir() { return QFileInfo(bwtest::scratchSettingsFile()).absolutePath(); }
    ForgetLayout() { REQUIRE(bwtest::settingsInScratch(dir())); }
    ~ForgetLayout() {
        if (!bwtest::settingsInScratch(dir()))
            return;
        bw::appSettings()->remove(QStringLiteral("window/geometry"));
        bw::appSettings()->remove(QStringLiteral("window/state"));
        bw::appSettings()->remove(QStringLiteral("window/nomadnetView"));
    }
};

// Answers the next message box with `button`; `asked` says one came.
void answer(QWidget* context, QMessageBox::StandardButton button, bool* asked) {
    *asked = false;
    QTimer::singleShot(0, context, [=] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        *asked = true;
        box->button(button)->click();
    });
}

QAction* act(MainWindow& w, const QString& name) {
    auto* a = w.findChild<QAction*>(name);
    REQUIRE(a);
    return a;
}

void key(QWidget* w, int k, const QString& text = {}) {
    QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QApplication::sendEvent(w, &release);
}

// Types `ch` at cell (x, y) in keyboard mode.
void typeAt(MainWindow& w, int x, int y, QChar ch) {
    act(w, QStringLiteral("keyboardTool"))->trigger();
    w.canvasView()->setCellCursor({x, y});
    key(w.canvasView(), ch.toUpper().unicode(), QString(ch));
}

QStringList rowNames(const LayersDock* d) {
    QStringList names;
    for (int i = 0; i < d->tree()->topLevelItemCount(); ++i)
        names << d->tree()->topLevelItem(i)->text(LayersDock::NameColumn);
    return names;
}

std::size_t indexOf(Document* doc, LayerId id) { return doc->layers().indexOf(id).value(); }

const Layer& layerById(const Document* doc, LayerId id) {
    const Layer* l = doc->layers().find(id);
    REQUIRE(l);
    return *l;
}

} // namespace

TEST_CASE("adding, deleting and moving layers are undo steps", "[layers]") {
    MainWindow w;
    Document* doc = w.document();
    LayersDock* d = w.layersWidget();
    UndoStack* undo = doc->undoStack();
    const LayerId bg = doc->activeLayer();

    act(w, QStringLiteral("newCellsLayer"))->trigger();
    const LayerId a = doc->activeLayer();
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("New Cells Layer"));
    CHECK(doc->isModified());
    undo->undo();
    CHECK(doc->layers().size() == 1);
    CHECK(doc->activeLayer() == bg);
    CHECK(rowNames(d) == QStringList{QStringLiteral("Background")});
    undo->redo();
    CHECK(doc->activeLayer() == a);
    CHECK(doc->layers().size() == 2);

    // delete: the layer below becomes active; undo puts it back, active
    typeAt(w, 0, 0, QLatin1Char('B'));
    act(w, QStringLiteral("deleteLayer"))->trigger();
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("Delete Layer"));
    CHECK(doc->layers().size() == 1);
    CHECK(doc->activeLayer() == bg);
    CHECK(doc->canvas().at(0, 0) == Cell{});
    undo->undo();
    CHECK(doc->activeLayer() == a);
    CHECK(indexOf(doc, a) == 1);
    CHECK(doc->canvas().at(0, 0).ch == U'B');
    // the last layer can't go
    doc->setActiveLayer(bg);
    CHECK(doc->removeLayer(a));
    CHECK_FALSE(doc->removeLayer(bg));
    CHECK_FALSE(act(w, QStringLiteral("deleteLayer"))->isEnabled());
    undo->undo();

    // raise and lower
    doc->setActiveLayer(bg);
    act(w, QStringLiteral("raiseLayer"))->trigger();
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("Raise Layer"));
    CHECK(indexOf(doc, bg) == 1);
    CHECK(rowNames(d) == QStringList{QStringLiteral("Background"), QStringLiteral("Layer 1")});
    CHECK(doc->canvas().at(0, 0) == Cell{});  // the opaque background now covers the B
    act(w, QStringLiteral("lowerLayer"))->trigger();
    CHECK(undo->text(undo->index() - 1) == QStringLiteral("Lower Layer"));
    CHECK(indexOf(doc, bg) == 0);
    undo->undo();
    CHECK(indexOf(doc, bg) == 1);
    undo->undo();
    CHECK(indexOf(doc, bg) == 0);
    CHECK(doc->canvas().at(0, 0).ch == U'B');
    CHECK_FALSE(doc->moveLayer(bg, 0));  // already there
}

TEST_CASE("a hidden or locked layer takes no edits", "[layers]") {
    MainWindow w;
    Document* doc = w.document();
    act(w, QStringLiteral("newCellsLayer"))->trigger();
    const LayerId top = doc->activeLayer();
    REQUIRE(doc->editable());
    REQUIRE(doc->setLayerVisible(top, false));
    CHECK_FALSE(doc->editable());
    const int steps = doc->undoStack()->count();
    typeAt(w, 0, 0, QLatin1Char('X'));
    CHECK(doc->undoStack()->count() == steps);
    CHECK(doc->layerCanvas().at(0, 0) == transparentCell());
    doc->undoStack()->undo();
    CHECK(doc->editable());

    LayerProperties p = doc->active()->props;
    p.locked = true;
    REQUIRE(doc->setLayerProperties(top, p, QStringLiteral("Lock Layer")));
    CHECK_FALSE(doc->editable());
    typeAt(w, 0, 0, QLatin1Char('X'));
    CHECK(doc->layerCanvas().at(0, 0) == transparentCell());
    CHECK(doc->canvas().at(0, 0) == Cell{});
}

// Codex round 1: a live text layer saved with "A", its source then edited to
// "B" in the project directory. It opens with the cells it saved, and a
// change that leaves the source as it is keeps them, as does the undo of any
// step.
TEST_CASE("an opened text layer keeps its saved cells until its source changes", "[layers][text]") {
    TextSource a;
    a.text = U"A";
    project::Project p;
    p.layers = LayerStack(20, 6);
    const LayerId id = p.layers.add(makeTextLayer(a, "Title", 2, 1));
    const Canvas cachedA = p.layers[0].cells;
    QTemporaryDir tmp;
    const QString dir = tmp.filePath(QStringLiteral("piece"));
    project::writeDirectory(p, dir.toStdString());
    {
        QFile f(dir + QStringLiteral("/layers/%1.json").arg(id));
        REQUIRE(f.open(QIODevice::ReadOnly));
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QJsonObject src = o.value("source").toObject();
        src["text"] = "B";
        o["source"] = src;
        REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(o).toJson());
    }

    MainWindow w;
    QString error;
    REQUIRE(w.openFile(dir, &error));
    Document* doc = w.document();
    const auto shows = [&](const Canvas& cells) {
        CHECK(doc->layers().find(id)->cells == cells);
        CHECK(doc->canvas() == composite(doc->layers(), {doc->project().ice, Cell{}}));
        bool inked = false;
        for (int y = 0; y < cells.height(); ++y)
            for (int x = 0; x < cells.width(); ++x)
                if (!cells.at(x, y).transparent) {
                    CHECK(doc->canvas().at(2 + x, 1 + y) == cells.at(x, y));
                    inked = true;
                }
        CHECK(inked);
    };
    const Layer opened = *doc->layers().find(id);
    REQUIRE(opened.props.text);
    CHECK(opened.props.text->text == U"B");
    shows(cachedA);

    // a rename, and its undo and redo, keep the saved cells
    REQUIRE(doc->renameLayer(id, QStringLiteral("Renamed")));
    shows(cachedA);
    doc->undoStack()->undo();
    CHECK(*doc->layers().find(id) == opened);
    shows(cachedA);
    doc->undoStack()->redo();
    shows(cachedA);
    doc->undoStack()->undo();

    // a new source redraws, in the same box; its undo puts the saved cells back
    TextSource c = *opened.props.text;
    c.text = U"C";
    LayerProperties next = opened.props;
    next.text = c;
    REQUIRE(doc->setLayerProperties(id, next, QStringLiteral("Text")));
    const Canvas drawnC = renderText(c, blockFace()).cells;
    REQUIRE(drawnC.width() == cachedA.width());
    REQUIRE(drawnC.height() == cachedA.height());
    REQUIRE(drawnC != cachedA);
    shows(drawnC);
    doc->undoStack()->undo();
    CHECK(*doc->layers().find(id) == opened);
    shows(cachedA);

    // a source too large to draw is refused before it is drawn
    TextSource big = c;
    big.text = std::u32string(2048, U'W') + std::u32string(2048, U'\n');
    big.face.name = "vga";
    big.letterSpacing = 64;
    next.text = big;
    CHECK_FALSE(doc->setLayerProperties(id, next, QStringLiteral("Text")));

    // and saved, the file has the cells it opened with
    REQUIRE(doc->saveProject(dir, FileForm::ProjectDirectory, &error));
    const project::Project back = project::read(dir.toStdString());
    CHECK(back.layers.find(id)->cells == cachedA);
}

TEST_CASE("saving writes the visible composite", "[layers]") {
    MainWindow w;
    Document* doc = w.document();
    // lower case: the SAUCE record has capitals of its own
    typeAt(w, 0, 0, QLatin1Char('q'));
    act(w, QStringLiteral("newCellsLayer"))->trigger();
    typeAt(w, 0, 0, QLatin1Char('z'));
    std::string bytes = doc->encode().bytes;
    CHECK(bytes.find('z') != std::string::npos);
    CHECK(bytes.find('q') == std::string::npos);
    doc->setLayerVisible(doc->activeLayer(), false);
    bytes = doc->encode().bytes;
    CHECK(bytes.find('q') != std::string::npos);
    CHECK(bytes.find('z') == std::string::npos);
}

TEST_CASE("the alpha lock keeps every edit off the layer's transparency", "[layers][selection]") {
    MainWindow w;
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    typeAt(w, 0, 0, QLatin1Char('A'));
    typeAt(w, 3, 0, QLatin1Char('Z'));
    act(w, QStringLiteral("newCellsLayer"))->trigger();
    const LayerId upper = doc->activeLayer();
    typeAt(w, 0, 0, QLatin1Char('B'));
    typeAt(w, 1, 0, QLatin1Char('C'));
    REQUIRE(doc->setLayerAlphaLocked(upper, true));
    const int steps = doc->undoStack()->count();

    // clearing a selection leaves the opaque B
    act(w, QStringLiteral("selectTool"))->trigger();
    w.selectTool()->select({0, 0, 1, 1});
    w.selectTool()->clear();
    CHECK_FALSE(doc->active()->cells.at(0, 0).transparent);
    CHECK(doc->canvas().at(0, 0).ch == U'B');
    w.selectTool()->deselect();

    // Delete and Backspace in keyboard mode leave the opaque C
    act(w, QStringLiteral("keyboardTool"))->trigger();
    v->setCellCursor({1, 0});
    key(v, Qt::Key_Delete);
    v->setCellCursor({2, 0});
    key(v, Qt::Key_Backspace);
    CHECK(doc->canvas().at(1, 0).ch == U'C');

    // typing onto a clear cell writes nothing; over an opaque one it types
    typeAt(w, 3, 0, QLatin1Char('Q'));
    CHECK(layerById(doc, upper).cells.at(3, 0) == transparentCell());
    CHECK(doc->canvas().at(3, 0).ch == U'Z');
    typeAt(w, 1, 0, QLatin1Char('D'));
    CHECK(doc->canvas().at(1, 0).ch == U'D');
    CHECK(doc->undoStack()->count() == steps + 1);

    // a paste lands on the opaque cells and not on the clear ones
    act(w, QStringLiteral("selectTool"))->trigger();
    w.selectTool()->select({0, 0, 2, 1});  // B D
    w.selectTool()->copy();
    w.selectTool()->deselect();
    v->setCellCursor({1, 0});
    w.selectTool()->paste();
    w.selectTool()->stamp();
    CHECK(doc->canvas().at(1, 0).ch == U'B');
    CHECK(layerById(doc, upper).cells.at(2, 0) == transparentCell());

    // unlocked, the same clear goes through
    REQUIRE(doc->setLayerAlphaLocked(upper, false));
    w.selectTool()->select({0, 0, 1, 1});
    w.selectTool()->clear();
    CHECK(layerById(doc, upper).cells.at(0, 0) == transparentCell());
    CHECK(doc->canvas().at(0, 0).ch == U'A');

    // on a locked bottom layer an erase leaves a blank, which stays opaque
    w.selectTool()->deselect();
    REQUIRE(doc->setActiveLayer(doc->layers()[0].props.id));
    REQUIRE(doc->setLayerAlphaLocked(doc->activeLayer(), true));
    act(w, QStringLiteral("keyboardTool"))->trigger();
    v->setCellCursor({3, 0});
    key(v, Qt::Key_Delete);
    CHECK(doc->layers()[0].cells.at(3, 0) == Cell{});
}

TEST_CASE("New and closing with the Layers dock's rename editor open ask about the rename", "[layers][teardown]") {
    const ForgetLayout forget;
    MainWindow w;
    Document* doc = w.document();
    const LayerId id = doc->activeLayer();
    const std::string before = doc->layers().find(id)->props.name;
    bool asked = false;
    typeInRenameEditor(w, QStringLiteral("xx"));
    REQUIRE_FALSE(doc->isModified());
    answer(&w, QMessageBox::Cancel, &asked);
    w.newFile();
    CHECK(asked);
    CHECK(doc->layers().find(id)->props.name == "xx");
    CHECK(doc->isModified());
    doc->undoStack()->undo();
    REQUIRE_FALSE(doc->isModified());
    typeInRenameEditor(w, QStringLiteral("zz"));
    REQUIRE_FALSE(doc->isModified());
    // The rename is committed before the unsaved-changes check, so the
    // check sees it: Cancel keeps the window and the renamed layer.
    answer(&w, QMessageBox::Cancel, &asked);
    CHECK_FALSE(w.close());
    CHECK(asked);
    CHECK(doc->layers().find(id)->props.name == "zz");
    CHECK(doc->isModified());
    // With Discard too, the rename lands before the check and nothing lands
    // after it.
    doc->undoStack()->undo();
    CHECK(doc->layers().find(id)->props.name == before);
    CHECK_FALSE(doc->isModified());
    typeInRenameEditor(w, QStringLiteral("yy"));
    answer(&w, QMessageBox::Discard, &asked);
    CHECK(w.close());
    CHECK(asked);
    const int steps = doc->undoStack()->count();
    QApplication::processEvents();
    CHECK(doc->undoStack()->count() == steps);
    doc->undoStack()->setClean();
}

TEST_CASE("a layer's lock and mode survive a save and reopen", "[layers][dock]") {
    QTemporaryDir tmp;
    const QString dir = tmp.filePath(QStringLiteral("piece"));
    LayerId id = 0;
    {
        MainWindow w;
        Document* doc = w.document();
        id = doc->addLayer(LayerKind::Cells);
        REQUIRE(doc->setLayerLocked(id, true));
        REQUIRE(doc->setLayerMode(id, LayerMode::CharsOnly));
        QString error;
        REQUIRE(doc->saveProject(dir, FileForm::ProjectDirectory, &error));
    }
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(dir, &error));
    const Layer* l = w.document()->layers().find(id);
    REQUIRE(l);
    CHECK(l->props.locked);
    CHECK(l->props.mode == LayerMode::CharsOnly);
    const QTreeWidgetItem* row = nullptr;
    for (int i = 0; i < w.layersWidget()->tree()->topLevelItemCount(); ++i)
        if (LayersDock::layerOf(w.layersWidget()->tree()->topLevelItem(i)) == id)
            row = w.layersWidget()->tree()->topLevelItem(i);
    REQUIRE(row);
    CHECK(row->checkState(LayersDock::LockColumn) == Qt::Checked);
}
