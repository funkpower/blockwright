// Generator layers (generator.h): the spec and its input, reading the
// output, and running a program for a layer's cells; the CLI's reading of a
// generator's directory (cli/generators.h).

#include "blockwright/ansi.h"
#include "blockwright/composite.h"
#include "blockwright/generator.h"
#include "blockwright/palette.h"
#include "blockwright/project.h"

#include "generators.h"
#include "read_file.h"
#include "fs_quirks.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <QDir>
#include <QLibraryInfo>
#include <QVersionNumber>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonObject>

#ifndef _WIN32
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace bw;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::EndsWith;
namespace fs = std::filesystem;
namespace gen = bw::generator;

namespace {

using Files = std::map<std::string, std::string>;

// A 4x2 project with one cells layer of dots.
project::Project dotsProject() {
    Canvas c(4, 2);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x)
            c.at(x, y) = Cell{U'.', Color::indexed(7), Color::indexed(0), 0, false};
    AnsiDocument doc;
    doc.canvas = c;
    doc.ice = false;
    return project::fromAnsi(doc);
}

// A generator whose gen.sh is `script`, run by sh.
Files shGenerator(const std::string& script, const std::string& extraSpec = "") {
    return {{"generator.json", R"({"command": ["sh", "gen.sh"])" + extraSpec + "}"}, {"gen.sh", script}};
}

const gen::RunOptions quick{std::chrono::milliseconds(10'000)};

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "generator" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("generator.json is read strictly and written back as it reads", "[generator]") {
    const gen::Spec s = gen::parseSpec(R"({"command": ["python3", "scene.py", "--only", "sky"], "key": 0})");
    CHECK(s.command == std::vector<std::string>{"python3", "scene.py", "--only", "sky"});
    CHECK(s.key == std::uint8_t{0});
    CHECK(gen::parseSpec(gen::specJson(s)) == s);

    // no key, a null key and keys it doesn't know
    CHECK_FALSE(gen::parseSpec(R"({"command": ["x"]})").key);
    CHECK_FALSE(gen::parseSpec(R"({"command": ["x"], "key": null, "newer": {"a": 1}})").key);
    const gen::Spec noKey{{"./gen.sh"}, std::nullopt};
    CHECK(gen::parseSpec(gen::specJson(noKey)) == noKey);
    CHECK(gen::parseSpec(R"({"command": ["x"], "key": 15})").key == std::uint8_t{15});

    for (const char* bad : {
             "",
             "[]",
             "not json",
             R"({})",
             R"({"command": "sh gen.sh"})",
             R"({"command": []})",
             R"({"command": [""]})",
             R"({"command": ["sh", 3]})",
             R"({"command": ["sh"], "key": 16})",
             R"({"command": ["sh"], "key": -1})",
             R"({"command": ["sh"], "key": 1.5})",
             R"({"command": ["sh"], "key": "4"})",
             R"({"command": ["sh"], "command": ["rm"]})",
             R"({"command": ["sh"], "x": {"a": 1, "a": 2}})",
         })
        CHECK_THROWS_AS(gen::parseSpec(bad), gen::GeneratorError);
    CHECK_THROWS_AS(gen::parseSpec(std::string(R"({"command": ["sh\u0000x"]})")), gen::GeneratorError);
    // over the JSON limit projects read by
    const std::string big = R"({"command": ["sh"], "pad": ")" + std::string(project::kMaxJsonBytes, 'x') + "\"}";
    CHECK_THROWS_AS(gen::parseSpec(big), gen::GeneratorError);
}

// The runs below use sh.
#ifndef _WIN32

TEST_CASE("a generator that fails, hangs or floods leaves the project as it was", "[generator][run]") {
    project::Project p = dotsProject();
    const LayerId id = gen::add(p, shGenerator("printf ok\n"), "g", quick);
    const project::Project good = p;
    const std::string script = gen::directory(id) + "gen.sh";
    const auto refreshFails = [&](const std::string& body, const std::string& why,
                                  gen::RunOptions opts = quick) {
        INFO(body);
        project::Project q = good;
        q.files[script] = body;
        const project::Project before = q;
        CHECK_THROWS_WITH(gen::refresh(q, id, opts),
                          ContainsSubstring("layer " + std::to_string(id) + " (g): ") && ContainsSubstring(why));
        CHECK(q == before);
    };
    refreshFails("echo oops >&2; exit 2\n", "sh exited with status 2:\noops");
    refreshFails("exit 1\n", "sh exited with status 1");
    refreshFails("kill -9 $$\n", "sh crashed");
    // a program that names its own file by its full path, as Python's
    // traceback does, names it from the generator's directory, not from the
    // random temporary copy it ran in, written as given or with links
    // resolved; the directory itself is named as the generator's (#441)
    const auto namesNoTempDir = [&] {
        project::Project q = good;
        q.files[script] = "echo \"File $PWD/gen.sh, line 1\" >&2; echo \"in $(pwd -P)\" >&2;"
                          " echo \"File $(pwd -P)/sub/x.py\" >&2; echo \"left $(pwd -P).\" >&2; exit 4\n";
        try {
            gen::refresh(q, id, quick);
            FAIL("no throw");
        } catch (const gen::GeneratorError& e) {
            const std::string what = e.what();
            CHECK_THAT(what, EndsWith("sh exited with status 4:\nFile ./gen.sh, line 1\nin <generator dir>\n"
                                      "File ./sub/x.py\nleft <generator dir>."));
            CHECK(what.find(QDir::tempPath().toStdString()) == std::string::npos);
            CHECK(what.find(QFileInfo(QDir::tempPath()).canonicalFilePath().toStdString()) == std::string::npos);
        }
    };
    namesNoTempDir();
    {
        // under a TMPDIR reached through a link, as macOS's /var is, the
        // program sees the resolved path
        QTemporaryDir real;
        REQUIRE(real.isValid());
        const fs::path base(QFile::encodeName(real.path()).toStdString());
        fs::create_directory(base / "real");
        fs::create_directory_symlink(base / "real", base / "link");
        const QByteArray oldTmp = qgetenv("TMPDIR");
        const bool hadTmp = qEnvironmentVariableIsSet("TMPDIR");
        qputenv("TMPDIR", QFile::encodeName(QString::fromStdString((base / "link").string())));
        struct Restore {
            QByteArray old;
            bool had;
            ~Restore() { had ? qputenv("TMPDIR", old) : qunsetenv("TMPDIR"); }
        } restore{oldTmp, hadTmp};
        // Qt before 6.9.2 resolves TMPDIR's links in QDir::tempPath(), so
        // the program never sees the link there
        if (QLibraryInfo::version() < QVersionNumber(6, 9, 2))
            REQUIRE(QDir::tempPath() == QFileInfo(QDir::tempPath()).canonicalFilePath());
        else
            REQUIRE(QDir::tempPath() != QFileInfo(QDir::tempPath()).canonicalFilePath());
        INFO("TMPDIR through a link");
        namesNoTempDir();
    }
    // the end of a long stderr, from a line start
    refreshFails("i=0; while [ $i -lt 400 ]; do echo \"line $i of the noise\" >&2; i=$((i+1)); done; exit 5\n",
                 "status 5:\nline ");
    {
        project::Project q = good;
        q.files[script] = "i=0; while [ $i -lt 400 ]; do echo \"line $i\" >&2; i=$((i+1)); done; exit 5\n";
        try {
            gen::refresh(q, id, quick);
            FAIL("no throw");
        } catch (const gen::GeneratorError& e) {
            const std::string what = e.what();
            CHECK(what.ends_with("line 399"));
            CHECK(what.find("line 0\n") == std::string::npos);
            CHECK(what.size() < 2200);
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    refreshFails("exec sleep 30\n", "took longer than 300 ms; stopped", gen::RunOptions{std::chrono::milliseconds(300)});
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10));
    refreshFails("exec head -c " + std::to_string(gen::kMaxOutputBytes + 1000) + " /dev/zero\n",
                 "wrote more than " + std::to_string(gen::kMaxOutputBytes) + " bytes");

    // and a layer that isn't a generator, or a spec it can't read
    project::Project q = good;
    const LayerId base = q.layers.layers().front().props.id;
    CHECK_THROWS_WITH(gen::refresh(q, base, quick), ContainsSubstring("not a generator"));
    q.files.erase(gen::directory(id) + "generator.json");
    CHECK_THROWS_WITH(gen::refresh(q, id, quick), ContainsSubstring("has no scripts/"));
    CHECK(q.layers == good.layers);
}

TEST_CASE("a generator layer saves with its files and runs again after reopening", "[generator][project]") {
    project::Project p = dotsProject();
    Files files = shGenerator("cat sub/out.ans\n", R"(, "key": 0)");
    files["sub/out.ans"] = "\x1b[0;33m*\x1b[0m *";
    const LayerId id = gen::add(p, files, "stars", quick);
    const project::Project back = project::decode(project::encode(p));
    CHECK(back == p);
    const Layer& l = *back.layers.find(id);
    CHECK(l.props.kind == LayerKind::Generator);
    CHECK(l.cells.at(0, 0).ch == U'*');
    CHECK(l.cells.at(1, 0).transparent);
    // what a flat export writes includes the generator's cells
    const AnsiDocument flat = project::toAnsi(back);
    CHECK(flat.canvas.at(0, 0).ch == U'*');
    CHECK(flat.canvas.at(1, 0).ch == U'.');
    project::Project again = back;
    gen::refresh(again, id, quick);
    CHECK(again == back);
}

#endif

#ifndef _WIN32
TEST_CASE("a run leaves nothing it started running whichever way it ends", "[generator][run][process]") {
    // Each script starts a background child that writes its marker a second
    // later; by then the run is over, whichever way it ended, and the child
    // must be gone with it.
    const fs::path dir = scratch("descendants");
    const auto late = [&](const std::string& name) {
        return "(sleep 1; printf leaked > '" + (dir / name).string() + "') </dev/null >/dev/null 2>&1 &\n";
    };
    const gen::RunOptions brief{std::chrono::milliseconds(300)};
    project::Project p = dotsProject();
    CHECK_THROWS_WITH(gen::add(p, shGenerator(late("timeout") + "wait\n"), "g", brief),
                      ContainsSubstring("took longer than 300 ms; stopped"));
    CHECK_THROWS_WITH(gen::add(p, shGenerator(late("status") + "exit 3\n"), "g", quick),
                      ContainsSubstring("exited with status 3"));
    CHECK_THROWS_WITH(gen::add(p, shGenerator(late("crash") + "kill -9 $$\n"), "g", quick),
                      ContainsSubstring("crashed"));
    CHECK_THROWS_WITH(gen::add(p, shGenerator(late("flood") + "exec head -c " +
                                                  std::to_string(gen::kMaxOutputBytes + 1000) + " /dev/zero\n"),
                               "g", quick),
                      ContainsSubstring("wrote more than"));
    // a program that succeeds but leaves a child behind, this one still
    // holding stdout: the run takes what was written by the time the program
    // exited
    const std::string holder = "(sleep 1; printf leaked > '" + (dir / "success").string() + "') &\nprintf ok\n";
    const auto t0 = std::chrono::steady_clock::now();
    const LayerId id = gen::add(p, shGenerator(holder), "g", quick);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(900));
    CHECK(p.layers.find(id)->cells.at(0, 0).ch == U'o');

    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    for (const char* name : {"timeout", "status", "crash", "flood", "success"}) {
        INFO(name);
        CHECK_FALSE(fs::exists(dir / name));
    }
}

#endif
