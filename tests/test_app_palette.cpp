// Palette swaps and remaps in the editor (#497, PLAN §8, Palettes): the
// canvas, the palette dock and the 1x preview draw the document's palette;
// Colours > Palette, Edit Palette..., Fit to Palette and Remap Colours...
// are one undo step each; a project keeps the palette, an .ans save reports
// it lost. main() is in test_app.cpp.

#include "util.h"

#include "blockwright/canvas_renderer.h"
#include "blockwright/project.h"
#include "blockwright/text_source.h"
#include "blockwright/text_style.h"
#include "blockwright/render.h"
#include "blockwright/xbin.h"

#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "palette_dialogs.h"
#include "palette_widget.h"
#include "shown_palette.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QComboBox>
#include <QIcon>
#include <QMenu>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include "undo_stack.h"

#include <functional>

using namespace bw;

namespace {

Cell cell(std::uint8_t fg, std::uint8_t bg, char32_t ch = U'A') {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

void put(Document* d, int x, int y, Cell c) {
    CellEdit e;
    e.changes.push_back({x, y, d->layerCanvas().at(x, y), c});
    REQUIRE(d->edit(e));
}

} // namespace

TEST_CASE("a project keeps the palette; an .ans save drops it from the document", "[app][palette][project]") {
    QTemporaryDir tmp;
    const QString bwp = tmp.filePath(QStringLiteral("p.bwp"));
    QString error;
    Palette xterm = palettePreset("xterm")->colours;
    {
        MainWindow w;
        Document* d = w.document();
        put(d, 0, 0, cell(4, 1));
        REQUIRE(d->setPalette(xterm, QStringLiteral("Palette")));
        REQUIRE(d->saveProject(bwp, FileForm::ProjectZip, &error));
        CHECK(d->palette() == xterm);  // a project keeps it
    }
    MainWindow w;
    Document* d = w.document();
    REQUIRE(w.openFile(bwp, &error));
    CHECK(d->palette() == xterm);
    CHECK(w.renderer().palette() == xterm);
    // a flat document saved as .ans no longer has it
    d->clear();
    put(d, 0, 0, cell(4, 1));
    REQUIRE(d->setPalette(xterm, QStringLiteral("Palette")));
    const QString ans = tmp.filePath(QStringLiteral("p.ans"));
    const AnsiOutput out = d->encode(ArtFormat::Ansi);
    CHECK(out.paletteDropped);
    REQUIRE(d->save(ans, out, &error));
    CHECK_FALSE(d->ansi().palette);
    CHECK(w.renderer().palette() == kPalette);
}
