// The IRC row meter beside the canvas, View > IRC and File > Export IRC
// Text... (PLAN §8).

#include "util.h"

#include "canvas_view.h"
#include "document.h"
#include "irc_meter.h"
#include "main_window.h"
#include "message_box.h"
#include "select_tool.h"
#include "tool.h"

#include "blockwright/irc.h"
#include "blockwright/irc_view.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHelpEvent>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolTip>
#include "undo_stack.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>

using namespace bw;

namespace {

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

Cell cell(char32_t ch, std::uint8_t fg, std::uint8_t bg) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

// The golden cocktober (120x120) with every other solid cell a half block
// of its colour over its other shade: over 407 bytes on many rows.
AnsiDocument noisyPiece() {
    AnsiDocument d = parseAnsi(bwtest::readFile(bwtest::dataDir() / "golden" / "cocktober.ans"));
    Canvas& c = d.canvas;
    for (int y = 0; y < c.height(); ++y)
        for (int x = 1; x < c.width(); x += 2) {
            Cell& k = c.at(x, y);
            if ((k.ch != U' ' && k.ch != U'█') || !k.fg.isIndexed() || !k.bg.isIndexed())
                continue;
            const int colour = k.ch == U' ' ? k.bg.index : k.fg.index;
            k = cell(U'▀', std::uint8_t(colour), std::uint8_t((colour ^ 8) & 15));
        }
    return d;
}

// The document's canvas as Save writes it and the CLI reads it back.
Canvas asSaved(const Document& doc) { return parseAnsi(doc.encode().bytes).canvas; }

// A row of `n` half blocks in changing colours: 40 are 293 bytes as an IRC
// line, 336 as the ascii script sends it at a 300-byte budget.
CellBlock halfBlockRow(int n = 40) {
    CellBlock b(n, 1);
    for (int x = 0; x < n; ++x)
        b.at(x, 0) = cell(U'▀', std::uint8_t(x % 15 + 1), std::uint8_t((x * 7) % 15 + 1));
    return b;
}

AnsiDocument blankDoc(int w, int h) {
    AnsiDocument d;
    d.canvas = Canvas(w, h);
    return d;
}

QByteArray readAll(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    return f.readAll();
}

std::filesystem::path fpath(const QString& p) { return std::filesystem::path(QFile::encodeName(p).toStdString()); }

// An 80x25 project at `path` whose budget is `bytes`. As the ascii script
// sends them, row 3 is 285 bytes (249 written) and row 4 369 at a 300-byte
// budget and 378 at 400 (322 written): over 300, within 400.
void writeBudgetProject(const QString& path, std::size_t bytes) {
    AnsiDocument d = blankDoc(80, 25);
    const CellBlock row3 = halfBlockRow(34), row4 = halfBlockRow(44);
    for (int x = 0; x < row3.width; ++x)
        d.canvas.at(x, 3) = row3.at(x, 0);
    for (int x = 0; x < row4.width; ++x)
        d.canvas.at(x, 4) = row4.at(x, 0);
    project::Project p = project::fromAnsi(d);
    p.ircBudget = {std::string(irc::kCustomProfile), bytes};
    project::writeZip(p, fpath(path));
}

struct CliRun {
    int status = -1;
    QString out;  // what it printed
    QString err;  // what it warned
    std::optional<std::string> written;  // the file, if it wrote one
};

// Runs `blockwright-cli export --irc [--fit] [--allow-over-budget]` on the
// project at `path`, writing beside it.
CliRun runCliExport(const QString& path, bool fit, bool allowOver) {
    const QString txt = path + QStringLiteral(".cli.txt");
    QFile::remove(txt);
    QStringList args{QStringLiteral("export"), QStringLiteral("--irc")};
    if (fit)
        args << QStringLiteral("--fit");
    if (allowOver)
        args << QStringLiteral("--allow-over-budget");
    args << path << txt;
    QProcess p;
    p.start(QStringLiteral(BW_CLI), args);
    REQUIRE(p.waitForFinished(60000));
    REQUIRE(p.exitStatus() == QProcess::NormalExit);
    CliRun r;
    r.status = p.exitCode();
    r.out = QString::fromUtf8(p.readAllStandardOutput());
    r.err = QString::fromUtf8(p.readAllStandardError());
    if (QFile::exists(txt))
        r.written = readAll(txt).toStdString();
    return r;
}

// The lines `blockwright-cli export --irc [--fit]` writes for the project
// at `path`, over the budget or not, and the budget it holds them to, which
// it prints: the project's own.
std::vector<std::string> cliExport(const QString& path, bool fit, std::size_t* budget) {
    const CliRun r = runCliExport(path, fit, true);
    INFO(r.out.toStdString());
    REQUIRE(r.status == 0);
    REQUIRE(r.written);
    const QRegularExpressionMatch m = QRegularExpression(QStringLiteral(" sent, budget (\\d+): ")).match(r.out);
    REQUIRE(m.hasMatch());
    *budget = m.captured(1).toULongLong();
    std::vector<std::string> out;
    std::size_t from = 0;
    for (std::size_t nl; (nl = r.written->find('\n', from)) != std::string::npos; from = nl + 1)
        out.push_back(r.written->substr(from, nl - from));
    REQUIRE(from == r.written->size());
    return out;
}

// Answers the next message box with `button`; `asked` says one came and
// `text`, when given, takes what it said.
void answer(QWidget* context, QMessageBox::StandardButton button, bool* asked, QString* text = nullptr) {
    *asked = false;
    QTimer::singleShot(0, context, [=] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        *asked = true;
        if (text)
            *text = boxText(box);
        box->button(button)->click();
    });
}

// A copy of the golden tux.ans at `path`.
QString tuxAt(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    const std::string bytes = bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans");
    REQUIRE(f.write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size()));
    return path;
}

// Picks `bytes` in View > IRC > Budget... and accepts it.
void pickBudget(MainWindow& w, int bytes) {
    bool ran = false;
    QTimer::singleShot(0, &w, [&] {
        auto* dialog = qobject_cast<IrcBudgetDialog*>(QApplication::activeModalWidget());
        REQUIRE(dialog);
        dialog->bytesBox()->setValue(bytes);
        dialog->accept();
        ran = true;
    });
    auto* a = w.findChild<QAction*>(QStringLiteral("ircBudget"));
    REQUIRE(a);
    a->trigger();
    REQUIRE(ran);
}

} // namespace

TEST_CASE("Export IRC Text writes the lines the meter measures") {
    QTemporaryDir dir;
    MainWindow w;
    w.document()->replace(noisyPiece(), QString());
    IrcMeter* m = w.ircMeter();
    const Canvas saved = asSaved(*w.document());
    const QString path = dir.filePath(QStringLiteral("piece.txt"));
    QString error;

    CHECK_FALSE(w.exportIrcText(path, &error));
    CHECK(error.contains(QStringLiteral("over the 407-byte budget")));
    CHECK_FALSE(QFile::exists(path));

    const auto texts = [](const std::vector<irc::Line>& lines) {
        std::vector<std::string> out;
        for (const auto& l : lines)
            out.push_back(l.text);
        return out;
    };
    REQUIRE(w.exportIrcText(path, &error, true));
    CHECK(readAll(path).toStdString() == irc::joinLines(texts(irc::exportLines(saved))));

    act(w, "ircFit")->trigger();
    act(w, "ircPad")->trigger();
    REQUIRE(w.exportIrcText(path, &error));
    const auto lines = irc::exportLines(saved, m->options());
    CHECK(readAll(path).toStdString() == irc::joinLines(texts(lines)));
    CHECK(irc::overBudget(texts(lines), 407).empty());
    // padded, no row is dropped: line y is row y, as the meter shows it
    REQUIRE(int(lines.size()) == saved.height());
    for (int y = 0; y < saved.height(); ++y) {
        INFO("row " << y);
        CHECK(m->bytes(y) == lines[std::size_t(y)].text.size());
    }
}

TEST_CASE("a budget picked in View > IRC > Budget... is an undo step saved with the project") {
    QTemporaryDir dir;
    const QString bwp = dir.filePath(QStringLiteral("budget.bwp"));
    writeBudgetProject(bwp, 300);
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(bwp, &error));
    Document* doc = w.document();
    IrcMeter* m = w.ircMeter();
    REQUIRE(m->state(4) == IrcMeter::RowState::Over);

    pickBudget(w, 400);
    CHECK(doc->extras().ircBudget == project::IrcBudget{std::string(irc::kCustomProfile), 400});
    CHECK(m->budget() == doc->extras().ircBudget);
    CHECK(m->state(4) == IrcMeter::RowState::Fits);
    CHECK(doc->isModified());
    CHECK(w.isWindowModified());
    CHECK(doc->undoStack()->undoText() == QStringLiteral("IRC Budget"));

    // the meter follows undo and redo
    doc->undoStack()->undo();
    CHECK(m->budget().bytes == 300);
    CHECK(m->state(4) == IrcMeter::RowState::Over);
    CHECK_FALSE(doc->isModified());
    doc->undoStack()->redo();
    CHECK(m->budget().bytes == 400);
    CHECK(m->state(4) == IrcMeter::RowState::Fits);

    // the same budget again changes nothing
    pickBudget(w, 400);
    CHECK(doc->undoStack()->count() == 1);

    REQUIRE(w.save());
    CHECK_FALSE(doc->isModified());
    CHECK(project::read(fpath(bwp)).ircBudget == project::IrcBudget{std::string(irc::kCustomProfile), 400});
    std::size_t cliBudget = 0;
    const std::vector<std::string> lines = cliExport(bwp, false, &cliBudget);
    CHECK(cliBudget == 400);
    CHECK(irc::txtOverBudget(lines, cliBudget).empty());

    MainWindow again;
    REQUIRE(again.openFile(bwp, &error));
    CHECK(again.ircMeter()->budget().bytes == 400);
    CHECK(again.ircMeter()->state(4) == IrcMeter::RowState::Fits);
}

TEST_CASE("the unsaved-changes prompt keeps a flat file's IRC budget open when Save writes only the .ans") {
    QTemporaryDir dir;
    const QString ans = tuxAt(dir.filePath(QStringLiteral("piece.ans")));
    MainWindow w;
    QString error;
    REQUIRE(w.openFile(ans, &error));
    Document* doc = w.document();
    IrcMeter* m = w.ircMeter();
    pickBudget(w, 300);
    bool asked = false;
    QString text;

    answer(&w, QMessageBox::Cancel, &asked, &text);
    w.newFile();
    REQUIRE(asked);
    CHECK(text == QStringLiteral("The canvas has unsaved changes.\nSave writes piece.ans flattened and keeps the "
                                 "document open; only a project saves its layers and IRC budget."));
    CHECK(doc->path() == ans);
    CHECK(m->budget().bytes == 300);

    // a cell edited alongside the budget, which the file doesn't hold yet
    CellEdit e;
    e.changes.push_back({0, 0, doc->canvas().at(0, 0), cell(U'x', 15, 9)});
    REQUIRE(doc->edit(e));
    REQUIRE(parseAnsi(readAll(ans).toStdString()).canvas.at(0, 0).ch != U'x');
    REQUIRE(readAll(ans).toStdString() != writeAnsi(project::toAnsi(doc->project())).bytes);
    const int steps = doc->undoStack()->index();

    // Save writes the .ans and keeps the document, budget and all, unsaved
    answer(&w, QMessageBox::Save, &asked);
    w.newFile();
    REQUIRE(asked);
    CHECK(readAll(ans).toStdString() == writeAnsi(project::toAnsi(doc->project())).bytes);
    CHECK(parseAnsi(readAll(ans).toStdString()).canvas.at(0, 0).ch == U'x');
    CHECK(doc->path() == ans);
    CHECK(doc->form() == FileForm::Ansi);
    CHECK(doc->isModified());
    CHECK(w.isWindowModified());
    CHECK(doc->canvas().at(0, 0).ch == U'x');
    CHECK(doc->extras().ircBudget == project::IrcBudget{std::string(irc::kCustomProfile), 300});
    CHECK(m->budget().bytes == 300);
    CHECK(doc->undoStack()->index() == steps);
    CHECK(doc->undoStack()->text(steps - 2) == QStringLiteral("IRC Budget"));
    // closing too
    answer(&w, QMessageBox::Save, &asked);
    CHECK_FALSE(w.close());
    CHECK(asked);
    CHECK(m->budget().bytes == 300);

    // Discard drops it: a new canvas has the default
    answer(&w, QMessageBox::Discard, &asked);
    w.newFile();
    REQUIRE(asked);
    CHECK(doc->path().isEmpty());
    CHECK_FALSE(doc->isModified());
    CHECK(m->budget() == project::IrcBudget{});

    // a project holds its budget: the plain prompt, and its Save lets New go on
    const QString bwp = dir.filePath(QStringLiteral("budget.bwp"));
    writeBudgetProject(bwp, 300);
    REQUIRE(w.openFile(bwp, &error));
    pickBudget(w, 350);
    answer(&w, QMessageBox::Save, &asked, &text);
    w.newFile();
    REQUIRE(asked);
    CHECK(text == QStringLiteral("The canvas has unsaved changes."));
    CHECK(project::read(fpath(bwp)).ircBudget == project::IrcBudget{std::string(irc::kCustomProfile), 350});
    CHECK(doc->path().isEmpty());
    CHECK(m->budget() == project::IrcBudget{});

    // a budget undone on a flat file leaves nothing to ask about
    REQUIRE(w.openFile(ans, &error));
    pickBudget(w, 300);
    doc->undoStack()->undo();
    REQUIRE_FALSE(doc->isModified());
    answer(&w, QMessageBox::Cancel, &asked);
    w.newFile();
    QApplication::processEvents();
    CHECK_FALSE(asked);
    CHECK(doc->path().isEmpty());
}

TEST_CASE("Export IRC Text names the cells IRC text can't hold and asks first") {
    MainWindow w;
    AnsiDocument d = blankDoc(80, 25);
    d.canvas.at(5, 2).ch = char32_t(0x85);
    w.document()->replace(d, QString());
    bool asked = false;
    QString text;
    answer(&w, QMessageBox::Cancel, &asked, &text);
    act(w, "exportIrc")->trigger();
    REQUIRE(asked);
    CHECK(text == QStringLiteral("Before exporting IRC text:\n1 cell holds a control character IRC text can't hold "
                                 "and will be written as '?': U+0085 at 5,2.\n\nExport anyway?"));
}
