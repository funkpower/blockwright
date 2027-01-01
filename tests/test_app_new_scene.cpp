// File > New from Scene… headless (PLAN §12, Scene Starter): the menu item,
// the dialog, the untitled document it opens, Cancel, and the refusal while
// a generator runs. main() is in test_app.cpp.

#include "util.h"
#include "system_input.h"

#include "document.h"
#include "generator_form.h"
#include "generator_runner.h"
#include "irc_meter.h"
#include "layers_dock.h"
#include "main_window.h"
#include "message_box.h"
#include "new_scene_dialog.h"

#include "blockwright/ansi.h"
#include "blockwright/generator.h"
#include "blockwright/prefab.h"
#include "blockwright/project.h"
#include "blockwright/scene_starter.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QAbstractButton>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QKeySequence>
#include <QLabel>
#include <QElapsedTimer>
#include <QFile>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QStatusBar>
#include <QTimer>

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace bw;
namespace fs = std::filesystem;

namespace {

// Sets the CLI a smart prefab's layer runs, as the app's main does with the
// one it ships.
struct BundledCli {
    fs::path old = generator::bundledCli();
    BundledCli() { generator::setBundledCli(fs::path(QFile::encodeName(QStringLiteral(BW_CLI)).toStdString())); }
    ~BundledCli() { generator::setBundledCli(old); }
};

QAction* newScene(MainWindow& w) {
    auto* a = w.findChild<QAction*>(QStringLiteral("newScene"));
    REQUIRE(a);
    return a;
}

// Triggers File > New from Scene…, runs `fill` on the dialog it opens and
// presses `button`; every other box that shows is recorded and rejected.
struct Run {
    int dialogs = 0;
    int boxes = 0;
    QStringList texts;
};

Run runScene(MainWindow& w, const std::function<void(NewSceneDialog*)>& fill,
             QDialogButtonBox::StandardButton button = QDialogButtonBox::Ok,
             QMessageBox::StandardButton trustAnswer = QMessageBox::No) {
    Run run;
    QTimer answer;
    answer.setInterval(10);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        QWidget* modal = QApplication::activeModalWidget();
        if (!modal || !modal->isVisible())
            return;
        if (auto* d = qobject_cast<NewSceneDialog*>(modal)) {
            ++run.dialogs;
            fill(d);
            d->buttons()->button(button)->click();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            ++run.boxes;
            run.texts << boxTitle(box) + QStringLiteral(": ") + boxText(box);
            if (box->objectName() == QStringLiteral("trustGenerators") && trustAnswer == QMessageBox::Yes)
                box->button(QMessageBox::Yes)->click();
            else
                box->reject();
        }
    });
    answer.start();
    newScene(w)->trigger();
    answer.stop();
    return run;
}

} // namespace

TEST_CASE("a window with edits asks to save after OK, and No to saving keeps them", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    Document& d = *w.document();
    d.markUnsaved();
    // Cancel asks nothing
    CHECK(runScene(w, [](NewSceneDialog*) {}, QDialogButtonBox::Cancel).boxes == 0);
    // OK asks about the unsaved edits; Cancel there changes nothing
    const Run run = runScene(w, [](NewSceneDialog*) {});
    CHECK(run.boxes == 1);
    CHECK(d.layers().size() == 1);
    CHECK(d.isModified());
}
