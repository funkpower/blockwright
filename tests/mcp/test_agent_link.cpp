// The live link (mcp/link.h, app/agent_link.h): blockwright-cli mcp on the
// window's open document.
#include "canvas_view.h"
#include "document.h"
#include "main_window.h"
#include "recovery.h"
#include "settings.h"

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QDeadlineTimer>
#include <QDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <string>

namespace {

// A session of the command, answered while this process's events run, since
// the window it talks to is here.
class Agent {
public:
    Agent() {
        cli_.start(QStringLiteral(BW_CLI), {"mcp"});
        REQUIRE(cli_.waitForStarted());
        ask("initialize", {{"protocolVersion", "2025-06-18"}, {"clientInfo", QJsonObject{{"name", "Sketcher"}}}});
    }
    ~Agent() {
        cli_.closeWriteChannel();
        cli_.waitForFinished(10000);
    }
    QJsonObject ask(const char* method, const QJsonObject& params) {
        cli_.write(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", method}, {"params", params}})
                       .toJson(QJsonDocument::Compact) + '\n');
        const QDeadlineTimer until(30000);
        while (!cli_.canReadLine() && !until.hasExpired())
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        return QJsonDocument::fromJson(cli_.readLine()).object()["result"].toObject();
    }
    // Whether the tool did it; `said` is its text.
    bool call(const char* tool, const QJsonObject& arguments = {}) {
        const QJsonObject r = ask("tools/call", {{"name", tool}, {"arguments", arguments}});
        said = r["content"].toArray()[0].toObject()["text"].toString().toStdString();
        return r.contains("isError") && !r["isError"].toBool();
    }
    std::string said;

private:
    QProcess cli_;
    int id_ = 0;
};

} // namespace

TEST_CASE("an agent edits the window's document only while the person allows it", "[mcp]") {
    bw::MainWindow window;
    window.show();
    auto* allow = window.findChild<QAction*>("allowAgents");
    auto* label = window.findChild<QLabel*>("agentLabel");
    REQUIRE(allow);
    REQUIRE(label);
    const QJsonObject comet{{"name", "Comet"}, {"cells", QJsonArray{QJsonArray{3, 1, "*", 15}}}};
    bw::Document& doc = *window.document();
    Agent agent;

    // off, as it starts
    CHECK_FALSE(allow->isChecked());
    CHECK_FALSE(agent.call("add_layer", comet));
    CHECK(doc.undoStack()->count() == 0);

    allow->trigger();
#ifndef _WIN32
    const QFileInfo socket(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/blockwright-agent/agent.sock");
    REQUIRE(socket.exists());
    CHECK((socket.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)) == 0);
    CHECK((QFileInfo(socket.path()).permissions() & (QFile::ExeGroup | QFile::ExeOther | QFile::ReadOther)) == 0);
#endif
    const bw::project::Project before = doc.project();
    REQUIRE(agent.call("add_layer", comet));
    CHECK(label->isVisible());
    CHECK(label->text().contains("Sketcher"));
    REQUIRE(doc.undoStack()->count() == 1);
    CHECK(doc.undoStack()->undoText() == "Agent: add layer Comet");
    REQUIRE(doc.layers().size() == 2);
    CHECK(doc.layers()[1].props.name == "Comet");
    CHECK(doc.canvas().at(3, 1).ch == bw::Glyph(U'*'));

    // one undo by the person takes it away, and it isn't the agent's to undo
    doc.undoStack()->undo();
    CHECK(doc.project().layers.layers() == before.layers.layers());
    CHECK(doc.canvas() == before.layers[0].cells);
    CHECK_FALSE(agent.call("undo"));
    doc.undoStack()->redo();
    CHECK(agent.call("undo"));
    // the person's own step isn't either
    CHECK(window.document()->setIce(false));
    CHECK_FALSE(agent.call("undo"));
    CHECK_FALSE(doc.format().ice);

    // the text layer the person is making is theirs, and a refused call leaves
    // it as it is
    window.findChild<QAction*>("textTool")->trigger();
    bw::CanvasView* view = window.canvasView();
    const QPointF at = view->cellRect(QPoint(2, 2)).center();
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, at, view->mapToGlobal(at), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
    }
    for (const auto& [key, text] : {std::pair(Qt::Key_H, "H"), std::pair(Qt::Key_Backspace, "\b")}) {
        QKeyEvent e(QEvent::KeyPress, key, Qt::NoModifier, text);
        QApplication::sendEvent(view, &e);
    }
    REQUIRE(doc.layers().size() == 2);
    CHECK_FALSE(agent.call("add_layer", comet));
    CHECK_FALSE(agent.call("undo"));
    CHECK(doc.layers().size() == 2);
    window.findChild<QAction*>("selectTool")->trigger();
    REQUIRE(doc.layers().size() == 1);

    // nothing changes under an open dialog
    {
        QDialog dialog(&window);
        dialog.setModal(true);
        dialog.show();
        CHECK_FALSE(agent.call("add_layer", comet));
        CHECK(agent.call("get_document"));
    }
    CHECK(doc.layers().size() == 1);

    allow->trigger();
    CHECK_FALSE(agent.call("get_document"));
}

int main(int argc, char** argv) {
    // a home, settings and socket of its own
    QTemporaryDir home;
    for (const char* name : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR"})
        qputenv(name, QFile::encodeName(home.path()));
    QApplication app(argc, argv);
    bw::setSettingsFile(home.filePath("settings.ini"));
    bw::recovery::setDirectory(home.filePath("recovery"));
    return Catch::Session().run(argc, argv);
}
