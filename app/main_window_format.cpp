// The MainWindow parts for the document format: File > SAUCE..., the
// View menu's iCE colours and letter-spacing toggles, Format > Canvas
// Size..., Format > Target, the Colours menu's palette items, and Edit >
// Preferences... (the fonts folder TheDraw faces come from, the target new
// documents take).

#include "main_window.h"

#include "canvas_size_dialog.h"
#include "canvas_view.h"
#include "message_box.h"
#include "micron_colour_dialog.h"
#include "palette_dialogs.h"
#include "palette_widget.h"
#include "shown_palette.h"
#include "plural.h"
#include "library_dock.h"
#include "preferences.h"
#include "shortcut_settings.h"
#include "sauce_dialog.h"

#include "blockwright/regular_file.h"

#include <QAction>
#include <QActionGroup>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

#include <filesystem>
#include <stdexcept>

namespace bw {

void MainWindow::createFormatActions(QMenu* view) {
    view->addSeparator();
    iceAction_ = view->addAction(tr("i&CE Colours"));
    iceAction_->setObjectName(QStringLiteral("iceColours"));
    iceAction_->setCheckable(true);
    iceAction_->setStatusTip(tr("Bright backgrounds as 16 colours; off, they blink on the dark colour"));
    iceAction_->setToolTip(iceAction_->statusTip());
    connect(iceAction_, &QAction::triggered, this, &MainWindow::setIceColours);
    ninePxAction_ = view->addAction(tr("&9 px Letter Spacing"));
    ninePxAction_->setObjectName(QStringLiteral("ninePx"));
    ninePxAction_->setCheckable(true);
    ninePxAction_->setStatusTip(tr("9 px cells, line-drawing glyphs 0xC0-0xDF joined as on VGA; off, 8 px"));
    ninePxAction_->setToolTip(ninePxAction_->statusTip());
    connect(ninePxAction_, &QAction::triggered, this, &MainWindow::setNinePx);
    syncFormatActions();
}

void MainWindow::createTargetActions(QMenu* format) {
    // No key of its own: Photoshop's Ctrl+Alt+C is AltGr+C on Windows, which
    // types (PLAN §4, keyboard mode), and Preferences > Shortcuts can give
    // it one.
    QAction* size = format->addAction(tr("Canvas &Size..."), this, &MainWindow::canvasSize);
    size->setObjectName(QStringLiteral("canvasSize"));
    size->setStatusTip(tr("Make the canvas another size, keeping it at a side, a corner or the centre"));
    size->setToolTip(size->statusTip());
    // enabled while something is selected or floating (as Edit's selection
    // items are); no key of its own, as Canvas Size
    cropAction_ = format->addAction(tr("&Crop to Selection"), this, &MainWindow::cropToSelection);
    cropAction_->setObjectName(QStringLiteral("cropToSelection"));
    cropAction_->setStatusTip(tr("Make the canvas the selection's rectangle, cutting away the rest"));
    cropAction_->setToolTip(cropAction_->statusTip());
    cropAction_->setEnabled(false);
    // always enabled: whether an edge is blank is found when chosen, and the
    // status bar says when there is nothing to trim
    QAction* trim = format->addAction(tr("T&rim"), this, &MainWindow::trim);
    trim->setObjectName(QStringLiteral("trim"));
    trim->setStatusTip(tr("Cut the blank rows and columns from every edge of the canvas"));
    trim->setToolTip(trim->statusTip());
    format->addSeparator();
    QMenu* target = format->addMenu(tr("&Target"));
    target->setObjectName(QStringLiteral("targetMenu"));
    auto* group = new QActionGroup(this);
    const auto add = [&](const QString& text, const char* name, Target t, const QString& tip) {
        QAction* a = target->addAction(text);
        a->setObjectName(QString::fromLatin1(name));
        a->setCheckable(true);
        a->setStatusTip(tip);
        a->setToolTip(tip);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, t] { doc_.setTarget(t); });
        return a;
    };
    ansiTargetAction_ = add(tr("&ANSI (.ans)"), "targetAnsi", Target::Ansi,
                            tr("The 16 colours and the glyphs an .ans holds"));
    ircTargetAction_ = add(tr("&IRC"), "targetIrc", Target::Irc,
                           tr("mIRC's 99 colours; saving as .ans, XBIN or BIN reports what it can't hold"));
    micronTargetAction_ = add(tr("&Micron (NomadNet)"), "targetMicron", Target::Micron,
                              tr("A NomadNet page: mIRC's 99 colours and any of the 4096 a Micron code writes"));
    // IRC in 16 colours (#496): a document setting beside the target, for
    // clients without mIRC's extended 16-98; it does nothing under the
    // other targets, so it is enabled under IRC only.
    target->addSeparator();
    ircColours16Action_ = target->addAction(tr("IRC in &16 Colours"));
    ircColours16Action_->setObjectName(QStringLiteral("ircColours16"));
    ircColours16Action_->setCheckable(true);
    ircColours16Action_->setStatusTip(
        tr("Send only mIRC colours 0-15, for clients without 16-98: the palette offers the 16 and IRC text sends "
           "any other colour as the nearest of them"));
    ircColours16Action_->setToolTip(ircColours16Action_->statusTip());
    connect(ircColours16Action_, &QAction::triggered, this,
            [this](bool on) { doc_.setIrcColours(on ? IrcColours::Mirc16 : IrcColours::Mirc99); });
    updateTarget();
}

void MainWindow::updateTarget() {
    const Target t = doc_.target();
    const IrcColours colours = doc_.ircColours();
    if (targetLabel_)
        targetLabel_->setText(doc_.sentIrcColours() == IrcColours::Mirc16 ? tr("IRC 16") : targetDisplayName(t));
    if (ansiTargetAction_) {
        ansiTargetAction_->setChecked(t == Target::Ansi);
        ircTargetAction_->setChecked(t == Target::Irc);
        micronTargetAction_->setChecked(t == Target::Micron);
    }
    if (ircColours16Action_) {
        ircColours16Action_->setChecked(colours == IrcColours::Mirc16);
        ircColours16Action_->setEnabled(t == Target::Irc);
    }
    if (pickForegroundAction_) {
        pickForegroundAction_->setEnabled(t == Target::Micron);
        pickBackgroundAction_->setEnabled(t == Target::Micron);
        snapMicronAction_->setEnabled(t == Target::Micron);
    }
    if (snapIrc16Action_)
        snapIrc16Action_->setEnabled(t == Target::Irc);
    if (palette_)
        palette_->setTarget(t, colours);
    if (formatBar_)
        formatBar_->setVisible(richTarget(t));
    // the NomadNet View is a page's: shown under Micron as it was when the
    // document last left Micron, hidden with its toggle disabled otherwise
    if (nomadnetViewDock_) {
        QAction* toggle = nomadnetViewDock_->toggleViewAction();
        const bool micron = t == Target::Micron;
        if (micron && !toggle->isEnabled())
            nomadnetViewDock_->setVisible(nomadnetViewWanted_);
        else if (!micron && toggle->isEnabled()) {
            nomadnetViewWanted_ = !nomadnetViewDock_->isHidden();
            nomadnetViewDock_->hide();
        }
        toggle->setEnabled(micron);
    }
    // the canvas draws a cell as the page shows it (PLAN §17)
    renderer_.setRgbBackgroundsKept(t == Target::Micron);
    if (view_)
        view_->update();
}

std::uint8_t MainWindow::formatBit(const QAction* a) const {
    static constexpr std::uint8_t bits[] = {attr::Bold, attr::Italic, attr::Underline};
    for (std::size_t i = 0; i < formatActions_.size(); ++i)
        if (formatActions_[i] == a)
            return bits[i];
    return 0;
}

void MainWindow::stepColour(bool foreground, int step) {
    const Target t = doc_.target();
    const int n = swatchCount(t, doc_.ircColours());
    const Color& c = foreground ? view_->pen().fg : view_->pen().bg;
    const int at = swatchOf(c, t, doc_.ircColours());
    // a picked colour no swatch shows steps to the first or the last
    const int next = at < 0 ? (step > 0 ? 0 : n - 1) : ((at % n) + step + n) % n;
    if (foreground)
        view_->setForeground(next);
    else
        view_->setBackground(next);
}

void MainWindow::pickMicronColour(bool foreground) {
    if (doc_.target() != Target::Micron)
        return;
    Pen pen = view_->pen();
    Color& c = foreground ? pen.fg : pen.bg;
    // an indexed pen as the page writes it: in the document's palette
    const Rgb was = c.isIndexed() ? doc_.ansi().palette.value_or(kPalette)[c.index & 15] : c.rgb;
    MicronColourDialog dialog(was, foreground ? tr("Foreground Colour") : tr("Background Colour"), this);
    const auto opened = dialog.digits();
    // OK with the digits it opened on keeps the pen as it was, indexed or not
    if (dialog.exec() != QDialog::Accepted || dialog.digits() == opened)
        return;
    c = Color::fromRgb(dialog.colour());
    view_->setPen(pen);
}

void MainWindow::snapToMicronColours() {
    if (doc_.target() != Target::Micron)
        return;
    view_->finishTool();
    QString error;
    const int n = doc_.snapToMicronColours(view_->selection().bounds(), &error);
    if (!n) {
        statusBar()->showMessage(tr("Nothing snapped: %1").arg(error), 5000);
        return;
    }
    statusBar()->showMessage(plural(n, tr("Snapped to Micron colours: %n cell changed"),
                                    tr("Snapped to Micron colours: %n cells changed")),
                             5000);
}

void MainWindow::snapToIrc16Colours() {
    if (doc_.target() != Target::Irc)
        return;
    view_->finishTool();
    QString error;
    const int n = doc_.snapToIrc16Colours(view_->selection().bounds(), &error);
    if (!n) {
        statusBar()->showMessage(tr("Nothing snapped: %1").arg(error), 5000);
        return;
    }
    statusBar()->showMessage(plural(n, tr("Snapped to IRC 16 colours: %n cell changed"),
                                    tr("Snapped to IRC 16 colours: %n cells changed")),
                             5000);
}

void MainWindow::createPaletteActions(QMenu* colours) {
    QMenu* palette = colours->addMenu(tr("&Palette"));
    palette->setObjectName(QStringLiteral("paletteMenu"));
    QMenu* fit = new QMenu(tr("&Fit to Palette"), colours);
    fit->setObjectName(QStringLiteral("fitPaletteMenu"));
    for (const PalettePreset& p : palettePresets()) {
        const QString name = QString::fromLatin1(p.name.data(), qsizetype(p.name.size()));
        const QString title = QString::fromUtf8(p.title.data(), qsizetype(p.title.size()));
        const std::optional<Palette> pal = p.colours == kPalette ? std::nullopt : std::optional<Palette>(p.colours);
        QAction* a = palette->addAction(title, this, [this, pal] { doc_.setPalette(pal, tr("Palette")); });
        a->setObjectName(QStringLiteral("palette_") + name);
        a->setStatusTip(tr("Show the piece in the %1 colours; the cells keep their colour numbers").arg(title));
        a = fit->addAction(title, this, [this, pal, title] { fitToPalette(pal, title); });
        a->setObjectName(QStringLiteral("fitPalette_") + name);
        a->setStatusTip(
            tr("Change the palette to the %1 colours and each cell to the nearest of them, so it looks the same")
                .arg(title));
    }
    palette->addSeparator();
    QAction* a = palette->addAction(tr("From &File..."), this, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Palette from File"), QString(),
            tr("Palettes (*.xb *.gpl *.pal *.hex *.txt);;All files (*)"));
        QString error;
        if (!path.isEmpty() && !loadPaletteFile(path, &error))
            warning(this, tr("Palette from File"), tr("Could not read %1: %2").arg(QDir::toNativeSeparators(path), error));
    });
    a->setObjectName(QStringLiteral("paletteFromFile"));
    a->setStatusTip(tr("Take the palette of an XBIN, or a GIMP, JASC or hex palette file of 16 colours"));
    a = colours->addAction(tr("&Edit Palette..."), this, &MainWindow::editPalette);
    a->setObjectName(QStringLiteral("editPalette"));
    a->setStatusTip(tr("Change the colour of any of the 16 palette entries"));
    colours->addMenu(fit);
    a = colours->addAction(tr("&Remap Colours..."), this, &MainWindow::remapColours);
    a->setObjectName(QStringLiteral("remapColours"));
    a->setStatusTip(tr("Change which palette colour the cells use: swap two, or move any to another"));
}

bool MainWindow::loadPaletteFile(const QString& path, QString* error) {
    std::string bytes;
    try {
        bytes = readRegular(std::filesystem::path(QFile::encodeName(path).toStdString()), project::kMaxEntryBytes);
    } catch (const RegularFileError& e) {
        *error = Document::readError(path, e);
        return false;
    }
    std::string why;
    int colours = 0;
    const std::optional<Palette> p = readPaletteFile(QFile::encodeName(path).toStdString(), bytes, &why, &colours);
    if (!p) {
        *error = QString::fromStdString(why);
        return false;
    }
    doc_.setPalette(*p, tr("Palette"));
    statusBar()->showMessage(colours > 16 ? tr("Palette from %1: its first 16 of %2 colours")
                                                .arg(QFileInfo(path).fileName())
                                                .arg(colours)
                                          : tr("Palette from %1").arg(QFileInfo(path).fileName()),
                             5000);
    return true;
}

void MainWindow::editPalette() {
    PaletteEditDialog dialog(doc_.palette(), this);
    if (dialog.exec() == QDialog::Accepted)
        doc_.setPalette(dialog.palette(), tr("Edit Palette"));
}

void MainWindow::remapColours() {
    const Selection& sel = view_->selection();
    RemapDialog dialog(doc_.palette(), !sel.empty(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    view_->finishTool();
    QString error;
    int skipped = 0, styles = 0;
    const int n = doc_.remapColours(dialog.map(), dialog.scope(), sel.bounds(), &error, &skipped, &styles);
    if (!n && !styles) {
        statusBar()->showMessage(tr("Nothing remapped: %1").arg(error), 5000);
        return;
    }
    QString msg = n ? plural(n, tr("%n cell remapped"), tr("%n cells remapped")) : QString();
    if (styles) {
        const QString st = plural(styles, tr("%n layer style remapped"), tr("%n layer styles remapped"));
        msg = msg.isEmpty() ? st : tr("%1; %2").arg(msg, st);
    }
    if (skipped)
        msg += tr("; %1 left as they are (live text and generators draw their own)")
                   .arg(plural(skipped, tr("%n layer"), tr("%n layers")));
    statusBar()->showMessage(msg, 5000);
}

void MainWindow::fitToPalette(const std::optional<Palette>& palette, const QString& name) {
    view_->finishTool();
    int lost = 0, skipped = 0;
    if (!doc_.fitToPalette(palette, &lost, &skipped)) {
        statusBar()->showMessage(tr("The piece is already in the %1 colours").arg(name), 5000);
        return;
    }
    QString msg = lost ? plural(lost, tr("Fitted to %1: %n cell shows another colour"),
                                tr("Fitted to %1: %n cells show another colour"))
                             .arg(name)
                       : tr("Fitted to %1: every cell looks as it did").arg(name);
    if (skipped)
        msg += tr("; %1 left as they are").arg(plural(skipped, tr("%n layer"), tr("%n layers")));
    statusBar()->showMessage(msg, 8000);
}

bool MainWindow::syncFont() {
    const QSize was = renderer_.cellSize();
    const std::optional<FileFont>& f = doc_.ansi().font;
    try {
        if (!f) {
            renderer_.setFont(vgaFont());
            fileFont_.reset();
        } else if (!fileFont_ || !(*fileFont_ == *f)) {
            auto next = std::make_unique<FileFont>(*f);
            renderer_.setFont(fileFont(*next));
            fileFont_ = std::move(next);
        }
    } catch (const std::exception&) {
        // too large in the file's font; the VGA one, 16 px, is what the
        // canvas was checked at
        try {
            renderer_.setFont(vgaFont());
        } catch (const std::exception&) {
        }
        fileFont_.reset();
        statusBar()->showMessage(tr("The file's own font would make the canvas too large to show; it is drawn in "
                                    "the IBM VGA font"),
                                 8000);
    }
    return renderer_.cellSize() != was;
}

void MainWindow::paletteChanged() {
    renderer_.setPalette(doc_.palette());
    ShownPalette::instance().set(doc_.palette());
    if (palette_)
        palette_->setColours(doc_.palette());
    // the renderer marked every cell dirty; nothing moved or changed size
    view_->update();
    preview_->update();
}

void MainWindow::syncFormatActions() {
    // The Library shows a style that needs iCE disabled while it is off.
    if (library_)
        library_->setIceColours(doc_.ansi().ice);
    if (!iceAction_)
        return;
    iceAction_->setChecked(doc_.ansi().ice);
    ninePxAction_->setChecked(glyphWidth(doc_.ansi()) == 9);
}

void MainWindow::editSauce() {
    Sauce shown = doc_.ansi().sauce.value_or(Sauce::fresh(doc_.canvas().width(), doc_.canvas().height()));
    SauceDialog dialog(shown, this);
    if (dialog.exec() == QDialog::Accepted && dialog.problem().isEmpty())
        doc_.setSauceFields(dialog.fields());
}

void MainWindow::editPreferences() {
    // scanned afresh, so OK on the same folder picks up fonts added since
    PreferencesDialog dialog(fontsFolderSetting(), nullptr, this);
    auto* keys = new ShortcutsEditor(this);
    dialog.addPage(keys, tr("Shortcuts"));
    if (dialog.exec() != QDialog::Accepted)
        return;
    keys->apply();
    setDefaultTargetSetting(dialog.defaultTarget());
    if (dialog.fontsFolderChanged())
        setFontsFolderSetting(dialog.fontsFolder());
    doc_.scanFontsFolder(dialog.fontsFolder());
}

void MainWindow::setIceColours(bool on) {
    doc_.setIce(on);
    syncFormatActions();
}

void MainWindow::setNinePx(bool on) {
    if (on && glyphWidth(doc_.ansi()) != 9) {
        // A canvas that fits at 8 px can be too large at 9: try it first, so
        // the document only changes if it can be shown.
        try {
            renderer_.setCanvas(&doc_.canvas(), 9);
        } catch (const std::exception&) {
            statusBar()->showMessage(tr("The canvas is too large to display at 9 px"), 5000);
            syncFormatActions();
            return;
        }
    }
    // formatChanged (from the push) sizes the views; if nothing was pushed
    // the renderer still goes back to the document's width
    if (!doc_.setLetterSpacing(on ? 9 : 8))
        formatChanged();
}

void MainWindow::canvasSize() {
    // what the tool holds lands first, so the dialog starts at the size and
    // the step moves what the canvas shows; a float that can't land stops it
    if (const QString why = view_->finishTool(); !why.isEmpty()) {
        statusBar()->showMessage(tr("Canvas size not changed: the floating selection can't land: %1").arg(why), 5000);
        return;
    }
    CanvasSizeDialog dialog(QSize(doc_.canvas().width(), doc_.canvas().height()), this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!resizeCanvas(dialog.canvasSize(), dialog.anchor(), &error))
        bw::warning(this, tr("Canvas Size"), tr("The canvas can't be made that size: %1.").arg(error));
}

void MainWindow::cropToSelection() {
    // a floating paste lands first, so the selection is what it covers
    QString error;
    if (!cropCanvas(&error))
        bw::warning(this, tr("Crop to Selection"), tr("The canvas can't be cropped: %1.").arg(error));
}

bool MainWindow::cropCanvas(QString* error) {
    if (const QString why = view_->finishTool(); !why.isEmpty()) {
        *error = tr("the floating selection can't land: %1").arg(why);
        return false;
    }
    const CellRect rect = cropRect(view_->selection(), doc_.canvas().width(), doc_.canvas().height());
    if (rect.empty()) {
        *error = tr("nothing is selected");
        return false;
    }
    if (const auto problem = canvasSizeProblem(doc_.layers(), rect.width, rect.height)) {
        *error = QString::fromStdString(*problem);
        return false;
    }
    if (rect.width == doc_.canvas().width() && rect.height == doc_.canvas().height())
        return true;
    // as resizeCanvas: the renderer takes the size first
    const int gw = glyphWidth(doc_.ansi());
    const Canvas candidate(rect.width, rect.height);
    try {
        renderer_.setCanvas(&candidate, gw);
    } catch (const std::exception&) {
        renderer_.setCanvas(&doc_.canvas(), gw);
        *error = tr("the canvas is too large to display");
        return false;
    }
    if (!doc_.cropToSelection(view_->selection(), view_->cellCursor(), error)) {
        renderer_.setCanvas(&doc_.canvas(), gw);
        return false;
    }
    return true;
}

void MainWindow::trim() {
    QString why;
    if (trimCanvas(&why))
        statusBar()->showMessage(
            tr("Trimmed to %1 x %2").arg(doc_.canvas().width()).arg(doc_.canvas().height()), 5000);
    else
        statusBar()->showMessage(tr("Nothing to trim: %1").arg(why), 5000);
}

bool MainWindow::trimCanvas(QString* why) {
    // a floating paste lands first, so what it covers counts
    if (const QString held = view_->finishTool(); !held.isEmpty()) {
        *why = tr("the floating selection can't land: %1").arg(held);
        return false;
    }
    // a trim only shrinks the canvas, so the renderer always takes it
    return doc_.trim(view_->selection(), view_->cellCursor(), why);
}

bool MainWindow::resizeCanvas(QSize size, Anchor anchor, QString* error) {
    if (const QString why = view_->finishTool(); !why.isEmpty()) {
        *error = tr("the floating selection can't land: %1").arg(why);
        return false;
    }
    if (const auto problem = canvasSizeProblem(doc_.layers(), size.width(), size.height())) {
        *error = QString::fromStdString(*problem);
        return false;
    }
    if (size == QSize(doc_.canvas().width(), doc_.canvas().height()))
        return true;
    // As newCanvas: the renderer takes the size first, so one too large to
    // display leaves the document as it was; the step's canvasResized
    // points it at the document's canvas.
    const int gw = glyphWidth(doc_.ansi());
    const Canvas candidate(size.width(), size.height());
    try {
        renderer_.setCanvas(&candidate, gw);
    } catch (const std::exception&) {
        renderer_.setCanvas(&doc_.canvas(), gw);
        *error = tr("the canvas is too large to display");
        return false;
    }
    if (!doc_.resizeCanvas(size.width(), size.height(), anchor, view_->selection(), view_->cellCursor(), error)) {
        renderer_.setCanvas(&doc_.canvas(), gw);
        return false;
    }
    return true;
}

void MainWindow::canvasResized() {
    // Letter spacing is an undo step too, so every state an undo or redo
    // comes back to was shown before at its own spacing. Should one still
    // not fit at 9 px it is shown at 8, which every canvas within the
    // limits fits.
    const int gw = glyphWidth(doc_.ansi());
    try {
        renderer_.setCanvas(&doc_.canvas(), gw);
    } catch (const std::exception&) {
        try {
            renderer_.setCanvas(&doc_.canvas(), 8);
            statusBar()->showMessage(tr("The canvas is too large to display at 9 px; shown at 8 px"), 5000);
        } catch (const std::exception&) {
        }
    }
    view_->canvasReset();
    preview_->canvasReset();
    updateStatus();
}

void MainWindow::formatChanged() {
    renderer_.setIceColours(doc_.ansi().ice);
    const int gw = glyphWidth(doc_.ansi());
    if (renderer_.cellSize().width() != gw) {
        // 9 px was tried before the change was pushed, and 8 px is smaller
        // than what is shown, so this fits; if not, the old width stays.
        try {
            renderer_.setCanvas(&doc_.canvas(), gw);
        } catch (const std::exception&) {
        }
    }
    view_->canvasReset();
    preview_->canvasReset();
    syncFormatActions();
    updateStatus();
}

} // namespace bw
