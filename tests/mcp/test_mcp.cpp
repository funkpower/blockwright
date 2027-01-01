// The MCP server's tools (mcp/tools.h) on a file, and one session over stdio.
#include "file_piece.h"
#include "tools.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

QJsonObject json(const char* text) {
    QJsonParseError bad;
    const QJsonDocument d = QJsonDocument::fromJson(text, &bad);
    REQUIRE(bad.error == QJsonParseError::NoError);
    return d.object();
}

std::string textOf(const QJsonObject& result) {
    return result["content"].toArray()[0].toObject()["text"].toString().toStdString();
}

// A copy of the generator sample: "sky" (1) is locked, "stars" (2) and
// "ridges" (3) are generators', "ridges (baked)" (5) and "pines" (8) are free.
fs::path sample(const QTemporaryDir& dir) {
    const fs::path to = fs::path(dir.path().toStdString()) / "piece";
    fs::copy(fs::path(BW_SAMPLES_SOURCE) / "04-generator-ridges", to, fs::copy_options::recursive);
    return to;
}

} // namespace

TEST_CASE("an agent's call is one undo step, and a refused one changes nothing", "[mcp]") {
    const QTemporaryDir dir;
    bwmcp::FilePiece piece(sample(dir));
    const bwmcp::State before = piece.state();

    const QJsonObject made = bwmcp::callTool(piece, "apply_steps", json(R"({"steps": [
        {"action": "addLayer", "rename": "Stars 2", "cells": [[3, 1, "*", 15], [9, 2, ".", 7]]},
        {"action": "setCells", "cells": [[20, 3, "+", 14]]}]})"));
    REQUIRE_FALSE(made["isError"].toBool());
    const bwmcp::State after = piece.state();
    CHECK(after.project.layers.size() == before.project.layers.size() + 1);
    CHECK(after.revision != before.revision);

    // the second step is off the canvas, so the first isn't kept either
    const QJsonObject refused = bwmcp::callTool(piece, "apply_steps", json(R"({"steps": [
        {"action": "setActiveLayer", "layer": "Stars 2"},
        {"action": "setCells", "cells": [[0, 0, "x"]]},
        {"action": "setCells", "cells": [[79, 0, "xx"]]}]})"));
    CHECK(refused["isError"].toBool());
    // and one based on a piece that has changed since
    QJsonObject stale = json(R"({"layer": "Stars 2", "cells": [[0, 0, "x"]]})");
    stale["revision"] = QString::fromStdString(before.revision);
    CHECK(bwmcp::callTool(piece, "set_cells", stale)["isError"].toBool());
    CHECK(piece.state().project == after.project);
    CHECK(piece.state().revision == after.revision);

    CHECK_FALSE(bwmcp::callTool(piece, "undo", {})["isError"].toBool());
    CHECK(piece.state().project == before.project);
    CHECK(bwmcp::callTool(piece, "undo", {})["isError"].toBool());
}

TEST_CASE("an agent can't reach files, generators or locked layers", "[mcp]") {
    const QTemporaryDir dir;
    bwmcp::FilePiece piece(sample(dir));
    const bwmcp::State before = piece.state();
    const char* const steps[] = {
        // more than it gets through in time
        R"([{"action": "canvasSize", "size": [400, 5000]}])",
        // files and the Library
        R"([{"action": "openReferenceImage", "file": "x.png"}])",
        R"([{"action": "frame", "from": [0, 0], "to": [9, 9], "frame": {"style": {"file": "x.frame.json"}}}])",
        R"([{"action": "text", "at": [1, 1], "text": "x", "textOptions": {"face": {"tdf": "x.tdf", "font": "X"}}}])",
        R"([{"action": "applyTextStyle", "style": "chrome"}])",
        R"([{"action": "applyTextStyle", "style": {"file": "x.style.json"}}])",
        R"([{"action": "placeStamp", "stamp": "x", "at": [0, 0]}])",
        R"([{"action": "select", "rect": [0, 0, 3, 3]}, {"action": "saveToLibrary", "stamp": "x", "category": "c"}])",
        // a locked layer: drawn on, unlocked, moved in the stack, removed,
        // drawn on between an unlock and a lock
        R"([{"action": "setActiveLayer", "layer": "sky"}, {"action": "setCells", "cells": [[0, 0, "x"]]}])",
        R"([{"action": "setActiveLayer", "layer": "sky"}, {"action": "layerProperties", "locked": false}])",
        R"([{"action": "setActiveLayer", "layer": "sky"}, {"action": "raiseLayer"}])",
        R"([{"action": "setActiveLayer", "layer": "sky"}, {"action": "deleteLayer"}])",
        R"([{"action": "setActiveLayer", "layer": "sky"}, {"action": "bakeLayer"}])",
        R"([{"action": "canvasSize", "size": [90, 40], "anchor": "bottom-right"}])",
        R"([{"action": "remapColours", "map": "0=1,8=2,15=3", "scope": "document"},
            {"action": "select", "rect": [0, 0, 3, 3]}, {"action": "cropToSelection"}])",
        // a generator's layer
        R"([{"action": "setActiveLayer", "layer": "stars"}, {"action": "bakeLayer"}])",
        R"([{"action": "setActiveLayer", "layer": "stars"}, {"action": "deleteLayer"}])",
        R"([{"action": "setActiveLayer", "layer": "stars"}, {"action": "layerProperties", "rename": "x"}])",
        R"([{"action": "setActiveLayer", "layer": "stars"}, {"action": "move", "by": [1, 0]}])",
    };
    for (const char* s : steps) {
        INFO(s);
        const QJsonArray list = QJsonDocument::fromJson(s).array();
        REQUIRE_FALSE(list.isEmpty());
        const QJsonObject r = bwmcp::callTool(piece, "apply_steps", {{"steps", list}});
        INFO(textOf(r));
        CHECK(r["isError"].toBool());
        CHECK(piece.state().project == before.project);
        CHECK(piece.state().revision == before.revision);
    }
}

TEST_CASE("an agent's save doesn't undo what something else wrote", "[mcp]") {
    const QTemporaryDir dir;
    const fs::path project = fs::path(dir.path().toStdString()) / "p";
    bw::project::writeDirectory(bw::project::read(sample(dir)), project);
    bwmcp::FilePiece piece(project);
    REQUIRE_FALSE(bwmcp::callTool(piece, "add_layer", json(R"({"name": "Comet", "cells": [[1, 1, "*"]]})"))["isError"].toBool());
    fs::path script;
    for (const auto& f : fs::recursive_directory_iterator(project))
        if (f.path().filename() == "stars.sh")
            script = f.path();
    REQUIRE_FALSE(script.empty());
    std::ofstream(script, std::ios::app) << "# mine\n";
    const auto size = fs::file_size(script);
    CHECK(bwmcp::callTool(piece, "save", {})["isError"].toBool());
    CHECK(fs::file_size(script) == size);
}

TEST_CASE("an agent's session over stdio", "[mcp]") {
    const QTemporaryDir dir;
    const fs::path path = sample(dir);
    QProcess cli;
    cli.start(QStringLiteral(BW_CLI), {"mcp", "--file", QString::fromStdString(path.string())});
    REQUIRE(cli.waitForStarted());
    const auto ask = [&](const QByteArray& line) -> QJsonValue {
        cli.write(line + "\n");
        while (!cli.canReadLine())
            if (!cli.waitForReadyRead(30000))
                return {};
        return QJsonDocument::fromJson(cli.readLine()).object();
    };
    CHECK(ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})")
              ["result"]["protocolVersion"].toString() == "2025-06-18");
    cli.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
    CHECK(ask(QByteArray(int(bwmcp::kMaxMessageBytes) + 1, 'x'))["error"]["code"].toInt() == -32600);
    CHECK(ask(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})")["result"]["tools"].toArray().size() == 9);
    CHECK(ask(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"add_layer","arguments":{"name":"Comet","above":"stars","cells":[[30,2,"*",15]]}}})")
              ["result"]["isError"].toBool(true) == false);
    const QJsonValue drawn = ask(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"render","arguments":{}}})");
    CHECK(QByteArray::fromBase64(drawn["result"]["content"][0]["data"].toString().toLatin1()).startsWith("\x89PNG"));
    CHECK(ask(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"save","arguments":{}}})")
              ["result"]["isError"].toBool(true) == false);
    cli.closeWriteChannel();
    REQUIRE(cli.waitForFinished(30000));
    CHECK(cli.exitCode() == 0);

    const bw::project::Project saved = bw::project::read(path);
    REQUIRE(saved.layers.size() == 10);
    CHECK(saved.layers[2].props.name == "Comet");
    CHECK(saved.layers[2].cells.at(30, 2).ch == bw::Glyph(U'*'));
}
