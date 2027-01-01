// IRC in 16 colours (#496): the fold to mIRC 0-15, the swatches, what is
// sent, the irc-fold lint note and the project's "ircColours".

#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/lint_rules.h"
#include "blockwright/mirc.h"
#include "blockwright/project.h"
#include "blockwright/target.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cctype>
#include <climits>

using namespace bw;
namespace fs = std::filesystem;

namespace {

Color mircRgb(int i) {
    const std::uint32_t v = irc::kMircRgb[std::size_t(i)];
    return Color::fromRgb({std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v)});
}

// Every ^C colour number in an IRC line.
std::vector<int> colourNumbers(const std::string& line) {
    std::vector<int> out;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] != '\x03')
            continue;
        const auto number = [&](std::size_t& at) {
            int n = -1;
            for (int k = 0; k < 2 && at < line.size() && std::isdigit(static_cast<unsigned char>(line[at])); ++k, ++at)
                n = (n < 0 ? 0 : n * 10) + (line[at] - '0');
            return n;
        };
        std::size_t at = i + 1;
        if (const int f = number(at); f >= 0) {
            out.push_back(f);
            if (at + 1 < line.size() && line[at] == ',' && std::isdigit(static_cast<unsigned char>(line[at + 1]))) {
                ++at;
                out.push_back(number(at));
            }
        }
    }
    return out;
}

// A row of RGB cells: mIRC 77 on 40, the six that share an RGB with one of
// 0-15, and an indexed cell.
Canvas extended() {
    Canvas c(9, 1);
    const int fgs[] = {77, 52, 54, 58, 62, 88, 98, 33};
    for (int x = 0; x < 8; ++x) {
        c.at(x, 0).ch = U'▓';
        c.at(x, 0).fg = mircRgb(fgs[x]);
        c.at(x, 0).bg = mircRgb(40);
    }
    c.at(8, 0).ch = U'A';
    c.at(8, 0).fg = Color::indexed(14);
    c.at(8, 0).bg = Color::indexed(1);
    return c;
}

QJsonObject object(const std::string& text) { return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object(); }
std::string json(const QJsonObject& o) { return QJsonDocument(o).toJson().toStdString(); }

} // namespace

TEST_CASE("IRC text in 16 colours sends mIRC 77 as one of 0-15, the export, view and meter agreeing",
          "[irc-colours][irc]") {
    const Canvas canvas = extended();
    // 99: mIRC 77 goes as itself
    const Canvas all = irc::sentCanvas(canvas, true, Target::Irc);
    const std::string line99 = irc::exportCanvas(all).at(0);
    CHECK(line99.find("\x03" "77,40") != std::string::npos);

    const Canvas sent = irc::sentCanvas(canvas, true, Target::Irc, IrcColours::Mirc16);
    const std::vector<std::string> lines = irc::exportCanvas(sent);
    REQUIRE(lines.size() == 1);
    const std::vector<int> numbers = colourNumbers(lines[0]);
    REQUIRE_FALSE(numbers.empty());
    for (const int n : numbers)
        CHECK(n < 16);
    // the meter's line and the IRC view's are the export's
    CHECK(irc::encodeLine(sent, 0).text == lines[0]);
    const irc::View view = irc::ircView(sent);
    for (const irc::ShownCell& s : irc::decodeLine(lines[0])) {
        CHECK(s.cell.fg < 16);
        CHECK(s.cell.bg < 16);
    }
    // the view shows what an indexed canvas of the folded colours shows
    Canvas folded = canvas;
    for (int x = 0; x < folded.width(); ++x) {
        folded.at(x, 0).fg = irc::fold16(folded.at(x, 0).fg);
        folded.at(x, 0).bg = irc::fold16(folded.at(x, 0).bg);
    }
    CHECK(irc::exportCanvas(irc::sentCanvas(folded, true, Target::Irc)) == lines);
    CHECK(irc::ircView(folded).canvas == view.canvas);
    // an indexed cell is sent the same either way
    CHECK(irc::sentCell(canvas.at(8, 0), true, Target::Irc, IrcColours::Mirc16) == canvas.at(8, 0));
    // a transparent cell too
    Cell clear;
    clear.transparent = true;
    clear.fg = mircRgb(77);
    CHECK(irc::sentCell(clear, true, Target::Irc, IrcColours::Mirc16) == clear);
}

// Every golden piece is indexed only, so it sends golden-irc's bytes in 16
// colours as in 99.
TEST_CASE("golden pieces send golden-irc's bytes in 16 colours", "[irc-colours][irc]") {
    std::vector<fs::path> pieces;
    for (const auto& e : fs::directory_iterator(bwtest::dataDir() / "golden"))
        if (e.path().extension() == ".ans")
            pieces.push_back(e.path());
    std::sort(pieces.begin(), pieces.end());
    REQUIRE(pieces.size() >= 12);
    for (const auto& p : pieces) {
        DYNAMIC_SECTION(p.filename().string()) {
            const std::string want = bwtest::readFile(bwtest::dataDir() / "golden-irc" / (p.stem().string() + ".txt"));
            const AnsiDocument doc = parseAnsi(bwtest::readFile(p));
            CHECK(irc::joinLines(irc::exportCanvas(irc::sentCanvas(doc.canvas, doc.ice, Target::Irc,
                                                                   IrcColours::Mirc16))) == want);
        }
    }
}

TEST_CASE("a project keeps its IRC colours; one without the key, or another number, is 99",
          "[irc-colours][project]") {
    using project::Project;
    AnsiDocument d;
    d.canvas = Canvas(4, 2);
    Project p = project::fromAnsi(d);
    p.target = Target::Irc;
    project::Entries e = project::encode(p);
    const QJsonObject all = object(e.at("manifest.json"));
    CHECK_FALSE(all.contains("ircColours"));
    CHECK(project::decode(e).ircColours == IrcColours::Mirc99);

    p.ircColours = IrcColours::Mirc16;
    e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));
    CHECK(m.value("ircColours").toInt() == 16);
    // a preference: no version bump
    CHECK(m.value("version") == all.value("version"));
    Project back = project::decode(e);
    CHECK(back.ircColours == IrcColours::Mirc16);
    CHECK(back.target == Target::Irc);
    CHECK(back.layers == p.layers);
    // kept under the other targets, where it does nothing
    p.target = Target::Ansi;
    CHECK(project::decode(project::encode(p)).ircColours == IrcColours::Mirc16);

    // an older build drops the key and reads the same cells
    m.remove("ircColours");
    e["manifest.json"] = json(m);
    back = project::decode(e);
    CHECK(back.ircColours == IrcColours::Mirc99);
    CHECK(back.layers == p.layers);

    for (const double other : {99.0, 15.0, 256.0, 16.5, -16.0}) {
        INFO(other);
        m["ircColours"] = other;
        e["manifest.json"] = json(m);
        Project read;
        REQUIRE_NOTHROW(read = project::decode(e));
        CHECK(read.ircColours == IrcColours::Mirc99);
    }
    for (const QJsonValue bad : {QJsonValue("16"), QJsonValue(true), QJsonValue(QJsonValue::Null)}) {
        m["ircColours"] = bad;
        e["manifest.json"] = json(m);
        CHECK_THROWS_AS(project::decode(e), project::ProjectError);
    }
}
