// Generator layers in the app (PLAN §7, #17): the parameter form in the
// Layers dock, a changed parameter running the generator again off the UI
// thread, the trust asked before a project's generators first run, undo
// and redo putting back the params and cells without a run, and opening,
// saving and exporting running nothing. tests/data/generators/bars draws
// `count` `glyph`s in colour `ink`, and fails when `fail` is set.

#include "canvas_view.h"
#include "document.h"
#include "generator_form.h"
#include "generator_runner.h"
#include "layers_dock.h"
#include "library_dock.h"
#include "main_window.h"
#include "message_box.h"
#include "scratch_settings.h"
#include "select_tool.h"
#include "settings.h"

#include "blockwright/canvas_size.h"
#include "blockwright/generator.h"
#include "blockwright/library.h"
#include "blockwright/palette.h"
#include "blockwright/prefab.h"
#include "blockwright/project.h"

#include "box_title.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QListWidget>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QStringList>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QTreeWidget>
#include "undo_stack.h"

#include <functional>
#include <memory>
#include <vector>

#include <filesystem>
#include <fstream>

using namespace bw;
namespace fs = std::filesystem;

namespace {

fs::path fpath(const QString& p) { return fs::path(QFile::encodeName(p).toStdString()); }

template <typename F>
bool waitFor(F done, int ms = 10000) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

// The bars generator's files; with `sleep`, it sleeps that many seconds
// before it draws, so a test can act while its run is in flight.
std::map<std::string, std::string> barsFiles(int sleep = 0) {
#ifdef _WIN32
    SKIP("the bars generator is a shell script");
#endif
    const fs::path dir = bwtest::dataDir() / "generators" / "bars";
    std::string script = bwtest::readFile(dir / "gen.sh");
    if (sleep > 0)
        script = "sleep " + std::to_string(sleep) + "\n" + script;
    return {{"generator.json", bwtest::readFile(dir / "generator.json")}, {"gen.sh", script}};
}

// A 12x2 canvas with the bars generator on its one cells layer, run once
// (three red '#'s), written as a zip at `path`; the generator's id. The
// first run is the plain generator's, so `sleep` slows only the runs after.
LayerId writeBars(const QString& path, int sleep = 0) {
    project::Project p = project::fromAnsi(parseAnsi("x"));
    p.sauce.reset();
    p.layers = LayerStack(12, 2);
    p.layers.add(makeLayer(LayerKind::Cells, 12, 2, "ground"));
    const LayerId id = generator::add(p, barsFiles(), "bars");
    if (sleep > 0)
        for (const auto& [name, bytes] : barsFiles(sleep))
            p.files[generator::directory(id) + name] = bytes;
    project::writeZip(p, fpath(path));
    return id;
}

// The first row of the layer's cells, as text.
std::string row(const Document& d, LayerId id) {
    const Layer* l = d.layers().find(id);
    REQUIRE(l);
    std::string s;
    for (int x = 0; x < l->cells.width(); ++x)
        s += char(l->cells.at(x, 0).ch.codePoint().value());
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    return s;
}

std::string params(const Document& d, LayerId id) {
    return d.keptFile(generator::directory(id) + "params.json").value_or("(none)");
}

double count(const Document& d, LayerId id) {
    return std::get<double>(generator::paramValues(*d.generatorSpec(id), params(d, id)).at("count"));
}

// Answers each trust prompt that comes with `button`, counting them.
struct Truster {
    QMessageBox::StandardButton button;
    int asked = 0;
    QTimer timer;

    explicit Truster(QMessageBox::StandardButton b) : button(b) {
        timer.setInterval(10);
        QObject::connect(&timer, &QTimer::timeout, [this] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box || box->objectName() != QStringLiteral("trustGenerators"))
                return;
            ++asked;
            box->button(button)->click();
        });
        timer.start();
    }
};

QSpinBox* countSpin(GeneratorForm* form) {
    QWidget* field = form->field("count");
    REQUIRE(field);
    auto* spin = field->findChild<QSpinBox*>();
    REQUIRE(spin);
    return spin;
}

bool idle(MainWindow& w) { return !w.generatorRunner()->busy(); }

struct BarsWindow {
    QTemporaryDir tmp;
    QString path = tmp.filePath(QStringLiteral("bars.bwp"));
    LayerId id;
    MainWindow w;

    explicit BarsWindow(int sleep = 0) : id(writeBars(path, sleep)) {
        QString error;
        REQUIRE(w.openFile(path, &error));
        w.generatorRunner()->setDebounce(0);
        REQUIRE(w.document()->setActiveLayer(id));
    }
};

} // namespace

TEST_CASE("opening, saving and exporting a project with generators runs none and asks nothing") {
    BarsWindow o;
    Document& d = *o.w.document();
    Truster trust(QMessageBox::Yes);
    const Canvas cells = d.layers().find(o.id)->cells;
    QString error;
    REQUIRE(o.w.save());
    REQUIRE(o.w.saveFile(o.tmp.filePath(QStringLiteral("flat.ans")), &error, true));
    REQUIRE(o.w.exportIrcText(o.tmp.filePath(QStringLiteral("bars.txt")), &error, true));
    REQUIRE(o.w.openFile(o.path, &error));
    QApplication::processEvents();
    CHECK(trust.asked == 0);
    CHECK(o.w.generatorRunner()->started() == 0);
    CHECK(d.layers().find(o.id)->cells == cells);
    CHECK(project::read(fpath(o.path)).layers.find(o.id)->cells == cells);
}

TEST_CASE("declining the trust prompt runs nothing and keeps the cells; accepting runs") {
    BarsWindow o;
    Document& d = *o.w.document();
    GeneratorForm* form = o.w.layersWidget()->generatorForm();
    {
        Truster trust(QMessageBox::No);
        countSpin(form)->setValue(5);
        REQUIRE(waitFor([&] { return trust.asked == 1; }));
        QApplication::processEvents();
        CHECK(o.w.generatorRunner()->started() == 0);
        CHECK_FALSE(o.w.generatorsTrusted());
        CHECK(row(d, o.id) == "###");
        CHECK(count(d, o.id) == 5);
        CHECK(o.w.statusBar()->currentMessage().contains(QStringLiteral("not trusted")));

        // asked again next time, while it is declined
        form->runButton()->click();
        CHECK(trust.asked == 2);
        CHECK(o.w.generatorRunner()->started() == 0);
    }
    Truster trust(QMessageBox::Yes);
    form->runButton()->click();
    CHECK(trust.asked == 1);
    CHECK(o.w.generatorsTrusted());
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 1 && idle(o.w); }));
    CHECK(row(d, o.id) == "#####");
    CHECK(o.w.statusBar()->currentMessage().contains(QStringLiteral("Ran generator bars")));

    // trusted for the rest of the session: once more, and after reopening
    countSpin(form)->setValue(2);
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 2 && idle(o.w); }));
    CHECK(row(d, o.id) == "##");
    REQUIRE(o.w.save());
    QString error;
    REQUIRE(o.w.openFile(o.path, &error));
    CHECK(o.w.generatorsTrusted());
    REQUIRE(d.setActiveLayer(o.id));
    countSpin(form)->setValue(4);
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 3 && idle(o.w); }));
    CHECK(row(d, o.id) == "####");
    CHECK(trust.asked == 1);

    // but not another project, nor a new document
    const QString other = o.tmp.filePath(QStringLiteral("other.bwp"));
    writeBars(other);
    REQUIRE(o.w.openFile(other, &error));
    CHECK_FALSE(o.w.generatorsTrusted());
    REQUIRE(o.w.openFile(o.path, &error));
    CHECK(o.w.generatorsTrusted());
    o.w.newFile();
    CHECK_FALSE(o.w.generatorsTrusted());
}

TEST_CASE("a saved project reopens with the params and the cells its last run left") {
    BarsWindow o;
    Document& d = *o.w.document();
    GeneratorForm* form = o.w.layersWidget()->generatorForm();
    Truster trust(QMessageBox::Yes);
    auto* glyph = qobject_cast<QLineEdit*>(form->field("glyph"));
    REQUIRE(glyph);
    glyph->setText(QStringLiteral("@"));
    emit glyph->editingFinished();
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 1 && idle(o.w); }));
    CHECK(row(d, o.id) == "@@@");
    REQUIRE(o.w.save());

    const project::Project saved = project::read(fpath(o.path));
    const std::string savedParams = saved.files.at(generator::directory(o.id) + "params.json");
    CHECK(std::get<std::string>(generator::paramValues(*d.generatorSpec(o.id), savedParams).at("glyph")) == "@");
    CHECK(saved.layers.find(o.id)->cells == d.layers().find(o.id)->cells);

    MainWindow again;
    QString error;
    REQUIRE(again.openFile(o.path, &error));
    REQUIRE(again.document()->setActiveLayer(o.id));
    CHECK(row(*again.document(), o.id) == "@@@");
    CHECK(params(*again.document(), o.id) == savedParams);
    auto* shown = qobject_cast<QLineEdit*>(again.layersWidget()->generatorForm()->field("glyph"));
    REQUIRE(shown);
    CHECK(shown->text() == QStringLiteral("@"));
    CHECK(again.generatorRunner()->started() == 0);
    CHECK_FALSE(again.generatorsTrusted());
}

TEST_CASE("a failed run keeps the cells and says why in the status bar") {
    BarsWindow o;
    Document& d = *o.w.document();
    GeneratorForm* form = o.w.layersWidget()->generatorForm();
    Truster trust(QMessageBox::Yes);
    auto* fail = qobject_cast<QCheckBox*>(form->field("fail"));
    REQUIRE(fail);
    const Canvas before = d.layers().find(o.id)->cells;
    fail->setChecked(true);
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 1 && idle(o.w); }));
    CHECK(d.layers().find(o.id)->cells == before);
    const QString message = o.w.statusBar()->currentMessage();
    CHECK(message.contains(QStringLiteral("Generator bars failed")));
    CHECK(message.contains(QStringLiteral("asked to fail")));
    CHECK(d.undoStack()->count() == 1);

    // a value the param can't take is refused in the form, with no step
    CHECK_FALSE(d.setGeneratorParam(o.id, "count", 99.0, nullptr));
    QString error;
    CHECK_FALSE(d.setGeneratorParam(o.id, "count", 99.0, &error));
    CHECK(error.contains(QStringLiteral("maximum")));
    CHECK_FALSE(d.setGeneratorParam(o.id, "nope", 1.0, &error));
    CHECK(d.undoStack()->count() == 1);

    // undo puts fail back off with the cells it had, running nothing
    d.undoStack()->undo();
    QApplication::processEvents();
    CHECK_FALSE(fail->isChecked());
    CHECK(d.layers().find(o.id)->cells == before);
    CHECK(o.w.generatorRunner()->started() == 1);
}

TEST_CASE("a result for a step that a newer step on its layer superseded is dropped, undone or not") {
    // Document level: the serials the steps ask runs for, and a run's cells
    // made as the runner makes them
    BarsWindow o;
    Document& d = *o.w.document();
    Truster trust(QMessageBox::No);
    std::vector<quint64> serials;
    QObject::connect(&d, &Document::generatorRunWanted, [&](LayerId, quint64 s) { serials.push_back(s); });
    const std::string dir = generator::directory(o.id);
    REQUIRE(d.setGeneratorParam(o.id, "count", 4.0));
    const std::optional<std::string> params4 = d.keptFile(dir + "params.json");
    const std::optional<std::string> spec = d.keptFile(dir + "generator.json");
    const Canvas four = generator::run(d.project(), o.id);
    REQUIRE(d.setGeneratorParam(o.id, "count", 5.0));
    REQUIRE(serials.size() == 2);

    // undoing the newer step makes the older one the newest done, with the
    // params its run read, but the newer step holds the cells from before
    d.undoStack()->undo();
    REQUIRE(d.keptFile(dir + "params.json") == params4);
    CHECK_FALSE(d.applyGeneratorRun(serials[0], o.id, params4, spec, four));
    const Canvas shown = d.layers().find(o.id)->cells;
    CHECK(row(d, o.id) == "###");
    d.undoStack()->redo();
    d.undoStack()->undo();
    CHECK(d.layers().find(o.id)->cells == shown);
    d.undoStack()->undo();
    CHECK(row(d, o.id) == "###");
    CHECK(params(d, o.id) == "(none)");
}

TEST_CASE("a run in flight when the document is replaced is dropped") {
    BarsWindow o(1);
    Document& d = *o.w.document();
    Truster trust(QMessageBox::Yes);
    GeneratorRunner* runner = o.w.generatorRunner();

    // another project with the same layer ids, generator.json and (no)
    // params.json, whose cached cells a run wouldn't give, so only the
    // replacement tells a Run's result is not its
    const QString other = o.tmp.filePath(QStringLiteral("other.bwp"));
    REQUIRE(writeBars(other, 1) == o.id);
    project::Project p = project::read(fpath(other));
    Layer* l = p.layers.find(o.id);
    REQUIRE(l);
    l->cells.at(0, 0).ch = 'x';
    project::writeZip(p, fpath(other));

    o.w.layersWidget()->generatorForm()->runButton()->click();
    REQUIRE(trust.asked == 1);
    REQUIRE(waitFor([&] { return runner->started() == 1; }));
    QString error;
    REQUIRE(o.w.openFile(other, &error));
    REQUIRE(params(d, o.id) == "(none)");
    REQUIRE(waitFor([&] { return idle(o.w); }, 5000));
    CHECK(row(d, o.id) == "x##");
    CHECK(d.undoStack()->count() == 0);
    CHECK_FALSE(d.isModified());
    CHECK(runner->started() == 1);
}

namespace {

void writeText(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
    REQUIRE(out.good());
}

// A generator in `dir` that adds a line to `counter` each time it runs and
// draws "AB" (or fails, with `fail`); the directory, made.
QString counterGenerator(const QString& dir, const QString& counter, bool fail = false) {
#ifdef _WIN32
    SKIP("the generator is a shell script");
#endif
    REQUIRE(QDir().mkpath(dir));
    const fs::path d = fpath(dir);
    writeText(d / "generator.json", R"({"command": ["sh", "./gen.sh"]})");
    std::string script = "echo run >> '" + fpath(counter).string() + "'\n";
    script += fail ? "echo 'counter: asked to fail' >&2\nexit 3\n" : "printf AB\n";
    writeText(d / "gen.sh", script);
    return dir;
}

// How many times the counter generator ran.
int runs(const QString& counter) {
    QFile f(counter);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    return int(f.readAll().count('\n'));
}

} // namespace

TEST_CASE("Add Generator Layer asks every time, and a Yes trusts no generator the project already had") {
    BarsWindow o;
    Document& d = *o.w.document();
    const QString counter = o.tmp.filePath(QStringLiteral("runs.txt"));
    const QString dir = counterGenerator(o.tmp.filePath(QStringLiteral("gen")), counter);
    QString error;
    {
        // a No runs nothing and adds nothing
        Truster no(QMessageBox::No);
        const auto before = d.layers().size();
        CHECK(o.w.addGeneratorFrom(dir, &error) == 0);
        CHECK(no.asked == 1);
        CHECK(runs(counter) == 0);
        CHECK(d.layers().size() == before);
    }
    Truster trust(QMessageBox::Yes);
    const LayerId id = o.w.addGeneratorFrom(dir, &error);
    REQUIRE(id != 0);
    CHECK(trust.asked == 1);
    // the bars layer was the project's before; it is asked about at its run
    CHECK_FALSE(o.w.generatorsTrusted());
    CHECK(d.layers()[d.layers().size() - 1].props.id == id);

    // once the project is trusted, a directory's generator is still asked about
    REQUIRE(d.setActiveLayer(o.id));
    REQUIRE(d.requestGeneratorRun(o.id));
    REQUIRE(waitFor([&] { return o.w.generatorRunner()->started() == 1 && idle(o.w); }));
    CHECK(trust.asked == 2);
    REQUIRE(o.w.generatorsTrusted());
    REQUIRE(o.w.addGeneratorFrom(dir, &error) != 0);
    CHECK(trust.asked == 3);
    CHECK(runs(counter) == 2);
}

namespace {

// Sets the CLI a smart prefab's layer runs (generator::bundledCli) to the
// built one for a test, as the app's main does with the one it ships with.
struct BundledCli {
    fs::path old = generator::bundledCli();
    explicit BundledCli(const fs::path& p = fs::absolute(fpath(QStringLiteral(BW_CLI)))) { generator::setBundledCli(p); }
    ~BundledCli() { generator::setBundledCli(old); }
};

// A 20x6 canvas whose one layer is the sky prefab's (horizon 3), run once,
// written as a zip at `path`; with `command`, its generator.json names that
// instead after the run. The layer's id.
LayerId writeSky(const QString& path, const std::string& command = {}) {
    project::Project p = project::fromAnsi(parseAnsi("x"));
    p.sauce.reset();
    p.layers = LayerStack(20, 6);
    const LayerId id = generator::add(
        p, {{"generator.json", prefab::spec("sky")}, {"params.json", R"({"horizon": 3})"}}, "sky");
    if (!command.empty())
        p.files[generator::directory(id) + "generator.json"] = R"({"command": )" + command + R"(, "key": 0})";
    project::writeZip(p, fpath(path));
    return id;
}

struct SkyWindow {
    QTemporaryDir tmp;
    QString path = tmp.filePath(QStringLiteral("sky.bwp"));
    LayerId id;
    MainWindow w;

    explicit SkyWindow(const std::string& command = {}) : id(writeSky(path, command)) {
        QString error;
        REQUIRE(w.openFile(path, &error));
        w.generatorRunner()->setDebounce(0);
        REQUIRE(w.document()->setActiveLayer(id));
    }
};

} // namespace

TEST_CASE("a prefab-like command with another argument or program or no shipped CLI still asks") {
    const auto c = GENERATE(as<std::string>{}, R"(["blockwright-cli", "prefab", "sky", "--x"])",
                            R"(["blockwright-cli", "prefab", "moon"])", R"(["sh", "-c", "exit 3"])",
                            R"(["/usr/bin/blockwright-cli", "prefab", "sky"])", R"(["./blockwright-cli", "prefab", "sky"])",
                            std::string("(no shipped CLI)"));
    INFO(c);
    const bool noCli = c == "(no shipped CLI)";
    BundledCli cli;
    SkyWindow o(noCli ? std::string() : c);
    if (noCli)
        generator::setBundledCli({});
    Truster trust(QMessageBox::No);
    REQUIRE(o.w.document()->requestGeneratorRun(o.id));
    REQUIRE(waitFor([&] { return trust.asked == 1; }));
    QApplication::processEvents();
    CHECK(o.w.generatorRunner()->started() == 0);
    CHECK(o.w.statusBar()->currentMessage().contains(QStringLiteral("not trusted")));
}

TEST_CASE("the runner re-checks a prefab-only request against the spec it runs, and fails one that is not a built-in prefab") {
    BundledCli cli;
    // the layer's generator.json names a program of the project's own, as if it
    // changed after the request was judged to be a prefab's
    SkyWindow o(R"(["sh", "-c", "exit 3"])");
    int finished = 0;
    bool applied = true;
    QString error;
    QObject::connect(o.w.generatorRunner(), &GeneratorRunner::runFinished, &o.w,
                     [&](LayerId, bool ok, const QString& e) {
                         ++finished;
                         applied = ok;
                         error = e;
                     });
    o.w.generatorRunner()->request(o.id, 1, /*prefabOnly=*/true);
    REQUIRE(waitFor([&] { return finished == 1; }));
    CHECK_FALSE(applied);
    CHECK(error.contains(QStringLiteral("not a built-in prefab")));
}

TEST_CASE("R709 a run landing that pushes the history over its budget leaves a document saved during its pause modified") {
    BarsWindow o;
    Document& d = *o.w.document();
    Truster trust(QMessageBox::No);
    std::vector<quint64> serials;
    QObject::connect(&d, &Document::generatorRunWanted, [&](LayerId, quint64 s) { serials.push_back(s); });
    const std::string dir = generator::directory(o.id);
    REQUIRE(d.setGeneratorParam(o.id, "count", 4.0));
    const std::optional<std::string> spec = d.keptFile(dir + "generator.json");
    REQUIRE(d.applyGeneratorRun(serials[0], o.id, d.keptFile(dir + "params.json"), spec,
                                generator::run(d.project(), o.id)));
    REQUIRE(d.setGeneratorParam(o.id, "count", 8.0));
    const std::optional<std::string> params8 = d.keptFile(dir + "params.json");
    // a run whose cells are larger than the step held, so the step grows
    Canvas eight(48, 8);
    eight.at(0, 0).ch = Glyph(U'#');
    // saved while the run for count 8 is in flight
    REQUIRE(o.w.save());
    REQUIRE_FALSE(d.isModified());
    UndoStack* s = d.undoStack();
    const int before = s->count();
    s->setBudget(s->bytes());
    REQUIRE(s->count() == before);
    REQUIRE(d.applyGeneratorRun(serials[1], o.id, params8, spec, eight));
    REQUIRE(s->count() < before);
    CHECK(d.isModified());
    CHECK_FALSE(s->isClean());
}

TEST_CASE("a Run in flight when its layer is locked lands nothing on the locked layer") {
    BarsWindow o(1);
    Document& d = *o.w.document();
    GeneratorForm* form = o.w.layersWidget()->generatorForm();
    GeneratorRunner* runner = o.w.generatorRunner();
    {
        Truster decline(QMessageBox::No);
        countSpin(form)->setValue(4); // params 4; cells still ###
    }
    Truster accept(QMessageBox::Yes);
    form->runButton()->click();
    REQUIRE(waitFor([&] { return runner->started() == 1; }));
    auto p = d.layers().find(o.id)->props;
    p.locked = true;
    REQUIRE(d.setLayerProperties(o.id, p, QStringLiteral("Lock")));
    REQUIRE(waitFor([&] { return idle(o.w); }));
    CHECK(d.undoStack()->undoText() == QStringLiteral("Lock"));
    CHECK(row(d, o.id) == "###");
}
