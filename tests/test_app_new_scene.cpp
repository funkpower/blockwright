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

template <typename F>
bool waitFor(F done, int ms = 10000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

QAction* newScene(MainWindow& w) {
    auto* a = w.findChild<QAction*>(QStringLiteral("newScene"));
    REQUIRE(a);
    return a;
}

std::vector<std::string> layerNames(const Document& d) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < d.layers().size(); ++i)
        out.push_back(d.layers()[i].props.name);
    return out;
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

TEST_CASE("File > New from Scene... sits beside Open Scene...", "[new-scene]") {
    MainWindow w;
    QAction* a = newScene(w);
    CHECK(a->text() == QStringLiteral("New from Sc&ene..."));
    QMenu* file = nullptr;
    for (QAction* m : w.menuBar()->actions())
        if (m->menu() && m->text().remove(QLatin1Char('&')) == QStringLiteral("File"))
            file = m->menu();
    REQUIRE(file);
    const QList<QAction*> items = file->actions();
    const qsizetype at = items.indexOf(a);
    REQUIRE(at > 0);
    CHECK(items[at - 1]->objectName() == QStringLiteral("openScene"));
}

TEST_CASE("the dialog starts at a night scene and follows the rows and the time of day", "[new-scene]") {
    NewSceneDialog d;
    const sceneStarter::Options o = d.options();
    CHECK(o.time == sceneStarter::Time::Night);
    CHECK(o.width == 80);
    CHECK(o.rows == 25);
    CHECK(o.horizon == 16);
    CHECK(o.bands == sceneStarter::defaultBands(sceneStarter::Time::Night));
    CHECK(d.starsCheck()->isChecked());
    // the horizon is bounded by the rows
    CHECK(d.horizonBox()->minimum() == 1);
    CHECK(d.horizonBox()->maximum() == 24);
    // and follows them until it is set
    d.rowsBox()->setValue(50);
    CHECK(d.horizonBox()->maximum() == 49);
    CHECK(d.horizonBox()->value() == sceneStarter::defaultHorizon(50));
    d.horizonBox()->setValue(10);
    d.rowsBox()->setValue(30);
    CHECK(d.horizonBox()->value() == 10);
    d.rowsBox()->setValue(8);
    CHECK(d.horizonBox()->value() == 7);
    // stars start checked at dusk and night only
    d.timeBox()->setCurrentIndex(d.timeBox()->findText(QStringLiteral("Day")));
    CHECK_FALSE(d.starsCheck()->isChecked());
    CHECK(d.options().time == sceneStarter::Time::Day);
    d.timeBox()->setCurrentIndex(d.timeBox()->findText(QStringLiteral("Dusk")));
    CHECK(d.starsCheck()->isChecked());
    // 120 columns
    d.widthBox()->setCurrentIndex(1);
    CHECK(d.options().width == 120);
    // no band: nothing to build
    for (QCheckBox* c : {d.skyCheck(), d.sunMoonCheck(), d.starsCheck(), d.mountainsCheck(), d.treeLinesCheck(),
                         d.groundCheck(), d.waterCheck()})
        c->setChecked(false);
    CHECK_FALSE(d.buttons()->button(QDialogButtonBox::Ok)->isEnabled());
    d.waterCheck()->setChecked(true);
    CHECK(d.buttons()->button(QDialogButtonBox::Ok)->isEnabled());
    d.waterCheck()->setChecked(false);
    CHECK_FALSE(d.buttons()->button(QDialogButtonBox::Ok)->isEnabled());
    // smoke, fire and figures are off to start with, and each alone is a scene
    CHECK_FALSE(d.smokeCheck()->isChecked());
    CHECK_FALSE(d.fireCheck()->isChecked());
    CHECK_FALSE(d.figuresCheck()->isChecked());
    for (QCheckBox* c : {d.smokeCheck(), d.fireCheck(), d.figuresCheck()}) {
        c->setChecked(true);
        CHECK(d.buttons()->button(QDialogButtonBox::Ok)->isEnabled());
        c->setChecked(false);
    }
    d.fireCheck()->setChecked(true);
    CHECK(d.options().bands.fire);
    CHECK_FALSE(d.options().bands.smoke);
    CHECK_FALSE(d.options().bands.figures);
}

TEST_CASE("the band boxes' mnemonics each toggle their own box", "[new-scene]") {
    NewSceneDialog d;
    REQUIRE(bwtest::showExposed(&d));
    auto press = [&](int k) {
        bwtest::systemKey(&d, k, Qt::AltModifier);
        QElapsedTimer t; t.start();  // QAbstractButton::animateClick toggles after 100 ms
        while (t.elapsed() < 300) QApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    const bool sun = d.sunMoonCheck()->isChecked(), ground = d.groundCheck()->isChecked();
    press(Qt::Key_M); CHECK(d.sunMoonCheck()->isChecked() != sun);
    press(Qt::Key_G); CHECK(d.groundCheck()->isChecked() != ground);
    press(Qt::Key_K); CHECK(d.smokeCheck()->isChecked());
    press(Qt::Key_I); CHECK(d.figuresCheck()->isChecked());
    press(Qt::Key_F); CHECK(d.fireCheck()->isChecked());
}

TEST_CASE("no two controls in the dialog share a mnemonic", "[new-scene]") {
    NewSceneDialog d;
    std::vector<QString> texts;
    for (QLabel* l : d.findChildren<QLabel*>())
        if (l->buddy()) texts.push_back(l->text());
    for (QAbstractButton* b : d.findChildren<QAbstractButton*>()) texts.push_back(b->text());
    QStringList seen;
    for (const QString& t : texts) {
        const QKeySequence m = QKeySequence::mnemonic(t);
        if (m.isEmpty()) continue;
        const QString key = m.toString();
        INFO(t.toStdString() << " -> " << key.toStdString());
        CHECK_FALSE(seen.contains(key));
        seen << key;
    }
    CHECK(seen.size() >= 14);
}

TEST_CASE("under 7 rows the Standing figures box is off, disabled and says why", "[new-scene]") {
    NewSceneDialog d;
    d.figuresCheck()->setChecked(true);
    d.rowsBox()->setValue(10);
    CHECK(d.figuresCheck()->isEnabled());
    CHECK(d.figuresCheck()->toolTip().isEmpty());
    d.rowsBox()->setValue(6);
    CHECK_FALSE(d.figuresCheck()->isEnabled());
    CHECK_FALSE(d.figuresCheck()->isChecked());
    CHECK_FALSE(d.options().bands.figures);
    CHECK(d.figuresCheck()->toolTip().contains("7 rows"));
    d.rowsBox()->setValue(7);
    CHECK(d.figuresCheck()->isEnabled());
}

TEST_CASE("a horizon the user set survives typing a row count through a small one", "[new-scene]") {
    NewSceneDialog d;
    d.horizonBox()->setValue(20);
    // typing 40 passes through 4
    d.rowsBox()->setValue(4);
    CHECK(d.horizonBox()->value() == 3);
    d.rowsBox()->setValue(40);
    CHECK(d.horizonBox()->value() == 20);
    CHECK(d.options().horizon == 20);
}

TEST_CASE("an arrow down to a small row count and back restores the user's horizon", "[new-scene]") {
    NewSceneDialog d;
    d.rowsBox()->setValue(30);
    d.horizonBox()->setValue(20);
    for (int r = 29; r >= 12; --r)
        d.rowsBox()->setValue(r);
    CHECK(d.horizonBox()->value() == 11);
    for (int r = 13; r <= 30; ++r)
        d.rowsBox()->setValue(r);
    CHECK(d.horizonBox()->value() == 20);
}

TEST_CASE("a horizon set while the rows clamp it wins over the earlier one", "[new-scene]") {
    NewSceneDialog d;
    d.horizonBox()->setValue(20);
    d.rowsBox()->setValue(12);
    CHECK(d.horizonBox()->value() == 11);
    d.horizonBox()->setValue(6);
    d.rowsBox()->setValue(40);
    CHECK(d.horizonBox()->value() == 6);
}

TEST_CASE("OK opens an untitled, unmodified scene of generator layers and asks nothing", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    const Run run = runScene(w, [](NewSceneDialog* d) {
        d->timeBox()->setCurrentIndex(d->timeBox()->findText(QStringLiteral("Night")));
        d->horizonBox()->setValue(16);
        d->mountainsCheck()->setChecked(false);
        d->groundCheck()->setChecked(false);
        d->waterCheck()->setChecked(false);
    });
    CHECK(run.dialogs == 1);
    CHECK(run.boxes == 0);
    Document& d = *w.document();
    CHECK(layerNames(d) == std::vector<std::string>{"Sky", "Moon", "Stars", "Tree line (far)", "Tree line (mid)",
                                                    "Tree line (near)"});
    CHECK(d.path().isEmpty());
    CHECK_FALSE(d.isModified());
    CHECK(d.canvas().width() == 80);
    CHECK(d.canvas().height() == 25);
    for (std::size_t i = 0; i < d.layers().size(); ++i) {
        const LayerId id = d.layers()[i].props.id;
        CHECK(d.layers()[i].props.kind == LayerKind::Generator);
        const auto spec = d.generatorSpec(id);
        REQUIRE(spec.has_value());
        // the exact built-in command, so nothing is asked
        CHECK(prefab::isPrefabCommand(spec->command));
        CHECK(generator::runsBundledPrefab(*spec));
    }
    CHECK(w.generatorRunner()->started() == 0);
}

TEST_CASE("each layer of a new scene is a generator form, and a changed seed reruns that layer only",
          "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    runScene(w, [](NewSceneDialog*) {});
    Document& d = *w.document();
    LayerId stars = 0, sky = 0;
    for (std::size_t i = 0; i < d.layers().size(); ++i) {
        if (d.layers()[i].props.name == "Stars")
            stars = d.layers()[i].props.id;
        if (d.layers()[i].props.name == "Sky")
            sky = d.layers()[i].props.id;
    }
    REQUIRE(stars);
    REQUIRE(sky);
    const Canvas starsBefore = d.layers().find(stars)->cells;
    const Canvas skyBefore = d.layers().find(sky)->cells;
    REQUIRE(d.setActiveLayer(stars));
    GeneratorForm* form = w.layersWidget()->generatorForm();
    REQUIRE(form->layer() == stars);
    QWidget* field = form->field("seed");
    REQUIRE(field);
    auto* spin = qobject_cast<QSpinBox*>(field);
    if (!spin)
        spin = field->findChild<QSpinBox*>();
    REQUIRE(spin);
    GeneratorRunner* runner = w.generatorRunner();
    const int before = runner->started();
    spin->setValue(spin->value() + 7);
    REQUIRE(waitFor([&] { return runner->started() == before + 1; }));
    REQUIRE(waitFor([&] { return !runner->busy(); }));
    QApplication::processEvents();
    CHECK(runner->started() == before + 1);
    CHECK_FALSE(d.layers().find(stars)->cells == starsBefore);
    CHECK(d.layers().find(sky)->cells == skyBefore);
    CHECK(d.isModified());
}

TEST_CASE("Cancel leaves the open document as it was", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    Document& d = *w.document();
    const Canvas before = d.canvas();
    const std::size_t layers = d.layers().size();
    const Run run = runScene(w, [](NewSceneDialog* dlg) { dlg->rowsBox()->setValue(40); },
                             QDialogButtonBox::Cancel);
    CHECK(run.dialogs == 1);
    CHECK(run.boxes == 0);
    CHECK(d.canvas() == before);
    CHECK(d.layers().size() == layers);
    CHECK_FALSE(d.isModified());
}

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

TEST_CASE("with a generator running the action is refused", "[new-scene]") {
#ifdef _WIN32
    SKIP("the stand-in generator is a shell script");
#else
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    // the bars generator, which sleeps before it draws once its count changes
    const fs::path dir = bwtest::dataDir() / "generators" / "bars";
    const std::string script = bwtest::readFile(dir / "gen.sh");
    project::Project p = project::fromAnsi(parseAnsi("x"));
    p.sauce.reset();
    p.layers = LayerStack(12, 2);
    const LayerId id = generator::add(
        p, {{"generator.json", bwtest::readFile(dir / "generator.json")}, {"gen.sh", script}}, "bars");
    p.files[generator::directory(id) + "gen.sh"] = "sleep 20\n" + script;
    w.document()->replace(std::move(p), QStringLiteral("bars.bwp"), FileForm::ProjectZip);
    REQUIRE(w.document()->setActiveLayer(id));
    const std::vector<std::string> layers = layerNames(*w.document());

    QTimer trust;  // the generator isn't a prefab: its run is asked about
    trust.setInterval(10);
    QObject::connect(&trust, &QTimer::timeout, [] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->objectName() == QStringLiteral("trustGenerators"))
            box->button(QMessageBox::Yes)->click();
    });
    trust.start();
    GeneratorRunner* runner = w.generatorRunner();
    auto* spin = w.layersWidget()->generatorForm()->field("count")->findChild<QSpinBox*>();
    REQUIRE(spin);
    spin->setValue(spin->value() + 1);
    REQUIRE(waitFor([&] { return runner->busy(); }));
    const Run run = runScene(w, [](NewSceneDialog*) {});
    CHECK(run.dialogs == 0);
    REQUIRE(run.boxes == 1);
    CHECK(run.texts.front() ==
          QStringLiteral("New from Scene: A generator is running; start the scene when it ends."));
    CHECK(layerNames(*w.document()) == layers);
    generator::killRunning();
    REQUIRE(waitFor([&] { return !runner->busy(); }));
    generator::testing::allowRuns();
#endif
}

namespace {

// A blockwright-cli on PATH that records its runs, with the shipped one
// cleared, as on a machine with no CLI beside the program.
struct PathCli {
    QTemporaryDir tmp;
    fs::path marker;
    QByteArray oldPath = qgetenv("PATH");
    fs::path oldCli = generator::bundledCli();
    PathCli() {
        const fs::path dir = fs::path(QFile::encodeName(tmp.path()).toStdString());
        marker = dir / "ran";
        {
            std::ofstream f(dir / "blockwright-cli");
            f << "#!/bin/sh\ntouch '" << marker.string() << "'\nexec '" << BW_CLI << "' \"$@\"\n";
        }
        fs::permissions(dir / "blockwright-cli", fs::perms::owner_all);
        qputenv("PATH", QByteArray(dir.string().c_str()) + ":" + oldPath);
        generator::setBundledCli({});
    }
    ~PathCli() {
        qputenv("PATH", oldPath);
        generator::setBundledCli(oldCli);
    }
};

} // namespace

TEST_CASE("no shipped CLI: No to the question creates nothing and runs nothing", "[new-scene][trust]") {
#ifdef _WIN32
    SKIP("the stand-in CLI is a shell script");
#else
    PathCli path;
    MainWindow w;
    Document& d = *w.document();
    const Canvas before = d.canvas();
    const Run run = runScene(w, [](NewSceneDialog*) {});
    CHECK(run.boxes == 1);
    CHECK_FALSE(fs::exists(path.marker));
    CHECK(d.layers().size() == 1);
    CHECK(d.canvas() == before);
#endif
}

TEST_CASE("no shipped CLI: Yes builds the scene as trusted, so a form edit asks nothing more",
          "[new-scene][trust]") {
#ifdef _WIN32
    SKIP("the stand-in CLI is a shell script");
#else
    PathCli path;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    const Run run = runScene(w, [](NewSceneDialog*) {}, QDialogButtonBox::Ok, QMessageBox::Yes);
    CHECK(run.boxes == 1);
    CHECK(fs::exists(path.marker));
    Document& d = *w.document();
    REQUIRE(d.layers().size() > 1);
    CHECK(w.generatorsTrusted());
    LayerId stars = 0;
    for (std::size_t i = 0; i < d.layers().size(); ++i)
        if (d.layers()[i].props.name == "Stars")
            stars = d.layers()[i].props.id;
    REQUIRE(stars);
    REQUIRE(d.setActiveLayer(stars));
    GeneratorForm* form = w.layersWidget()->generatorForm();
    REQUIRE(form->layer() == stars);
    auto* spin = qobject_cast<QSpinBox*>(form->field("seed"));
    if (!spin)
        spin = form->field("seed")->findChild<QSpinBox*>();
    REQUIRE(spin);
    GeneratorRunner* runner = w.generatorRunner();
    const int before = runner->started();
    QTimer watch;
    int asked = 0;
    QObject::connect(&watch, &QTimer::timeout, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++asked;
            box->reject();
        }
    });
    watch.start(10);
    spin->setValue(spin->value() + 7);
    REQUIRE(waitFor([&] { return runner->started() == before + 1; }));
    REQUIRE(waitFor([&] { return !runner->busy(); }));
    CHECK(asked == 0);
#endif
}

TEST_CASE("New from Scene keeps the session's light direction, as File > New does", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.document()->setLight(Compass::E);
    runScene(w, [](NewSceneDialog*) {});
    CHECK(w.document()->layers().size() > 1);
    CHECK(w.document()->light() == Compass::E);
}

TEST_CASE("a 120-column scene that starts over the IRC budget says so in the status bar", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    auto start = [&](int index) {
        return runScene(w, [index](NewSceneDialog* d) {
            d->timeBox()->setCurrentIndex(d->timeBox()->findText(QStringLiteral("Day")));
            d->widthBox()->setCurrentIndex(index);
        });
    };
    const int wide = [] {
        NewSceneDialog d;
        return int(d.widthBox()->findData(120));
    }();
    REQUIRE(wide >= 0);
    CHECK(start(wide).boxes == 0);
    CHECK(w.document()->canvas().width() == 120);
    const QString wideMsg = w.statusBar()->currentMessage();
    CHECK(wideMsg.contains(QStringLiteral("over the 407-byte budget")));
    CHECK(wideMsg.contains(QStringLiteral("Fit Lines to the Budget")));

    const int narrow = [] {
        NewSceneDialog d;
        return int(d.widthBox()->findData(80));
    }();
    CHECK(start(narrow).boxes == 0);
    CHECK(w.document()->canvas().width() == 80);
    CHECK(w.statusBar()->currentMessage() == QStringLiteral("Started a new scene"));
}

TEST_CASE("the New from Scene warning follows the meter's Fit, as Export does", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    w.ircMeter()->setFit(true);
    const int wide = [] {
        NewSceneDialog d;
        return int(d.widthBox()->findData(120));
    }();
    REQUIRE(wide >= 0);
    CHECK(runScene(w, [wide](NewSceneDialog* d) {
              d->timeBox()->setCurrentIndex(d->timeBox()->findText(QStringLiteral("Day")));
              d->widthBox()->setCurrentIndex(wide);
          }).boxes == 0);
    QTemporaryDir dir;
    QString error;
    CHECK(w.exportIrcText(dir.filePath(QStringLiteral("a.txt")), &error, false));
    CHECK_FALSE(w.statusBar()->currentMessage().contains(QStringLiteral("over the")));
}

TEST_CASE("typing a row count keeps the Standing figures tick", "[new-scene]") {
    NewSceneDialog d;
    REQUIRE(bwtest::showExposed(&d));
    d.figuresCheck()->setChecked(true);
    d.rowsBox()->setFocus();
    QApplication::processEvents();
    d.rowsBox()->selectAll();
    bwtest::systemKey(d.rowsBox(), Qt::Key_4, Qt::NoModifier, QStringLiteral("4"));
    bwtest::systemKey(d.rowsBox(), Qt::Key_0, Qt::NoModifier, QStringLiteral("0"));
    QApplication::processEvents();
    REQUIRE(d.rowsBox()->value() == 40);
    CHECK(d.figuresCheck()->isEnabled());
    CHECK(d.figuresCheck()->isChecked());
    CHECK(d.options().bands.figures);
}

TEST_CASE("going below 7 rows and back restores the Standing figures tick", "[new-scene]") {
    NewSceneDialog d;
    d.figuresCheck()->setChecked(true);
    d.rowsBox()->setValue(7);
    d.rowsBox()->stepDown(); // 6
    CHECK_FALSE(d.figuresCheck()->isChecked());
    d.rowsBox()->stepUp(); // 7
    CHECK(d.figuresCheck()->isEnabled());
    CHECK(d.figuresCheck()->isChecked());
}

TEST_CASE("an untick made at 7 rows or more stays through a dip below 7", "[new-scene]") {
    NewSceneDialog d;
    d.rowsBox()->setValue(20);
    d.figuresCheck()->setChecked(true);
    d.figuresCheck()->setChecked(false);
    d.rowsBox()->setValue(5);
    d.rowsBox()->setValue(20);
    CHECK(d.figuresCheck()->isEnabled());
    CHECK_FALSE(d.figuresCheck()->isChecked());
}

TEST_CASE("an untitled new scene is titled untitled.bwp", "[new-scene]") {
    BundledCli cli;
    MainWindow w;
    w.generatorRunner()->setDebounce(0);
    runScene(w, [](NewSceneDialog*) {});
    REQUIRE(w.document()->path().isEmpty());
    CHECK(w.windowTitle() == QStringLiteral("untitled.bwp[*] - Blockwright"));
}
