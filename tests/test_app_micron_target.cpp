// Format > Target > Micron: the 99 swatches and the colour dialog, the
// meter put away, and the canvas as a page shows it (PLAN §17).

#include "scratch_settings.h"
#include "util.h"

#include "canvas_view.h"
#include "document.h"
#include "irc_meter.h"
#include "lint_dock.h"
#include "main_window.h"
#include "micron_colour_dialog.h"
#include "palette_widget.h"
#include "preferences.h"
#include "settings.h"
#include "tool.h"

#include "blockwright/irc.h"
#include "blockwright/lint_rules.h"
#include "blockwright/micron.h"
#include "blockwright/nomadnet_view.h"
#include "blockwright/project.h"
#include "blockwright/render.h"
#include "blockwright/target.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include "undo_stack.h"

#include <functional>

using namespace bw;

namespace {

QAction* act(MainWindow& w, const char* name) {
    auto* a = w.findChild<QAction*>(QString::fromLatin1(name));
    REQUIRE(a);
    return a;
}

void click(QWidget* w, QPoint at, Qt::MouseButton button) {
    const QPointF global = w->mapToGlobal(QPointF(at));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), global, button, button, Qt::NoModifier);
    QApplication::sendEvent(w, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at), global, button, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &release);
}

// Runs the event loop until `done` or `ms` pass.
template <typename F>
bool waitFor(F done, int ms = 5000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

struct DefaultTarget {
    Target was = defaultTargetSetting();
    ~DefaultTarget() { setDefaultTargetSetting(was); }
};

// Runs `fill` on the Micron colour dialog when it opens, then presses OK or
// Cancel. Returns whether a dialog opened.
bool onDialog(QObject* context, std::function<void(MicronColourDialog*)> fill, bool accept, bool& ran) {
    ran = false;
    QTimer::singleShot(0, context, [fill, accept, &ran] {
        auto* d = qobject_cast<MicronColourDialog*>(QApplication::activeModalWidget());
        if (!d)
            return;
        ran = true;
        fill(d);
        auto* box = d->findChild<QDialogButtonBox*>();
        box->button(accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
    });
    return true;
}

} // namespace

TEST_CASE("Format > Target > Micron is one undo step that changes no cell", "[app][target][micron]") {
    MainWindow w;
    Document* doc = w.document();
    QAction* micron = act(w, "targetMicron");
    QAction* ansi = act(w, "targetAnsi");
    const Canvas before = doc->canvas();
    CHECK_FALSE(w.renderer().rgbBackgroundsKept());

    micron->trigger();
    CHECK(doc->target() == Target::Micron);
    CHECK(doc->undoStack()->undoText() == QStringLiteral("Target"));
    CHECK(micron->isChecked());
    CHECK_FALSE(ansi->isChecked());
    CHECK(w.targetLabel()->text() == QStringLiteral("Micron"));
    CHECK(w.paletteWidget()->target() == Target::Micron);
    CHECK(w.renderer().rgbBackgroundsKept());
    CHECK(doc->canvas() == before);

    doc->undoStack()->undo();
    CHECK(doc->target() == Target::Ansi);
    CHECK_FALSE(micron->isChecked());
    CHECK(w.targetLabel()->text() == QStringLiteral("ANSI"));
    CHECK_FALSE(w.renderer().rgbBackgroundsKept());

    doc->setTarget(Target::Irc);
    CHECK_FALSE(w.renderer().rgbBackgroundsKept());
}

TEST_CASE("the IRC meter is put away under Micron and comes back after", "[app][target][micron]") {
    MainWindow w;
    w.resize(1200, 800);
    w.show();
    IrcMeter* m = w.ircMeter();
    QAction* shown = act(w, "ircMeterShown");
    REQUIRE(m->isVisible());

    w.document()->setTarget(Target::Micron);
    CHECK_FALSE(m->isVisible());
    CHECK(shown->isChecked());  // the choice is kept for later
    w.document()->setTarget(Target::Irc);
    CHECK(m->isVisible());

    // turned off under Micron, it stays off after
    w.document()->setTarget(Target::Micron);
    shown->setChecked(false);
    shown->setChecked(true);
    CHECK_FALSE(m->isVisible());
    shown->setChecked(false);
    w.document()->setTarget(Target::Ansi);
    CHECK_FALSE(m->isVisible());
    shown->setChecked(true);
    CHECK(m->isVisible());
}

TEST_CASE("the colour pickers are offered under Micron only", "[app][target][micron]") {
    MainWindow w;
    QAction* fg = act(w, "pickForegroundColour");
    QAction* bg = act(w, "pickBackgroundColour");
    CHECK_FALSE(fg->isEnabled());
    CHECK_FALSE(bg->isEnabled());
    w.document()->setTarget(Target::Micron);
    CHECK(fg->isEnabled());
    CHECK(bg->isEnabled());
    w.document()->setTarget(Target::Irc);
    CHECK_FALSE(fg->isEnabled());
    CHECK_FALSE(bg->isEnabled());
}

TEST_CASE("the Micron colour dialog offers the 4096 twelve-bit colours", "[app][micron]") {
    CHECK(MicronColourDialog::nearestDigit(0) == 0);
    CHECK(MicronColourDialog::nearestDigit(8) == 0);
    CHECK(MicronColourDialog::nearestDigit(9) == 1);
    CHECK(MicronColourDialog::nearestDigit(255) == 15);
    CHECK(MicronColourDialog::nearestDigit(-4) == 0);
    CHECK(MicronColourDialog::nearestDigit(300) == 15);
    for (int d = 0; d < 16; ++d)
        CHECK(MicronColourDialog::nearestDigit(d * 17) == d);

    MicronColourDialog dialog({0x12, 0x34, 0x56}, QStringLiteral("Foreground Colour"));
    CHECK(dialog.windowTitle() == QStringLiteral("Foreground Colour"));
    CHECK(dialog.digits() == std::array<int, 3>{1, 3, 5});
    CHECK(dialog.code() == QStringLiteral("135"));
    CHECK(dialog.colour() == micron::twelveBit(1, 3, 5));

    auto* red = dialog.findChild<QSpinBox*>(QStringLiteral("red"));
    auto* redSlider = dialog.findChild<QSlider*>(QStringLiteral("redSlider"));
    auto* blueSlider = dialog.findChild<QSlider*>(QStringLiteral("blueSlider"));
    auto* blue = dialog.findChild<QSpinBox*>(QStringLiteral("blue"));
    auto* code = dialog.findChild<QLineEdit*>(QStringLiteral("code"));
    REQUIRE(red);
    REQUIRE(redSlider);
    REQUIRE(blueSlider);
    REQUIRE(blue);
    REQUIRE(code);
    CHECK(red->minimum() == 0);
    CHECK(red->maximum() == 15);
    CHECK(redSlider->maximum() == 15);
    CHECK(code->text() == QStringLiteral("135"));

    red->setValue(15);
    CHECK(redSlider->value() == 15);
    CHECK(code->text() == QStringLiteral("f35"));
    CHECK(dialog.colour() == Rgb{0xff, 0x33, 0x55});
    blueSlider->setValue(0);
    CHECK(blue->value() == 0);
    CHECK(dialog.code() == QStringLiteral("f30"));

    code->setText(QStringLiteral("A5f"));
    emit code->textEdited(code->text());
    CHECK(dialog.digits() == std::array<int, 3>{10, 5, 15});
    CHECK(red->value() == 10);
    CHECK(blueSlider->value() == 15);
    CHECK(dialog.colour() == Rgb{0xaa, 0x55, 0xff});
    // a part-typed code changes nothing yet
    code->setText(QStringLiteral("0"));
    emit code->textEdited(code->text());
    CHECK(dialog.digits() == std::array<int, 3>{10, 5, 15});
    // and OK waits for a whole code
    auto* ok = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    CHECK_FALSE(ok->isEnabled());
    code->setText(QStringLiteral("12"));
    emit code->textEdited(code->text());
    CHECK_FALSE(ok->isEnabled());
    code->setText(QStringLiteral("123"));
    emit code->textEdited(code->text());
    CHECK(ok->isEnabled());
    code->setText(QStringLiteral("1"));
    emit code->textEdited(code->text());
    CHECK_FALSE(ok->isEnabled());
    red->setValue(3);  // a slider move rewrites the field, so OK is back
    CHECK(ok->isEnabled());

    dialog.setDigits(2, 4, 6);
    CHECK(code->text() == QStringLiteral("246"));
    CHECK(micron::colourCode(dialog.colour()) == "246");
}

TEST_CASE("under Micron a click on the pen opens the colour dialog", "[app][target][micron]") {
    MainWindow w;
    w.show();
    PaletteWidget* p = w.paletteWidget();
    CanvasView* v = w.canvasView();
    w.document()->setTarget(Target::Micron);
    CHECK(p->swatchRect(98).isValid());
    CHECK_FALSE(p->swatchRect(99).isValid());
    p->resize(p->sizeHint());

    bool ran = false;
    std::array<int, 3> opened{};
    onDialog(&w, [&](MicronColourDialog* d) {
        opened = d->digits();
        d->setDigits(1, 2, 3);
    }, true, ran);
    click(p, p->foregroundRect().topLeft() + QPoint(2, 2), Qt::LeftButton);
    CHECK(ran);
    // it opened on the pen's colour, light grey
    CHECK(opened == std::array<int, 3>{10, 10, 10});
    CHECK(v->pen().fg == Color::fromRgb(micron::twelveBit(1, 2, 3)));
    CHECK(swatchOf(v->pen().fg, Target::Micron) == -1);

    onDialog(&w, [](MicronColourDialog* d) { d->setDigits(15, 0, 0); }, true, ran);
    click(p, p->backgroundRect().bottomRight() - QPoint(2, 2), Qt::LeftButton);
    CHECK(ran);
    CHECK(v->pen().bg == Color::fromRgb({0xff, 0, 0}));
    CHECK(v->pen().fg == Color::fromRgb(micron::twelveBit(1, 2, 3)));

    // Cancel keeps the pen
    const Pen kept = v->pen();
    onDialog(&w, [](MicronColourDialog* d) { d->setDigits(0, 15, 0); }, false, ran);
    act(w, "pickForegroundColour")->trigger();
    CHECK(ran);
    CHECK(v->pen().fg == kept.fg);
    CHECK(v->pen().bg == kept.bg);

    // a swatch still picks its colour
    click(p, p->swatchRect(77).center(), Qt::LeftButton);
    CHECK(v->pen().fg == swatchColor(77));

    // under IRC the pen swatch opens nothing
    w.document()->setTarget(Target::Irc);
    onDialog(&w, [](MicronColourDialog*) {}, true, ran);
    click(p, p->foregroundRect().topLeft() + QPoint(2, 2), Qt::LeftButton);
    QApplication::processEvents();
    CHECK_FALSE(ran);
}

TEST_CASE("the Micron colour dialog opens on the document's palette and OK unchanged keeps the pen",
          "[app][target][micron]") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    Document* doc = w.document();
    AnsiDocument a = doc->ansi();
    std::array<Rgb, 16> palette = kPalette;
    palette[7] = {0x11, 0x33, 0x55};
    a.palette = palette;
    doc->replace(a, doc->path());
    doc->setTarget(Target::Micron);
    Pen pen = v->pen();
    pen.fg = Color::indexed(7);
    v->setPen(pen);

    bool ran = false;
    std::array<int, 3> opened{};
    onDialog(&w, [&](MicronColourDialog* d) { opened = d->digits(); }, true, ran);
    act(w, "pickForegroundColour")->trigger();
    CHECK(ran);
    // the piece's own grey, as Export Micron writes it, not the standard one
    CHECK(opened == std::array<int, 3>{1, 3, 5});
    // OK with nothing changed leaves the pen indexed
    CHECK(v->pen().fg == Color::indexed(7));

    // an RGB pen no three digits hold stays exact too
    pen.fg = Color::fromRgb({0xff, 0x40, 0x40});
    v->setPen(pen);
    onDialog(&w, [](MicronColourDialog*) {}, true, ran);
    act(w, "pickForegroundColour")->trigger();
    CHECK(ran);
    CHECK(v->pen().fg == Color::fromRgb({0xff, 0x40, 0x40}));

    // a change still sets it
    onDialog(&w, [](MicronColourDialog* d) { d->setDigits(0, 0, 15); }, true, ran);
    act(w, "pickForegroundColour")->trigger();
    CHECK(ran);
    CHECK(v->pen().fg == Color::fromRgb({0, 0, 0xff}));
}

TEST_CASE("a tool's preview draws an RGB background as the Micron canvas does", "[app][target][micron]") {
    MainWindow w;
    w.resize(1000, 700);
    w.show();
    Document* doc = w.document();
    CanvasView* v = w.canvasView();
    doc->setTarget(Target::Micron);
    DocumentFormat f = doc->format();
    f.ice = false;
    REQUIRE(doc->setFormat(f, QStringLiteral("iCE")));
    const Rgb rgb{0xff, 0x40, 0x40};
    const QColor want(rgb.r, rgb.g, rgb.b);
    // a cell already on the canvas with an RGB background, inside the span
    // the edit covers
    CellEdit under;
    under.changes.push_back({3, 1, doc->canvas().at(3, 1), Cell{U' ', Color::indexed(7), Color::fromRgb(rgb), 0, false}});
    REQUIRE(doc->edit(under));
    const Cell after{U' ', Color::indexed(7), Color::fromRgb(rgb), 0, false};
    CellEdit e;
    e.changes.push_back({2, 1, doc->canvas().at(2, 1), after});
    e.changes.push_back({4, 1, doc->canvas().at(4, 1), after});
    EditPreview preview;
    preview.set(*v, e);
    QImage img(v->size(), QImage::Format_RGB32);
    img.fill(Qt::black);
    {
        QPainter p(&img);
        preview.paint(p, *v, QRect(QPoint(0, 0), v->size()));
    }
    for (int x : {2, 3, 4}) {
        INFO("cell " << x);
        CHECK(QColor(img.pixel(v->cellRect(QPoint(x, 1)).center())) == want);
    }
    REQUIRE(doc->edit(e));
    QApplication::processEvents();
    const QImage landed = v->grab().toImage();
    for (int x : {2, 3, 4}) {
        INFO("cell " << x);
        CHECK(QColor(landed.pixel(v->toWidget(v->cellRect(QPoint(x, 1))).center())) == want);
    }
}

TEST_CASE("Ctrl+arrows step from a picked colour to the first or last swatch", "[app][target][micron]") {
    MainWindow w;
    CanvasView* v = w.canvasView();
    w.document()->setTarget(Target::Micron);
    Pen pen = v->pen();
    pen.fg = Color::fromRgb(micron::twelveBit(1, 2, 3));
    pen.bg = pen.fg;
    v->setPen(pen);
    act(w, "nextForeground")->trigger();
    CHECK(v->pen().fg == Color::indexed(0));
    act(w, "previousBackground")->trigger();
    CHECK(v->pen().bg == swatchColor(98));
    act(w, "nextForeground")->trigger();
    CHECK(v->pen().fg == Color::indexed(1));
}

TEST_CASE("a new Micron document is UTF-8, and Preferences offers Micron", "[app][target][micron]") {
    DefaultTarget restore;
    setDefaultTargetSetting(Target::Ansi);
    {
        PreferencesDialog d(fontsFolderSetting());
        const int i = d.defaultTargetBox()->findData(int(Target::Micron));
        REQUIRE(i >= 0);
        CHECK(d.defaultTargetBox()->itemText(i) == QStringLiteral("Micron (NomadNet)"));
        d.defaultTargetBox()->setCurrentIndex(i);
        CHECK(d.defaultTarget() == Target::Micron);
    }
    setDefaultTargetSetting(Target::Micron);
    CHECK(defaultTargetSetting() == Target::Micron);
    MainWindow w;
    CHECK(w.document()->target() == Target::Micron);
    CHECK(w.targetLabel()->text() == QStringLiteral("Micron"));
    QString error;
    REQUIRE(w.newCanvas(QSize(20, 5), true, &error));
    CHECK(w.document()->target() == Target::Micron);
    CHECK(w.document()->textEncoding() == TextEncoding::Utf8);
}

TEST_CASE("the NomadNet View is offered under Micron only and shows the page at 256 colours",
          "[app][target][micron]") {
    MainWindow w;
    w.resize(1200, 800);
    w.show();
    Document* doc = w.document();
    REQUIRE(doc->target() == Target::Ansi);
    QDockWidget* dock = w.nomadnetViewDock();
    NomadNetViewDock* view = w.nomadnetViewWidget();
    REQUIRE(dock);
    REQUIRE(view);
    QAction* toggle = act(w, "show_nomadnetViewDock");
    CHECK(toggle == dock->toggleViewAction());
    // View > NomadNet View, after View > IRC
    const auto* ircMenu = w.findChild<QMenu*>(QStringLiteral("ircMenu"));
    REQUIRE(ircMenu);
    const auto* viewMenu = qobject_cast<QMenu*>(ircMenu->parentWidget());
    REQUIRE(viewMenu);
    const QList<QAction*> items = viewMenu->actions();
    CHECK(items.value(items.indexOf(ircMenu->menuAction()) + 1) == toggle);

    // off a page it is hidden and its toggle can't show it
    for (Target t : {Target::Ansi, Target::Irc}) {
        doc->setTarget(t);
        CHECK_FALSE(toggle->isEnabled());
        CHECK(dock->isHidden());
        toggle->trigger();
        CHECK(dock->isHidden());
    }

    // a page shows it, and its toggle hides and shows it
    doc->setTarget(Target::Micron);
    CHECK(toggle->isEnabled());
    CHECK(toggle->isChecked());
    CHECK_FALSE(dock->isHidden());
    toggle->trigger();
    CHECK(dock->isHidden());
    toggle->trigger();
    CHECK_FALSE(dock->isHidden());

    // the page as NomadNet draws it at 256 colours, with a glyph it strips
    Cell brown;
    brown.ch = U'A';
    brown.fg = Color::indexed(6);
    brown.bg = Color::fromRgb({0x80, 0x80, 0x80});
    Cell space;
    space.ch = 0x200b;
    REQUIRE(doc->edit(CellEdit{{CellChange{0, 0, doc->canvas().at(0, 0), brown},
                                CellChange{1, 0, doc->canvas().at(1, 0), space}}}));
    REQUIRE(doc->canvas().at(1, 0).ch == Glyph(char32_t(0x200b)));
    dock->raise();
    REQUIRE(waitFor([&] { return view->shown(); }));
    REQUIRE(waitFor([&] { return !view->stale(); }));
    const Canvas want = nomadnet::view256(doc->canvas(), doc->palette(), doc->ansi().ice);
    CHECK(view->view() == want);
    CHECK(view->view().at(0, 0).fg == Color::fromRgb({0xaf, 0x5f, 0x00}));
    CHECK(view->view().at(0, 0).bg == Color::fromRgb({0x87, 0x87, 0x87}));
    CHECK(view->view().at(1, 0).ch == Glyph(U'?'));
    CHECK(view->image() == renderCanvas(want, glyphWidth(doc->ansi())));
    CHECK(view->statusLabel()->text() ==
          QStringLiteral("As NomadNet draws it at 256 colours; 1 glyph it strips shows as ?"));

    // shown, it comes back shown with the page; closed, it stays closed
    doc->setTarget(Target::Ansi);
    CHECK(dock->isHidden());
    CHECK_FALSE(toggle->isEnabled());
    doc->setTarget(Target::Micron);
    CHECK_FALSE(dock->isHidden());
    toggle->trigger();
    REQUIRE(dock->isHidden());
    doc->setTarget(Target::Irc);
    doc->setTarget(Target::Micron);
    CHECK(dock->isHidden());
    CHECK(toggle->isEnabled());

    // Reset Layout shows it on a page only
    act(w, "resetLayout")->trigger();
    CHECK_FALSE(dock->isHidden());
    doc->setTarget(Target::Ansi);
    act(w, "resetLayout")->trigger();
    CHECK(dock->isHidden());
    CHECK_FALSE(toggle->isEnabled());
    doc->setTarget(Target::Micron);
    CHECK_FALSE(dock->isHidden());
}

TEST_CASE("the NomadNet View is shown on a page as it was on the last one, in the next window too",
          "[app][target][micron]") {
    DefaultTarget restore;
    REQUIRE(bwtest::resetScratchSettings());
    setDefaultTargetSetting(Target::Micron);
    {
        // closed on a page, and the window closed off one
        MainWindow w;
        w.show();
        REQUIRE(w.document()->target() == Target::Micron);
        REQUIRE_FALSE(w.nomadnetViewDock()->isHidden());
        w.nomadnetViewDock()->toggleViewAction()->trigger();
        w.document()->setTarget(Target::Ansi);
        w.document()->undoStack()->setClean();
        REQUIRE(w.close());
    }
    {
        MainWindow w;
        w.show();
        QAction* toggle = w.nomadnetViewDock()->toggleViewAction();
        CHECK(w.nomadnetViewDock()->isHidden());
        CHECK(toggle->isEnabled());
        toggle->trigger();
        CHECK_FALSE(w.nomadnetViewDock()->isHidden());
        w.document()->setTarget(Target::Irc);
        w.document()->undoStack()->setClean();
        REQUIRE(w.close());
    }
    {
        MainWindow w;
        w.show();
        CHECK_FALSE(w.nomadnetViewDock()->isHidden());
        REQUIRE(w.close());
    }
    // an ANSI first document hides it, and a page shows it
    setDefaultTargetSetting(Target::Ansi);
    {
        MainWindow w;
        w.show();
        CHECK(w.nomadnetViewDock()->isHidden());
        CHECK_FALSE(w.nomadnetViewDock()->toggleViewAction()->isEnabled());
        w.document()->setTarget(Target::Micron);
        CHECK_FALSE(w.nomadnetViewDock()->isHidden());
        CHECK(w.nomadnetViewDock()->toggleViewAction()->isEnabled());
    }
    bwtest::resetScratchSettings();
}

TEST_CASE("Snap to Micron Colours snaps the selection or the layer as one undo step", "[app][target][micron][snap]") {
    MainWindow w;
    Document* d = w.document();
    QAction* snap = act(w, "snapMicronColours");
    // a row brought over from IRC: mIRC 64 (#ff5959) on mIRC 92 (#4d4d4d),
    // a twelve-bit red, and the 16
    project::Project p;
    p.layers = LayerStack(4, 2);
    Layer l;
    l.cells = Canvas(4, 2);
    for (int x = 0; x < 4; ++x) {
        Cell& c = l.cells.at(x, 0);
        c.ch = U'A';
        c.fg = Color::fromRgb({0xff, 0x59, 0x59});
        c.bg = Color::fromRgb({0x4d, 0x4d, 0x4d});
    }
    l.cells.at(3, 0).fg = Color::fromRgb({0xff, 0x00, 0x00});
    l.cells.at(3, 0).bg = Color::indexed(1);
    p.layers.add(std::move(l));
    d->replace(p, QStringLiteral("irc.bwp"), FileForm::ProjectZip);
    const Canvas before = d->canvas();
    const Color fg = Color::fromRgb(micron::twelveBit(15, 5, 5)), bg = Color::fromRgb(micron::twelveBit(5, 5, 5));

    // not under ANSI or IRC
    CHECK_FALSE(snap->isEnabled());
    d->setTarget(Target::Irc);
    CHECK_FALSE(snap->isEnabled());
    d->setTarget(Target::Micron);
    REQUIRE(snap->isEnabled());
    const int steps = d->undoStack()->count();

    // the selection only
    w.canvasView()->setSelection(Selection(CellRect{1, 0, 2, 2}));
    snap->trigger();
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(d->undoStack()->undoText() == QStringLiteral("Snap to Micron Colours"));
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Snapped to Micron colours: 2 cells changed"));
    CHECK(d->canvas().at(0, 0).fg == before.at(0, 0).fg);
    CHECK(d->canvas().at(1, 0).fg == fg);
    CHECK(d->canvas().at(2, 0).bg == bg);
    CHECK(d->canvas().at(1, 0).ch == Glyph(U'A'));
    CHECK(identical(d->canvas().at(3, 0), before.at(3, 0)));  // twelve-bit and indexed: kept
    d->undoStack()->undo();
    CHECK(d->canvas() == before);
    CHECK(d->target() == Target::Micron);

    // no selection: the layer; then nothing is left
    w.canvasView()->setSelection(Selection());
    snap->trigger();
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Snapped to Micron colours: 3 cells changed"));
    for (int x = 0; x < 3; ++x) {
        CHECK(d->canvas().at(x, 0).fg == fg);
        CHECK(d->canvas().at(x, 0).bg == bg);
    }
    snap->trigger();
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(w.statusBar()->currentMessage().startsWith(QStringLiteral("Nothing snapped: ")));
    d->undoStack()->undo();
    CHECK(d->canvas() == before);
    d->undoStack()->redo();
    CHECK(d->canvas().at(0, 0).fg == fg);

    // a locked layer is left, and says why
    d->undoStack()->undo();
    LayerProperties locked = d->active()->props;
    locked.locked = true;
    QString error;
    REQUIRE(d->setLayerProperties(d->activeLayer(), locked, QStringLiteral("Lock")));
    CHECK(d->snapToMicronColours({}, &error) == 0);
    CHECK(error == QStringLiteral("the layer is locked"));
}

TEST_CASE("Snap to IRC 16 Colours is enabled under IRC and is one undo step", "[app][target][irc][snap]") {
    MainWindow w;
    Document* d = w.document();
    QAction* snap = act(w, "snapIrc16Colours");
    project::Project p;
    p.layers = LayerStack(3, 1);
    Layer l;
    l.cells = Canvas(3, 1);
    for (int x = 0; x < 3; ++x) {
        Cell& c = l.cells.at(x, 0);
        c.ch = U'A';
        c.fg = Color::fromRgb({0xff, 0x59, 0x59});
        c.bg = Color::indexed(1);
    }
    l.cells.at(2, 0).fg = Color::indexed(4);
    p.layers.add(std::move(l));
    d->replace(p, QStringLiteral("irc.bwp"), FileForm::ProjectZip);
    const Canvas before = d->canvas();

    CHECK_FALSE(snap->isEnabled());  // ANSI
    d->setTarget(Target::Micron);
    CHECK_FALSE(snap->isEnabled());
    d->setTarget(Target::Irc);
    REQUIRE(snap->isEnabled());
    CHECK(d->ircColours() == IrcColours::Mirc99);  // enabled without IRC in 16 Colours
    const int steps = d->undoStack()->count();

    snap->trigger();
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(d->undoStack()->undoText() == QStringLiteral("Snap to IRC 16 Colours"));
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Snapped to IRC 16 colours: 2 cells changed"));
    CHECK(d->canvas().at(0, 0).fg == irc::fold16(before.at(0, 0).fg));
    CHECK(d->canvas().at(0, 0).fg.isIndexed());
    CHECK(d->canvas().at(2, 0).fg == Color::indexed(4));

    snap->trigger();  // nothing left: no second step
    CHECK(d->undoStack()->count() == steps + 1);
    CHECK(w.statusBar()->currentMessage().startsWith(QStringLiteral("Nothing snapped: ")));
    d->undoStack()->undo();
    CHECK(d->canvas() == before);
}

TEST_CASE("Snap to IRC 16 Colours: a selection, the lint and the export bytes", "[app][target][irc][snap]") {
    for (const bool ice : {true, false}) {
        CAPTURE(ice);
        MainWindow w;
        Document* d = w.document();
        QAction* snap = act(w, "snapIrc16Colours");
        project::Project p;
        p.layers = LayerStack(4, 1);
        Layer l;
        l.cells = Canvas(4, 1);
        const std::uint32_t bgs[4] = {irc::kMircRgb[64], 0x5555FF, 0xFFFF55, 0x123456};
        for (int x = 0; x < 4; ++x) {
            Cell& c = l.cells.at(x, 0);
            c.ch = U'A';
            c.fg = Color::fromRgb({0xff, 0x59, 0x59});
            c.bg = Color::fromRgb({std::uint8_t(bgs[x] >> 16), std::uint8_t(bgs[x] >> 8), std::uint8_t(bgs[x])});
        }
        p.layers.add(std::move(l));
        d->replace(p, QStringLiteral("irc.bwp"), FileForm::ProjectZip);
        d->setIce(ice);
        REQUIRE(d->format().ice == ice);
        REQUIRE(d->setTarget(Target::Irc));
        REQUIRE(d->setIrcColours(IrcColours::Mirc16));
        const Canvas before = d->canvas();
        const auto sent = [&](const Canvas& cv) {
            const Canvas out = irc::sentCanvas(cv, ice, Target::Irc, IrcColours::Mirc16);
            return irc::encodeRow(std::span<const Cell>(&out.at(0, 0), 4));
        };
        const auto folds = [&](const Canvas& cv) {
            lint::RuleOptions o;
            o.ice = ice;
            o.target = Target::Irc;
            o.colours = IrcColours::Mirc16;
            const auto f = lint::checkRules(cv, o);
            return std::count_if(f.begin(), f.end(),
                                 [](const lint::Finding& x) { return x.kind == lint::Finding::Kind::IrcFold; });
        };
        const std::string direct = sent(before);
        CHECK(folds(before) > 0);

        // the selection only
        w.canvasView()->setSelection(Selection(CellRect{1, 0, 1, 1}));
        snap->trigger();
        CHECK(d->canvas().at(0, 0) == before.at(0, 0));
        CHECK(d->canvas().at(1, 0) != before.at(1, 0));
        CHECK(d->canvas().at(2, 0) == before.at(2, 0));
        CHECK(d->canvas().at(3, 0) == before.at(3, 0));
        d->undoStack()->undo();
        CHECK(d->canvas() == before);

        // the layer: no finding left, and the export sends what it sent
        w.canvasView()->setSelection(Selection());
        snap->trigger();
        CHECK(d->canvas() != before);
        CHECK(folds(d->canvas()) == 0);
        CHECK(sent(d->canvas()) == direct);
    }
}

TEST_CASE("NomadNet View follows undo of a target switch and a palette change", "[app][target][micron]") {
    MainWindow w;
    w.resize(1200, 800);
    w.show();
    Document* doc = w.document();
    QDockWidget* dock = w.nomadnetViewDock();
    NomadNetViewDock* view = w.nomadnetViewWidget();
    QAction* toggle = dock->toggleViewAction();
    REQUIRE(doc->setTarget(Target::Micron));
    REQUIRE_FALSE(dock->isHidden());
    doc->undoStack()->undo();
    CHECK(doc->target() == Target::Ansi);
    CHECK(dock->isHidden());
    CHECK_FALSE(toggle->isEnabled());
    doc->undoStack()->redo();
    CHECK(doc->target() == Target::Micron);
    CHECK_FALSE(dock->isHidden());
    CHECK(toggle->isEnabled());
    Cell c;
    c.ch = U'A';
    c.fg = Color::indexed(1);
    c.bg = Color::indexed(0);
    REQUIRE(doc->edit(CellEdit{{CellChange{0, 0, doc->canvas().at(0, 0), c}}}));
    dock->raise();
    REQUIRE(waitFor([&] { return view->shown() && !view->stale(); }));
    Palette p = kPalette;
    p[1] = Rgb{0xff, 0xff, 0x00};
    REQUIRE(doc->setPalette(p, QStringLiteral("Palette")));
    REQUIRE(waitFor([&] { return !view->stale(); }));
    CHECK(view->view().at(0, 0).fg == Color::fromRgb({0xff, 0xff, 0x00}));
    CHECK(view->view() == nomadnet::view256(doc->canvas(), doc->palette(), doc->ansi().ice));
}
