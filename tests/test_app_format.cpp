// The GUI's document format, headless: File > SAUCE..., the iCE colours and
// 9 px letter-spacing toggles, their undo, and their round trip through
// save and open. main() is in test_app.cpp.

#include "util.h"

#include "blockwright/brushes/despeckle.h"
#include "blockwright/brushes/detail.h"
#include "blockwright/brushes/drawing.h"
#include "blockwright/brushes/form.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/brushes/soft.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "message_box.h"
#include "plural.h"
#include "sauce_dialog.h"
#include "select_tool.h"
#include "shortcuts_dialog.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTimer>
#include "undo_stack.h"

#include <functional>
#include <map>
#include <memory>
#include <vector>

using namespace bw;

namespace {

QAction* action(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

// The menu (by its title without '&') that holds `a`.
QString menuOf(MainWindow& w, QAction* a) {
    for (QAction* m : w.menuBar()->actions())
        if (m->menu() && m->menu()->actions().contains(a))
            return m->text().remove(QLatin1Char('&'));
    return {};
}

QRgb q(Rgb c) { return qRgb(c.r, c.g, c.b); }

// Cell (x, y)'s pixel (px, py) as the 1x preview shows it.
QRgb previewPixel(MainWindow& w, int x, int y, int px = 3, int py = 8) {
    const QSize cs = w.renderer().cellSize();
    const QImage img = w.preview()->grab(QRect(QPoint(x * cs.width(), y * cs.height()), cs)).toImage();
    return img.pixel(px, py);
}

void put(Document* d, int x, int y, Cell c) {
    CellEdit e;
    e.changes.push_back({x, y, d->canvas().at(x, y), c});
    REQUIRE(d->edit(e));
}

// Writes `body` with a SAUCE record whose iCE flag is off; returns its path.
QString writeIceOff(const QTemporaryDir& tmp, const char* name, const std::string& body) {
    Sauce s = Sauce::fresh(80, 1);
    s.setIce(false);
    const QString path = tmp.filePath(QString::fromLatin1(name));
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    const std::string bytes = body + encodeSauce(s, std::uint32_t(body.size()));
    REQUIRE(f.write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size()));
    return path;
}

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

QString saveTo(MainWindow& w, const QTemporaryDir& tmp, const char* name) {
    const QString path = tmp.filePath(QString::fromLatin1(name));
    QString error;
    REQUIRE(w.saveFile(path, &error));
    return path;
}

// Fills in the SAUCE dialog `fill` gets once File > SAUCE... opens it, then
// presses OK.
void runSauceDialog(MainWindow& w, const std::function<void(SauceDialog*)>& fill) {
    bool ran = false;
    QTimer::singleShot(0, &w, [&] {
        auto* d = qobject_cast<SauceDialog*>(QApplication::activeModalWidget());
        REQUIRE(d);
        fill(d);
        ran = true;
        d->buttons()->button(QDialogButtonBox::Ok)->click();
    });
    action(w, "sauce")->trigger();
    CHECK(ran);
}

} // namespace

TEST_CASE("File > SAUCE... is one undo step that survives save and open") {
    QTemporaryDir tmp;
    MainWindow w;
    QAction* sauce = action(w, "sauce");
    CHECK(menuOf(w, sauce) == QStringLiteral("File"));
    Document* doc = w.document();
    REQUIRE_FALSE(doc->ansi().sauce);

    // accepted as shown: nothing changes, not even a record added
    runSauceDialog(w, [](SauceDialog*) {});
    CHECK_FALSE(doc->isModified());
    CHECK(doc->undoStack()->count() == 0);
    CHECK_FALSE(doc->ansi().sauce);

    runSauceDialog(w, [](SauceDialog* d) {
        d->titleEdit()->setText(QStringLiteral("Night ░ Shift"));
        d->authorEdit()->setText(QStringLiteral("funkpower"));
        d->groupEdit()->setText(QStringLiteral("FPW"));
        d->dateEdit()->setText(QStringLiteral("19970704"));
        d->commentsEdit()->setPlainText(QStringLiteral("line one\nline two"));
    });
    REQUIRE(doc->ansi().sauce);
    CHECK(doc->ansi().sauce->title == "Night \xb0 Shift");
    CHECK(doc->ansi().sauce->author == "funkpower");
    CHECK(doc->ansi().sauce->group == "FPW");
    CHECK(doc->ansi().sauce->date == "19970704");
    CHECK(doc->ansi().sauce->comments == std::vector<std::string>{"line one", "line two"});
    CHECK(doc->isModified());
    CHECK(doc->undoStack()->count() == 1);

    // one undo step back to no record at all, and redo
    doc->undoStack()->undo();
    CHECK_FALSE(doc->ansi().sauce);
    CHECK_FALSE(doc->isModified());
    doc->undoStack()->redo();
    CHECK(doc->ansi().sauce->author == "funkpower");
    CHECK(doc->isModified());

    const QString path = saveTo(w, tmp, "sauce.ans");
    CHECK_FALSE(doc->isModified());
    MainWindow again;
    QString error;
    REQUIRE(again.openFile(path, &error));
    const Sauce& back = *again.document()->ansi().sauce;
    CHECK(back.title == "Night \xb0 Shift");
    CHECK(back.author == "funkpower");
    CHECK(back.group == "FPW");
    CHECK(back.date == "19970704");
    CHECK(back.comments == std::vector<std::string>{"line one", "line two"});

    // the dialog shows what was read, and an edit keeps the rest of the record
    runSauceDialog(again, [](SauceDialog* d) {
        CHECK(d->titleEdit()->text() == QStringLiteral("Night ░ Shift"));
        CHECK(d->commentsEdit()->toPlainText() == QStringLiteral("line one\nline two"));
        d->commentsEdit()->clear();
    });
    CHECK(again.document()->ansi().sauce->comments.empty());
    CHECK(again.document()->ansi().sauce->title == "Night \xb0 Shift");
    CHECK(again.document()->undoStack()->count() == 1);
}

TEST_CASE("View > iCE Colours is undoable, changes the rendering and is saved and read back") {
    QTemporaryDir tmp;
    MainWindow w;
    QAction* ice = action(w, "iceColours");
    CHECK(menuOf(w, ice) == QStringLiteral("View"));
    CHECK(ice->isCheckable());
    CHECK(ice->isChecked());  // a new canvas has iCE colours
    Document* doc = w.document();
    put(doc, 0, 0, Cell{U' ', Color::indexed(Grey), Color::indexed(LightRed), 0, false});
    put(doc, 1, 0, Cell{U'█', Color::indexed(Yellow), Color::indexed(Black), 0, false});
    doc->undoStack()->setClean();
    CHECK(previewPixel(w, 0, 0) == q(kPalette[LightRed]));

    ice->trigger();
    CHECK_FALSE(ice->isChecked());
    CHECK_FALSE(doc->ansi().ice);
    CHECK(doc->isModified());
    CHECK(previewPixel(w, 0, 0) == q(kPalette[Red]));  // blinks on dark red
    CHECK(previewPixel(w, 1, 0) == q(kPalette[Yellow]));
    CHECK(doc->canvas().at(0, 0).bg == Color::indexed(LightRed));  // as drawn

    doc->undoStack()->undo();
    CHECK(ice->isChecked());
    CHECK(doc->ansi().ice);
    CHECK_FALSE(doc->isModified());
    CHECK(previewPixel(w, 0, 0) == q(kPalette[LightRed]));
    doc->undoStack()->redo();
    CHECK_FALSE(ice->isChecked());
    CHECK(previewPixel(w, 0, 0) == q(kPalette[Red]));

    // saved with the iCE flag off, the bright background written as blink
    const QString off = saveTo(w, tmp, "ice-off.ans");
    const AnsiDocument read = parseAnsi(bwtest::readFile(off.toStdString()));
    REQUIRE(read.sauce);
    CHECK_FALSE(read.sauce->ice());
    CHECK(read.canvas.at(0, 0) == Cell{U' ', Color::indexed(Grey), Color::indexed(Red), attr::Blink, false});

    // and read back on open
    MainWindow again;
    QString error;
    REQUIRE(again.openFile(off, &error));
    CHECK_FALSE(action(again, "iceColours")->isChecked());
    CHECK(previewPixel(again, 0, 0) == q(kPalette[Red]));
    // turned on there, the blink shows and saves as the bright background
    action(again, "iceColours")->trigger();
    CHECK(previewPixel(again, 0, 0) == q(kPalette[LightRed]));
    const QString on = saveTo(again, tmp, "ice-on.ans");
    const AnsiDocument onRead = parseAnsi(bwtest::readFile(on.toStdString()));
    CHECK(onRead.sauce->ice());
    CHECK(onRead.canvas.at(0, 0) == Cell{U' ', Color::indexed(Grey), Color::indexed(LightRed), 0, false});
    MainWindow third;
    REQUIRE(third.openFile(on, &error));
    CHECK(action(third, "iceColours")->isChecked());
}

TEST_CASE("an iCE-off file with bright backgrounds opens with iCE on, as it is rendered and converted") {
    // SGR 101 is a bright background whatever the iCE flag; writeAnsi keeps
    // it by writing iCE on, so the editor shows and saves it that way
    QTemporaryDir tmp;
    const QString path = writeIceOff(tmp, "bright.ans", "\x1b[101m ");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    CHECK(w.document()->ansi().ice);
    CHECK(action(w, "iceColours")->isChecked());
    CHECK(previewPixel(w, 0, 0) == q(kPalette[LightRed]));
    CHECK_FALSE(w.document()->isModified());
}

TEST_CASE("the save warning for blink lost on open stays true once iCE is off, and ends with the cell erased") {
    // #36: turning iCE off doesn't give the blink back. #82: erasing the cell
    // is the artist's own edit, so the cell no longer claims a blink
    const QString lost = QStringLiteral(
        "1 cell lost its blink when the file was opened with iCE colours, and this save doesn't put it back");
    QTemporaryDir tmp;
    const QString path = writeIceOff(tmp, "blink.ans", "\x1b[0;5;31;44mA\x1b[0;37;104mB");
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    REQUIRE(w.document()->ansi().ice);
    const QString saved = tmp.filePath(QStringLiteral("saved.ans"));

    SECTION("iCE off") {
        REQUIRE(w.document()->setIce(false));
        CHECK(w.document()->encode().blinkDropped == 1);
        CHECK_FALSE(w.saveFile(saved, &error));
        CHECK(error == lost);
        CHECK(saveWarning(w.document()->encode()).contains(lost));
        // #42: a save to a new path leaves the original's blink alone, so
        // the warning doesn't say the original lost it
        CHECK_FALSE(error.contains(QStringLiteral("original")));
    }
    SECTION("the blinking cell erased") {
        const Cell a = w.document()->canvas().at(0, 0);
        REQUIRE(w.document()->edit(CellEdit{{{0, 0, a, Cell{}}}}));
        CHECK(w.document()->encode().blinkDropped == 0);
        w.document()->undoStack()->undo();
        CHECK(w.document()->encode().blinkDropped == 1);
        w.document()->undoStack()->redo();
        REQUIRE(w.saveFile(saved, &error));
        CHECK(parseAnsi(bwtest::readFile(saved.toStdString())).canvas.at(0, 0).ch == U' ');
    }
}

TEST_CASE("the aspect-ratio flag and font name survive the toggles, the SAUCE dialog and a save") {
    QTemporaryDir tmp;
    AnsiDocument src = bwtest::parse("hi");
    src.sauce = Sauce::fresh(80, 1);
    src.sauce->setAspectRatio(1);
    src.sauce->font = "IBM VGA50";
    src.sauce->title = "aspect";
    const QString path = tmp.filePath(QStringLiteral("aspect.ans"));
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    const std::string bytes = writeAnsi(src).bytes;
    f.write(bytes.data(), qint64(bytes.size()));
    f.close();

    MainWindow w;
    QString error;
    REQUIRE(w.openFile(path, &error));
    action(w, "iceColours")->trigger();
    action(w, "ninePx")->trigger();
    runSauceDialog(w, [](SauceDialog* d) { d->authorEdit()->setText(QStringLiteral("funkpower")); });
    CHECK(w.document()->undoStack()->count() == 3);
    const AnsiDocument back = parseAnsi(bwtest::readFile(saveTo(w, tmp, "aspect-out.ans").toStdString()));
    REQUIRE(back.sauce);
    CHECK(back.sauce->aspectRatio() == 1);
    CHECK(back.sauce->font == "IBM VGA50");
    CHECK(back.sauce->title == "aspect");
    CHECK(back.sauce->author == "funkpower");
    CHECK_FALSE(back.sauce->ice());
    CHECK(back.sauce->letterSpacing() == 2);

    // each undo takes back one change
    UndoStack* st = w.document()->undoStack();
    st->undo();
    CHECK(w.document()->ansi().sauce->author.empty());
    CHECK(w.document()->ansi().sauce->letterSpacing() == 2);
    st->undo();
    CHECK(w.document()->ansi().sauce->letterSpacing() == 0);
    CHECK_FALSE(w.document()->ansi().ice);
    st->undo();
    CHECK(w.document()->ansi().ice);
    CHECK(w.document()->ansi().sauce->aspectRatio() == 1);
}

TEST_CASE("the app opens a UTF-8 .ans as its cells and saves it as UTF-8", "[app][utf8]") {
    const std::string cp437Path = (bwtest::dataDir() / "golden/tux.ans").string();
    const std::string utf8Path = (bwtest::dataDir() / "utf8/tux-utf8.ans").string();
    const AnsiDocument cp437 = parseAnsi(bwtest::readFile(cp437Path));
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(QString::fromStdString(utf8Path), &error));
    CHECK(w.document()->ansi().encoding == TextEncoding::Utf8);
    CHECK(w.document()->textEncoding() == TextEncoding::Utf8);
    CHECK(w.document()->canvas() == cp437.canvas);
    REQUIRE(w.document()->ansi().sauce);
    CHECK(w.document()->ansi().sauce->author == "funkpower");

    QTemporaryDir tmp;
    auto read = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll().toStdString() : std::string();
    };
    // Save keeps the encoding it was opened in: the UTF-8 file, byte for byte
    const QString out = tmp.filePath(QStringLiteral("tux.ans"));
    REQUIRE(w.saveFile(out, &error));
    CHECK(read(out) == bwtest::readFile(utf8Path));
    CHECK(w.document()->textEncoding() == TextEncoding::Utf8);

    // Save As CP437 writes the CP437 piece, and Save then keeps CP437
    const QString cp = tmp.filePath(QStringLiteral("tux-cp437.ans"));
    REQUIRE(w.saveFile(cp, &error, false, TextEncoding::Cp437));
    CHECK(read(cp) == writeAnsi(cp437).bytes);
    CHECK(w.document()->textEncoding() == TextEncoding::Cp437);
    REQUIRE(w.saveFile(cp, &error));
    CHECK(read(cp) == writeAnsi(cp437).bytes);
}

TEST_CASE("the app saves a CP437 .ans as CP437 unless told UTF-8", "[app][utf8]") {
    const std::string cp437Path = (bwtest::dataDir() / "golden/tux.ans").string();
    const std::string utf8Path = (bwtest::dataDir() / "utf8/tux-utf8.ans").string();
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(QString::fromStdString(cp437Path), &error));
    CHECK(w.document()->textEncoding() == TextEncoding::Cp437);
    QTemporaryDir tmp;
    auto read = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll().toStdString() : std::string();
    };
    const QString out = tmp.filePath(QStringLiteral("tux.ans"));
    REQUIRE(w.saveFile(out, &error));
    CHECK(read(out) == bwtest::readFile(cp437Path));

    // Save As UTF-8, then Save keeps UTF-8
    const QString u8 = tmp.filePath(QStringLiteral("tux-utf8.ans"));
    REQUIRE(w.saveFile(u8, &error, false, TextEncoding::Utf8));
    CHECK(read(u8) == bwtest::readFile(utf8Path));
    CHECK(w.document()->textEncoding() == TextEncoding::Utf8);
    REQUIRE(w.saveFile(u8, &error));
    CHECK(read(u8) == bwtest::readFile(utf8Path));

    // an XBIN is CP437, and the document saved as one is too
    const QString xb = tmp.filePath(QStringLiteral("tux.xb"));
    REQUIRE(w.saveFile(xb, &error, false, TextEncoding::Utf8));
    CHECK(read(xb).starts_with("XBIN\x1a"));
    CHECK(w.document()->textEncoding() == TextEncoding::Cp437);

    // a new document is CP437
    MainWindow fresh;
    CHECK(fresh.document()->textEncoding() == TextEncoding::Cp437);
}

TEST_CASE("a UTF-8 save asks before writing a lone wide cell or a lone mark as '?'", "[app][utf8]") {
    // review of #348, M1 and M2: the row keeps its columns, and the save says so
    MainWindow w;
    QString error;
    QTemporaryDir tmp;
    const QString path = tmp.filePath(QStringLiteral("lone.ans"));
    {
        QFile f(path);
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("\xe2\x96\x88" "b\x1b[D\x1b[C\xcc\x81" "c\r\n");  // █ b, CUB, CUF, U+0301, c
    }
    REQUIRE(w.openFile(path, &error));
    REQUIRE(w.document()->textEncoding() == TextEncoding::Utf8);
    REQUIRE(w.document()->canvas().at(2, 0).ch == U'\u0301');
    CellEdit e;
    e.changes.push_back({5, 0, w.document()->canvas().at(5, 0), Cell{U'中'}});  // lone wide, as typing makes it
    REQUIRE(w.document()->edit(e));
    const AnsiOutput out = w.document()->encode();
    REQUIRE(out.encoding == TextEncoding::Utf8);
    REQUIRE(out.unwritable.size() == 2);
    const QString warning = saveWarning(out);
    CHECK(warning.contains(QStringLiteral("U+0301 at 2,0")));
    CHECK(warning.contains(QStringLiteral("中 at 5,0")));
    CHECK(warning.contains(QStringLiteral("so the row keeps its columns")));
    CHECK_FALSE(w.saveFile(path, &error));
    CHECK(error.contains(QStringLiteral("'?'")));
    REQUIRE(w.saveFile(path, &error, true));
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    const AnsiDocument back = parseAnsi(f.readAll().toStdString());
    CHECK(back.canvas.height() == w.document()->canvas().height());
    CHECK(back.canvas.at(2, 0).ch == U'?');
    CHECK(back.canvas.at(3, 0).ch == U'c');
    CHECK(back.canvas.at(5, 0).ch == U'?');
}

TEST_CASE("Reopen with Encoding with unsaved edits: Cancel keeps the document, its edits and its encoding",
          "[app][utf8]") {
    const QString utf8Path = QString::fromStdString((bwtest::dataDir() / "utf8/tux-utf8.ans").string());
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(utf8Path, &error));
    REQUIRE(w.document()->textEncoding() == TextEncoding::Utf8);
    Cell x = w.document()->canvas().at(0, 0);
    x.ch = U'★';
    put(w.document(), 0, 0, x);
    REQUIRE(w.document()->isModified());
    const Canvas edited = w.document()->canvas();
    const int undo = w.document()->undoStack()->count();

    bool asked = false;
    answer(&w, QMessageBox::Cancel, &asked);
    action(w, "reopenCp437")->trigger();
    CHECK(asked);
    CHECK(w.document()->path() == utf8Path);
    CHECK(w.document()->canvas() == edited);
    CHECK(w.document()->isModified());
    CHECK(w.document()->undoStack()->count() == undo);
    CHECK(w.document()->textEncoding() == TextEncoding::Utf8);
    CHECK(w.encodingLabel()->text() == QStringLiteral("UTF-8"));

    // Discard drops the edit and reads the file again in the encoding picked
    answer(&w, QMessageBox::Discard, &asked);
    action(w, "reopenCp437")->trigger();
    CHECK(asked);
    CHECK(w.document()->textEncoding() == TextEncoding::Cp437);
    CHECK_FALSE(w.document()->isModified());
    CHECK(w.document()->canvas().at(0, 0).ch != U'★');
}
