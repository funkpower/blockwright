// The start screen (#206, PLAN §11) and the recent list behind it and File >
// Open Recent: when it shows, the logo and its fallback, New, Open, Recent,
// Esc and "Show at startup".

#include "util.h"

#include "blockwright/ansi.h"
#include "blockwright/render.h"
#include "blockwright/sauce.h"
#include "blockwright/version.h"

#include "canvas_view.h"
#include "document.h"
#include "file_open.h"
#include "main_window.h"
#include "preferences.h"
#include "recent_files.h"
#include "scratch_settings.h"
#include "settings.h"
#include "start_screen.h"
#include "branding.h"
#include "system_input.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileOpenEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QPointer>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>

#include <utility>

using namespace bw;

namespace {

StartScreen* startScreenOf(MainWindow& w) { return w.findChild<StartScreen*>(); }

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

} // namespace

TEST_CASE("File > Start Screen asks to save a modified document first, as New does", "[start-screen]") {
    MainWindow w;
    w.show();
    QAction* again = w.findChild<QAction*>(QStringLiteral("startScreen"));
    REQUIRE(again);
    CHECK(again->text() == QStringLiteral("Star&t Screen..."));
    QString error;
    REQUIRE(w.newCanvas(QSize(30, 10), true, &error));
    QKeyEvent press(QEvent::KeyPress, Qt::Key_X, Qt::NoModifier, QStringLiteral("x"));
    QApplication::sendEvent(w.canvasView(), &press);
    REQUIRE(w.document()->isModified());
    bool asked = false;
    SECTION("Cancel keeps the document and shows no screen") {
        answer(&w, QMessageBox::Cancel, &asked);
        again->trigger();
        CHECK(asked);
        CHECK(w.document()->isModified());
        CHECK(w.document()->canvas().width() == 30);
        CHECK_FALSE(startScreenOf(w));
    }
    SECTION("Discard starts over with the screen over a new canvas") {
        answer(&w, QMessageBox::Discard, &asked);
        again->trigger();
        CHECK(asked);
        CHECK_FALSE(w.document()->isModified());
        CHECK(w.document()->canvas().width() == 80);
        StartScreen* s = startScreenOf(w);
        REQUIRE(s);
        CHECK(s->isVisible());
    }
}
