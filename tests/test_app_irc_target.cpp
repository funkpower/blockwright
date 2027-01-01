// Format > Target, the 99-swatch palette and what an IRC document saves
// (#350).

#include "util.h"

#include "canvas_view.h"
#include "document.h"
#include "draw_tools.h"
#include "glyph_bar.h"
#include "irc_meter.h"
#include "main_window.h"
#include "palette_widget.h"
#include "preferences.h"
#include "settings.h"

#include "blockwright/glyph_sets.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/target.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QToolButton>
#include "undo_stack.h"

#include <algorithm>
#include <string>

using namespace bw;

TEST_CASE("Save names the cells whose colour an .ans can't hold", "[app][target]") {
    AnsiOutput out;
    out.coloursQuantised = 1;
    CHECK(out.lossy());
    CHECK(lossDescription(out) ==
          QStringLiteral("1 cell is in a colour the file can't hold, saved as the nearest of the 16"));
    out.coloursQuantised = 3;
    CHECK(lossDescription(out) ==
          QStringLiteral("3 cells are in colours the file can't hold, saved as the nearest of the 16"));

    // a document with an mIRC colour isn't saved as .ans unless told to
    MainWindow w;
    AnsiDocument d;
    d.canvas = Canvas(4, 2);
    d.canvas.at(0, 0).ch = U'X';
    d.canvas.at(0, 0).fg = swatchColor(77);
    w.document()->replace(d, QString());
    w.document()->setTarget(Target::Irc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("rgb.ans"));
    QString error;
    CHECK_FALSE(w.saveFile(path, &error));
    CHECK(error.contains(QStringLiteral("nearest of the 16")));
    CHECK(w.saveFile(path, &error, true));
}
