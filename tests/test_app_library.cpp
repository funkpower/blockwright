// The Library dock (PLAN §12) in the main window: thumbnails, categories and
// search; placing a stamp by double-click or drop as a floating selection in
// transparent paste mode; and Selection > Save to Library.... main() is in
// test_app.cpp, which points the libraries at empty scratch directories.

#include "fs_quirks.h"
#include "message_box.h"
#include "system_input.h"
#include "util.h"

#include "canvas_view.h"
#include "document.h"
#include "library_dock.h"
#include "main_window.h"
#include "select_tool.h"
#include "tool.h"

#include "blockwright/frame.h"
#include "blockwright/halfblock.h"
#include "blockwright/layer.h"
#include "blockwright/library.h"
#include "blockwright/prefab.h"
#include "blockwright/project.h"
#include "blockwright/render.h"
#include "blockwright/stamp_slice.h"
#include "blockwright/text.h"
#include "blockwright/text_style.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QScrollArea>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSpinBox>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPointingDevice>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTabletEvent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include "undo_stack.h"
#include <QUrl>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <fstream>
#include <map>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace bw;
namespace fs = std::filesystem;

namespace {

fs::path fspath(const QString& s) { return fs::path(QFile::encodeName(s).toStdString()); }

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

// Types `text` from (x, y) in keyboard mode.
void write(MainWindow& w, int x, int y, const QString& text) {
    w.tools()->setActive(QStringLiteral("keyboard"));
    w.canvasView()->setCellCursor({x, y});
    for (const QChar c : text)
        press(w.canvasView(), c.toUpper().unicode(), QString(c));
}

QChar at(MainWindow& w, int x, int y) { return QChar(char16_t(w.document()->canvas().at(x, y).ch.codePoint().value())); }

// A window whose libraries are the test data's (bundled) and a scratch
// directory (user).
struct Fixture {
    QTemporaryDir user;
    MainWindow w;
    LibraryDock* dock;
    Fixture() : dock(w.libraryWidget()) {
        REQUIRE(user.isValid());
        dock->setDirectories(bwtest::dataDir() / "library", fspath(user.path()));
    }
};

QListWidgetItem* item(LibraryDock* dock, const QString& name) {
    for (int i = 0; i < dock->grid()->count(); ++i)
        if (dock->grid()->item(i)->text() == name)
            return dock->grid()->item(i);
    FAIL("no stamp named " << name.toStdString() << " in the grid");
    return nullptr;
}

// Drags `mime` over the canvas and drops it on `cell`; whether the view
// accepted the drop.
bool drop(CanvasView* v, const QMimeData* mime, QPoint cell) {
    // Qt 6.12 takes the position as a QPointF and deprecates the QPoint one.
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF pos = v->toWidget(v->cellRect(cell)).center();
#else
    const QPoint pos = v->toWidget(v->cellRect(cell)).center();
#endif
    QDragEnterEvent enter(pos, Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(v, &enter);
    if (!enter.isAccepted())
        return false;
    QDragMoveEvent move(pos, Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(v, &move);
    // Offered as a move too: the stamp is still only copied, so the grid
    // keeps its item.
    QDropEvent d(QPointF(pos), Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(v, &d);
    return d.isAccepted() && d.dropAction() == Qt::CopyAction;
}

} // namespace

// PLAN §13 Phase 2c's done-when: the next window finds the stamp where the
// first saved it, as a restart does, and places it with its blank cell
// transparent.
TEST_CASE("a stamp saved to the Library survives closing the window and places with its blank cells transparent") {
    // The user library both windows read at start, as a run's would be.
    QTemporaryDir user;
    REQUIRE(user.isValid());
    const QByteArray env = qgetenv("BLOCKWRIGHT_USER_LIBRARY");
    REQUIRE(!env.isEmpty());  // test_app.cpp's main points it at scratch
    qputenv("BLOCKWRIGHT_USER_LIBRARY", QFile::encodeName(user.path()));
    struct Restore {
        QByteArray env;
        ~Restore() { qputenv("BLOCKWRIGHT_USER_LIBRARY", env); }
    } restore{env};

    {
        MainWindow w;
        w.show();
        REQUIRE(w.libraryWidget()->userDir() == fspath(user.path()));
        // A 3x1 part with a blank cell in the middle, saved by Selection >
        // Save to Library.
        write(w, 0, 0, QStringLiteral("x x"));
        w.tools()->setActive(w.selectTool());
        w.selectTool()->select({0, 0, 3, 1});
        bool ran = false;
        QTimer::singleShot(0, &w, [&] {
            auto* d = qobject_cast<StampDialog*>(QApplication::activeModalWidget());
            REQUIRE(d);
            ran = true;
            d->nameEdit()->setText(QStringLiteral("Two Dots"));
            d->categoryBox()->setCurrentText(QStringLiteral("test"));
            QPushButton* ok = d->buttons()->button(QDialogButtonBox::Ok);
            REQUIRE(ok->isEnabled());
            ok->click();
        });
        act(w, "saveToLibrary")->trigger();
        REQUIRE(ran);
        REQUIRE(w.libraryWidget()->shownNames().contains(QStringLiteral("Two Dots")));
        w.document()->undoStack()->setClean();
        REQUIRE(w.close());
    }

    MainWindow w;
    LibraryDock* dock = w.libraryWidget();
    CHECK(dock->userDir() == fspath(user.path()));
    REQUIRE(dock->shownNames().contains(QStringLiteral("Two Dots")));
    CHECK(dock->categories().contains(QStringLiteral("test")));
    CanvasView* v = w.canvasView();
    UndoStack* undo = w.document()->undoStack();
    CHECK(at(w, 0, 0) == QLatin1Char(' '));  // a new window, a blank canvas
    write(w, 9, 5, QStringLiteral("ooooo"));
    const int edits = undo->count();

    v->setCellCursor({10, 5});
    emit dock->grid()->itemActivated(item(dock, QStringLiteral("Two Dots")));
    SelectTool* s = w.selectTool();
    REQUIRE(s->floating());
    CHECK(s->floatingBlock().width == 3);
    CHECK(s->effectivePasteMode() == PasteMode::Transparent);
    press(v, Qt::Key_Return);
    CHECK_FALSE(s->floating());
    CHECK(undo->count() == edits + 1);
    CHECK(at(w, 9, 5) == QLatin1Char('o'));
    CHECK(at(w, 10, 5) == QLatin1Char('x'));
    CHECK(at(w, 11, 5) == QLatin1Char('o'));  // the blank cell left it
    CHECK(at(w, 12, 5) == QLatin1Char('x'));
    CHECK(at(w, 13, 5) == QLatin1Char('o'));
    undo->undo();
    CHECK(at(w, 10, 5) == QLatin1Char('o'));
    CHECK(at(w, 12, 5) == QLatin1Char('o'));
}

// #433: a stamp whose only glyphs a Pixels layer can't hold are ▌ ▐ floats
// there, as a quarter turn of the float makes them ▀ ▄; it lands only once
// none is left. ▌ ▐ in red on blue, so a turn shows in the colours.
// As text, so a failed check shows it.
std::string str(const QString& s) { return s.toStdString(); }

CellBlock sides() {
    CellBlock block(3, 1);
    block.at(0, 0).ch = U'▌';
    block.at(1, 0).ch = U'█';
    block.at(2, 0).ch = U'▐';
    for (Cell& c : block.cells) {
        c.fg = Color::indexed(Red);
        c.bg = Color::indexed(Blue);
    }
    return block;
}

fs::path writeSides(Fixture& f, const CellBlock& block = sides()) {
    const fs::path path = fspath(QDir(f.user.path()).filePath(QStringLiteral("sides.ans")));
    library::writeStamp(path, library::encodeStamp("Sides", "test", {}, block, false, std::nullopt));
    f.dock->rescan();
    return path;
}

QString refused(const fs::path& path, const QString& glyphs, bool turnable = true) {
    QStringList quoted;
    for (const char32_t cp : glyphs.toUcs4())
        quoted << QStringLiteral("\u201c%1\u201d").arg(QString::fromUcs4(&cp, 1));
    return QStringLiteral("Could not place %1: a Pixels layer holds no %2; %3")
        .arg(QString::fromStdString(path.string()), quoted.join(QStringLiteral(", ")),
             turnable ? QStringLiteral("rotate it (Selection > Rotate) or press Esc to drop it")
                      : QStringLiteral("press Esc to drop it"));
}

// A left click on `cell`: a press and a release there.
void click(CanvasView* v, QPoint cell) {
    const QPointF at = v->toWidget(v->cellRect(cell)).center();
    for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, at, v->mapToGlobal(at), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::MouseButtons(Qt::LeftButton) : Qt::NoButton,
                      Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    }
}

TEST_CASE("every way a float that can't land would land refuses it, or drops it (#433)", "[library][layers]") {
    Fixture f;
    Document* doc = f.w.document();
    SelectTool* s = f.w.selectTool();
    CanvasView* v = f.w.canvasView();
    const LayerId background = doc->activeLayer();
    const fs::path path = writeSides(f);
    REQUIRE(doc->addLayer(LayerKind::Pixels));
    QString error;
    REQUIRE(f.w.placeStamp(path, {4, 4}, &error));
    REQUIRE(s->floating());
    const Canvas canvas = doc->canvas();
    const LayerStack layers = doc->layers();
    const int steps = doc->undoStack()->count();
    const QString why = QStringLiteral("a Pixels layer holds no “▌”, “▐”");
    const QString cantLand = QStringLiteral("the floating selection can't land: ") + why;
    const auto kept = [&] {
        CHECK(s->floating());
        CHECK(s->floatingPos() == QPoint(4, 4));
        CHECK(str(s->unlanded()) == str(why));
        CHECK(doc->canvas() == canvas);
        CHECK(doc->layers().layers() == layers.layers());
        CHECK(doc->undoStack()->count() == steps);
    };
    const auto dropped = [&] {
        CHECK_FALSE(s->floating());
        CHECK(doc->canvas() == canvas);
    };

    SECTION("a click on it") {
        click(v, {5, 4});
        CHECK(str(f.w.statusBar()->currentMessage()) == str(refused(path, QStringLiteral("▌▐"))));
        kept();
    }
    SECTION("a click outside it keeps the selection too") {
        click(v, {20, 10});
        kept();
        CHECK(v->selection() == Selection({4, 4, 3, 1}));
    }
    SECTION("Select All and Deselect") {
        act(f.w, "selectAll")->trigger();
        kept();
        act(f.w, "deselect")->trigger();
        kept();
        CHECK(v->selection() == Selection({4, 4, 3, 1}));
    }
    SECTION("another tool: the switch is refused") {
        f.w.tools()->setActive(QStringLiteral("text"));
        CHECK(f.w.tools()->active() == s);
        CHECK(v->tool() == s);
        CHECK(act(f.w, "selectTool")->isChecked());
        kept();
    }
    SECTION("typing") {
        f.w.tools()->setActive(s);
        press(v, Qt::Key_A, QStringLiteral("a"));
        press(v, Qt::Key_Backspace, QStringLiteral("\b"));
        press(v, Qt::Key_F1);
        kept();
        // Delete is the select tool's, and drops a float, as before
        press(v, Qt::Key_Delete);
        dropped();
        CHECK(doc->undoStack()->count() == steps);
    }
    SECTION("another stamp, or a paste, over it") {
        CHECK_FALSE(f.w.placeStamp(path, {10, 5}, &error));
        CHECK(str(error) == str(cantLand));
        kept();
        CHECK(s->floatingBlock().width == 3);
        s->copy();
        s->paste();
        kept();
    }
    SECTION("saving, a snapshot, a canvas size, an IRC export") {
        const QString file = QDir(f.user.path()).filePath(QStringLiteral("out.ans"));
        CHECK_FALSE(f.w.saveFile(file, &error));
        CHECK(str(error) == str(cantLand));
        CHECK_FALSE(QFile::exists(file));
        error.clear();
        CHECK(f.w.snapshot(&error) == 0);
        CHECK(str(error) == str(cantLand));
        error.clear();
        CHECK_FALSE(f.w.resizeCanvas({100, 30}, Anchor::TopLeft, &error));
        CHECK(str(error) == str(cantLand));
        CHECK(doc->canvas().width() == 80);
        error.clear();
        const QString txt = QDir(f.user.path()).filePath(QStringLiteral("out.txt"));
        CHECK_FALSE(f.w.exportIrcText(txt, &error));
        CHECK(str(error) == str(cantLand));
        CHECK_FALSE(QFile::exists(txt));
        kept();
    }
    SECTION("another active layer drops it, and says so") {
        REQUIRE(doc->setActiveLayer(background));
        CHECK(str(f.w.statusBar()->currentMessage()) ==
              str(QStringLiteral("Dropped the floating selection, which can't land: ") + why));
        dropped();
        CHECK(doc->undoStack()->count() == steps);
    }
    SECTION("undo drops it, and undoes the step before") {
        doc->undoStack()->undo();
        CHECK_FALSE(s->floating());
        CHECK(doc->canvas() == canvas);
    }
    SECTION("Esc drops it") {
        press(v, Qt::Key_Escape);
        dropped();
        CHECK(doc->undoStack()->count() == steps);
    }
}

TEST_CASE("closing with a float that can't land asks first, though nothing else changed (#433)",
          "[library][layers]") {
    Fixture f;
    Document* doc = f.w.document();
    const fs::path path = writeSides(f);
    REQUIRE(doc->addLayer(LayerKind::Pixels));
    doc->undoStack()->setClean();
    QString error;
    REQUIRE(f.w.placeStamp(path, {4, 4}, &error));
    REQUIRE_FALSE(doc->isModified());
    QString text;
    QTimer::singleShot(0, &f.w, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            text = boxText(box);
            box->button(QMessageBox::Cancel)->click();
        }
    });
    f.w.show();
    CHECK_FALSE(f.w.close());
    INFO(str(text));
    CHECK(text.startsWith(QStringLiteral("The floating selection can't land (a Pixels layer holds no “▌”, “▐”): discarding "
                                         "drops it.")));
    CHECK(f.w.selectTool()->floating());
}

namespace {

// A window as Fixture's whose trash is a scratch folder
// (library::testing::moveToTrash), never the system's: each path trashed
// is moved into it and listed in `trashed`. With `trashRefuses` the trash
// refuses, as where there is none.
struct CollectionFixture : Fixture {
    QTemporaryDir trash;
    bool trashRefuses = false;
    std::vector<fs::path> trashed;
    CollectionFixture() {
        REQUIRE(trash.isValid());
        library::testing::moveToTrash = [this](const fs::path& p) {
            if (trashRefuses)
                return false;
            std::error_code ec;
            fs::rename(p, fspath(trash.path()) / std::to_string(trashed.size()), ec);
            if (ec)
                return false;
            trashed.push_back(p);
            return true;
        };
    }
    ~CollectionFixture() { library::testing::moveToTrash = nullptr; }
    CollectionFixture(const CollectionFixture&) = delete;
    CollectionFixture& operator=(const CollectionFixture&) = delete;
    fs::path userPath() const { return fspath(user.path()); }
    bool trashEmpty() const { return fs::is_empty(fspath(trash.path())); }
};

// Answers the next QMessageBox with `button`, keeping its text and default.
struct Box {
    bool ran = false;
    QString text;
    QMessageBox::StandardButton defaultButton = QMessageBox::NoButton;
};
void answerBox(MainWindow& w, QMessageBox::StandardButton button, Box* seen) {
    *seen = {};
    QTimer::singleShot(0, &w, [button, seen] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        seen->ran = true;
        seen->text = bw::boxText(box);
        seen->defaultButton = box->standardButton(box->defaultButton());
        box->button(button)->click();
    });
}

// Runs `trigger`, answering each QMessageBox that opens meanwhile, in
// turn, with the next of `buttons`, and keeping each one's text and
// default in *seen. Answers left over when `trigger` returns (fewer boxes
// opened) are dropped with the timer, so they can't answer a later box.
void answerBoxes(MainWindow& w, std::vector<QMessageBox::StandardButton> buttons, std::vector<Box>* seen,
                 const std::function<void()>& trigger) {
    seen->clear();
    // stopped and deleted however `trigger` ends (deleteLater alone waits
    // for an event loop to return to)
    const std::unique_ptr<QTimer> timer(new QTimer(&w));
    timer->setInterval(5);
    std::size_t answered = 0;
    QObject::connect(timer.get(), &QTimer::timeout, timer.get(), [&buttons, seen, &answered] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || !box->isVisible() || answered >= buttons.size())
            return;
        Box b;
        b.ran = true;
        b.text = bw::boxText(box);
        b.defaultButton = box->standardButton(box->defaultButton());
        seen->push_back(b);
        box->button(buttons[answered++])->click();
    });
    timer->start();
    trigger();
}

// Runs `trigger` where no dialog should open: any that does is cancelled,
// and noted.
bool opensNoDialog(MainWindow& w, const std::function<void()>& trigger) {
    bool opened = false;
    QTimer::singleShot(0, &w, [&opened] {
        if (QWidget* m = QApplication::activeModalWidget()) {
            opened = true;
            if (auto* d = qobject_cast<QDialog*>(m))
                d->reject();
        }
    });
    trigger();
    QCoreApplication::processEvents();
    return !opened;
}

void pickCategory(LibraryDock* dock, const QString& name) {
    const auto found = dock->categoryList()->findItems(name, Qt::MatchExactly);
    REQUIRE(found.size() == 1);
    dock->categoryList()->setCurrentItem(found.first());
}

void pickStamp(LibraryDock* dock, const QString& name) { dock->grid()->setCurrentItem(item(dock, name)); }

QStringList listed(LibraryDock* dock) {
    QStringList out;
    for (int i = 0; i < dock->categoryList()->count(); ++i)
        out << dock->categoryList()->item(i)->text();
    return out;
}

QString status(MainWindow& w) { return w.statusBar()->currentMessage(); }

// A collection made through the dock, without asking.
void makeCollection(LibraryDock* dock, const QString& name) {
    QString error;
    REQUIRE(dock->createCollection(name, &error));
}

// Saves "ab" from the canvas as `name` in `category` through Selection >
// Save to Library.
void saveStamp(MainWindow& w, const QString& name, const QString& category, const QString& tags = {},
               QStringList* offered = nullptr) {
    write(w, 0, 0, QStringLiteral("ab"));
    w.tools()->setActive(w.selectTool());
    w.selectTool()->select({0, 0, 2, 1});
    bool ran = false;
    QTimer::singleShot(0, &w, [&] {
        auto* d = qobject_cast<StampDialog*>(QApplication::activeModalWidget());
        REQUIRE(d);
        ran = true;
        if (offered)
            for (int i = 0; i < d->categoryBox()->count(); ++i)
                *offered << d->categoryBox()->itemText(i);
        d->nameEdit()->setText(name);
        d->categoryBox()->setCurrentText(category);
        d->tagsEdit()->setText(tags);
        d->buttons()->button(QDialogButtonBox::Ok)->click();
    });
    act(w, "saveToLibrary")->trigger();
    REQUIRE(ran);
}

} // namespace

TEST_CASE("Delete Collection asks, naming the stamp count, and leaves a bundled category", "[library][collections]") {
    CollectionFixture f;
    // a collection named like the bundled category "sky", holding a copy of
    // the bundled star and a stamp of its own
    makeCollection(f.dock, QStringLiteral("sky"));
    const fs::path star = bwtest::dataDir() / "library" / "sky" / "small-star.ans";
    QString error;
    REQUIRE(f.dock->addToCollection(star, QStringLiteral("sky"), &error));
    saveStamp(f.w, QStringLiteral("Cloud"), QStringLiteral("sky"));
    REQUIRE(f.dock->findCollection(QStringLiteral("sky"))->stamps == 2);
    const auto starBytes = [&] {
        QFile file(QString::fromStdString(star.string()));
        REQUIRE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };
    const QByteArray before = starBytes();

    pickCategory(f.dock, QStringLiteral("sky"));
    f.dock->searchEdit()->setText(QStringLiteral("s"));
    Box box;
    answerBox(f.w, QMessageBox::No, &box);
    act(f.w, "deleteLibraryCollection")->trigger();
    REQUIRE(box.ran);
    CHECK(box.defaultButton == QMessageBox::No);
    CHECK(box.text.contains(QStringLiteral("Delete the collection \"sky\" and the 2 stamps in it?")));
    CHECK(box.text.contains(QStringLiteral("They go to the trash.")));
    CHECK(box.text.contains(QStringLiteral("The bundled stamps in \"sky\" stay.")));
    CHECK(fs::is_directory(f.userPath() / "sky"));
    CHECK(f.dock->collections().size() == 1);

    answerBox(f.w, QMessageBox::Yes, &box);
    act(f.w, "deleteLibraryCollection")->trigger();
    REQUIRE(box.ran);
    CHECK_FALSE(fs::exists(f.userPath() / "sky"));
    CHECK(f.trashed == std::vector<fs::path>{f.userPath() / "sky"});
    CHECK(f.dock->collections().empty());
    CHECK(status(f.w) == QStringLiteral("Moved the collection \"sky\" and its 2 stamps to the trash"));
    // the bundled category stays, picked, with the search, its stamp untouched
    CHECK(listed(f.dock) == QStringList{QStringLiteral("All"), QStringLiteral("figures"), QStringLiteral("sky")});
    CHECK(f.dock->pickedCategory() == QStringLiteral("sky"));
    CHECK(f.dock->searchEdit()->text() == QStringLiteral("s"));
    CHECK(f.dock->shownNames() == QStringList{QStringLiteral("Small star")});
    CHECK(starBytes() == before);

    // a bundled category, and All, are refused with a reason and no dialog
    CHECK(opensNoDialog(f.w, [&] { act(f.w, "deleteLibraryCollection")->trigger(); }));
    CHECK(status(f.w) == QStringLiteral("\"sky\" is a bundled category, not one of your collections; nothing deleted"));
    pickCategory(f.dock, QStringLiteral("All"));
    CHECK(opensNoDialog(f.w, [&] { act(f.w, "renameLibraryCollection")->trigger(); }));
    CHECK(status(f.w) == QStringLiteral("Pick one of your collections in the category list first; nothing renamed"));
    CHECK(starBytes() == before);
}

TEST_CASE("Remove Stamp asks, default No, from the action and the Delete key", "[library][collections]") {
    CollectionFixture f;
    makeCollection(f.dock, QStringLiteral("Rocks"));
    saveStamp(f.w, QStringLiteral("Pebble"), QStringLiteral("Rocks"));
    saveStamp(f.w, QStringLiteral("Loose"), QStringLiteral("odds"));
    const fs::path pebble = f.userPath() / "rocks" / "pebble.ans";
    pickCategory(f.dock, QStringLiteral("Rocks"));
    pickStamp(f.dock, QStringLiteral("Pebble"));

    Box box;
    answerBox(f.w, QMessageBox::No, &box);
    act(f.w, "removeLibraryStamp")->trigger();
    REQUIRE(box.ran);
    CHECK(box.defaultButton == QMessageBox::No);
    CHECK(box.text.startsWith(QStringLiteral("Remove the stamp Pebble (")));
    CHECK(box.text.contains(QStringLiteral("It goes to the trash.")));
    CHECK(fs::exists(pebble));

    pickStamp(f.dock, QStringLiteral("Pebble"));
    answerBox(f.w, QMessageBox::Yes, &box);
    press(f.dock->grid(), Qt::Key_Delete);
    REQUIRE(box.ran);
    CHECK_FALSE(fs::exists(pebble));
    CHECK_FALSE(fs::exists(f.userPath() / "rocks" / "pebble.json"));
    // the sidecar goes first (removeStamp puts it back if the art can't follow)
    CHECK(f.trashed == std::vector<fs::path>{f.userPath() / "rocks" / "pebble.json", pebble});
    CHECK(status(f.w).startsWith(QStringLiteral("Moved ")));
    CHECK(status(f.w).endsWith(QStringLiteral(" to the trash")));
    // the collection stays, empty, and picked
    CHECK(f.dock->findCollection(QStringLiteral("Rocks"))->stamps == 0);
    CHECK(f.dock->pickedCategory() == QStringLiteral("Rocks"));
    CHECK(f.dock->shownNames().isEmpty());

    // a user stamp outside any collection can go too
    pickCategory(f.dock, QStringLiteral("odds"));
    pickStamp(f.dock, QStringLiteral("Loose"));
    answerBox(f.w, QMessageBox::Yes, &box);
    act(f.w, "removeLibraryStamp")->trigger();
    REQUIRE(box.ran);
    CHECK_FALSE(fs::exists(f.userPath() / "loose.ans"));
    CHECK_FALSE(listed(f.dock).contains(QStringLiteral("odds")));
}

TEST_CASE("Delete Collection where the trash refuses asks again before deleting for good", "[library][collections]") {
    CollectionFixture f;
    makeCollection(f.dock, QStringLiteral("Rocks"));
    saveStamp(f.w, QStringLiteral("Pebble"), QStringLiteral("Rocks"));
    f.trashRefuses = true;
    pickCategory(f.dock, QStringLiteral("Rocks"));

    // No to the second question: nothing goes
    std::vector<Box> boxes;
    answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::No}, &boxes, [&] { act(f.w, "deleteLibraryCollection")->trigger(); });
    REQUIRE(boxes.size() == 2);
    CHECK(boxes[1].defaultButton == QMessageBox::No);
    CHECK(boxes[1].text.contains(QStringLiteral("The trash can't take the collection \"Rocks\" (")));
    CHECK(boxes[1].text.contains(
        QStringLiteral("Delete the collection \"Rocks\" and the 1 stamp in it permanently? This can't be undone.")));
    CHECK(fs::exists(f.userPath() / "rocks" / "pebble.ans"));
    CHECK(fs::exists(f.userPath() / "rocks" / library::kCollectionMarker));
    CHECK(f.dock->collections().size() == 1);
    CHECK(status(f.w) == QStringLiteral("Collection not deleted: the trash refused it, and nothing was removed"));

    // No to the first: the second never opens
    answerBoxes(f.w, {QMessageBox::No}, &boxes, [&] { act(f.w, "deleteLibraryCollection")->trigger(); });
    CHECK(boxes.size() == 1);
    CHECK(fs::exists(f.userPath() / "rocks"));

    // Yes to both: deleted for good, never trashed
    answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::Yes}, &boxes, [&] { act(f.w, "deleteLibraryCollection")->trigger(); });
    REQUIRE(boxes.size() == 2);
    CHECK_FALSE(fs::exists(f.userPath() / "rocks"));
    CHECK(f.dock->collections().empty());
    CHECK(f.trashed.empty());
    CHECK(f.trashEmpty());
    CHECK(status(f.w) == QStringLiteral("Deleted the collection \"Rocks\" and its 1 stamp"));
}

TEST_CASE("Save to Library replaces the stamp holding the title in a collection, one renamed in place included",
          "[library][collections]") {
    CollectionFixture f;
    makeCollection(f.dock, QStringLiteral("Rocks"));
    saveStamp(f.w, QStringLiteral("Pebble"), QStringLiteral("Rocks"));
    const fs::path pebble = f.userPath() / "rocks" / "pebble.ans";
    // renamed in place: pebble.ans now holds "Rock"
    QString error;
    REQUIRE(f.dock->editStamp(pebble, QStringLiteral("Rock"), QStringLiteral("Rocks"), {}, &error));
    REQUIRE(f.dock->find(pebble));
    REQUIRE(f.dock->find(pebble)->name == "Rock");

    bool exists = false;
    CHECK(fspath(f.w.libraryPathFor(QStringLiteral("Rock"), &exists, nullptr, QStringLiteral("Rocks"))) == pebble);
    CHECK(exists);
    // "Pebble" is free again: it would go to a new file, not over "Rock"
    CHECK(fspath(f.w.libraryPathFor(QStringLiteral("Pebble"), &exists, nullptr, QStringLiteral("Rocks"))) != pebble);
    CHECK_FALSE(exists);

    write(f.w, 0, 0, QStringLiteral("cd"));
    f.w.tools()->setActive(f.w.selectTool());
    f.w.selectTool()->select({0, 0, 2, 1});
    CHECK(f.w.saveSelectionToLibrary(QStringLiteral("Rock"), QStringLiteral("Rocks"), {}, &error).isEmpty());
    CHECK(error.contains(QString::fromStdString(pebble.string())));
    CHECK(fspath(f.w.saveSelectionToLibrary(QStringLiteral("Rock"), QStringLiteral("Rocks"), {}, &error, true)) ==
          pebble);
    CHECK_FALSE(fs::exists(f.userPath() / "rocks" / "rock.ans"));
    CHECK(f.dock->findCollection(QStringLiteral("Rocks"))->stamps == 1);
    REQUIRE(f.dock->find(pebble));
    CHECK(f.dock->find(pebble)->name == "Rock");
}

TEST_CASE("Remove Stamp says what went when the trash refuses half a stamp", "[library][collections]") {
    CollectionFixture f;
    makeCollection(f.dock, QStringLiteral("Rocks"));
    saveStamp(f.w, QStringLiteral("Pebble"), QStringLiteral("Rocks"));
    const fs::path dir = f.userPath() / "rocks";
    const fs::path pebble = dir / "pebble.ans", side = dir / "pebble.json";
    const fs::path bin = fspath(f.trash.path());
    pickCategory(f.dock, QStringLiteral("Rocks"));
    pickStamp(f.dock, QStringLiteral("Pebble"));
    std::vector<Box> boxes;

    SECTION("the trash refuses the sidecar, which goes first: nothing goes") {
        library::testing::moveToTrash = [&](const fs::path& p) {
            if (p.extension() == ".json")
                return false;
            fs::rename(p, bin / p.filename());
            return true;
        };
        answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::No}, &boxes, [&] { act(f.w, "removeLibraryStamp")->trigger(); });
        REQUIRE(boxes.size() == 2);
        CHECK(boxes[1].text.contains(QString::fromStdString(side.string())));
        CHECK(status(f.w) == QStringLiteral("Stamp not removed: %1 can't be moved to the trash (there is none, or it "
                                            "refused); nothing was removed")
                                 .arg(QString::fromStdString(side.string())));
        CHECK(fs::exists(pebble));
        CHECK(fs::exists(side));
        CHECK(f.dock->shownNames() == QStringList{QStringLiteral("Pebble")});
        CHECK(f.trashEmpty());
    }
    SECTION("the trash refuses the art after the sidecar: the sidecar is put back") {
        library::testing::moveToTrash = [&](const fs::path& p) {
            if (p.extension() == ".ans")
                return false;
            fs::rename(p, bin / p.filename());
            return true;
        };
        answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::No}, &boxes, [&] { act(f.w, "removeLibraryStamp")->trigger(); });
        REQUIRE(boxes.size() == 2);
        CHECK(boxes[1].text.contains(QStringLiteral("was put back")));
        // the trash keeps the sidecar's copy, and the status says so
        CHECK(status(f.w).startsWith(QStringLiteral("Stamp not removed: ")));
        CHECK(status(f.w).contains(QStringLiteral("nothing was removed")));
        CHECK(status(f.w).contains(QStringLiteral("was put back; the trash keeps a copy of it")));
        CHECK(fs::exists(pebble));
        CHECK(fs::exists(side));
        CHECK(f.dock->shownNames() == QStringList{QStringLiteral("Pebble")});
        CHECK(f.dock->findCollection(QStringLiteral("Rocks"))->stamps == 1);

        // Yes to both: deleted for good
        pickStamp(f.dock, QStringLiteral("Pebble"));
        answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::Yes}, &boxes, [&] { act(f.w, "removeLibraryStamp")->trigger(); });
        REQUIRE(boxes.size() == 2);
        CHECK_FALSE(fs::exists(pebble));
        CHECK_FALSE(fs::exists(side));
        CHECK(f.dock->shownNames().isEmpty());
    }
    SECTION("the sidecar can't be put back: the dock says the stamp is half removed and stops listing it") {
#ifdef _WIN32
        SKIP("no POSIX file modes on Windows");
#else
        if (::geteuid() == 0)
            SKIP("root writes every folder");
        struct Unlock {
            fs::path p;
            ~Unlock() { fs::permissions(p, fs::perms::owner_all); }
        } unlock{dir};
        // the sidecar goes, then the folder turns read-only: the art can't
        // follow and the sidecar can't come back
        library::testing::moveToTrash = [&](const fs::path& p) {
            fs::rename(p, bin / p.filename());
            fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec);
            return true;
        };
        answerBoxes(f.w, {QMessageBox::Yes, QMessageBox::No}, &boxes, [&] { act(f.w, "removeLibraryStamp")->trigger(); });
        CHECK(boxes.size() == 1);
        CHECK(status(f.w).startsWith(QStringLiteral("Stamp only partly removed: ")));
        CHECK(status(f.w).contains(QStringLiteral("couldn't be put back")));
        CHECK_FALSE(status(f.w).contains(QStringLiteral("nothing was removed")));
        CHECK(fs::exists(pebble));
        CHECK_FALSE(fs::exists(side));
        // art with no sidecar is no stamp: off the grid, named as a problem
        CHECK(f.dock->shownNames().isEmpty());
        CHECK(f.dock->problemLabel()->text() == QStringLiteral("1 file skipped"));
        CHECK(f.dock->problemLabel()->toolTip().contains(QStringLiteral("pebble.ans")));
#endif
    }
}

namespace {

// Every file under `root` with its bytes, by relative path.
std::map<std::string, std::string> snapshot(const fs::path& root) {
    std::map<std::string, std::string> all;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (!e.is_regular_file())
            continue;
        std::ifstream in(e.path(), std::ios::binary);
        all[fs::relative(e.path(), root).generic_string()] =
            std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return all;
}

}  // namespace
