// Bold, italic and underline under the IRC target (#350 slice 3a): the
// attribute bits in a project (format 5.0) and their refusals, the encoder's
// ^B ^] ^_ and decodeLine reading them back, the sender's view, the lint, and
// the formats that can't hold them, and the #360 review's findings.

#include "blockwright/ansi.h"
#include "blockwright/brush.h"
#include "blockwright/brushes/drawing.h"
#include "blockwright/brushes/form.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/lint_rules.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/selection.h"
#include "blockwright/xbin.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <string>
#include <vector>

using namespace bw;
using namespace bw::irc;
using bw::project::Entries;
using bw::project::Project;

namespace {

Cell cell(char32_t ch, std::uint8_t fg = Grey, std::uint8_t bg = Black, std::uint8_t attrs = 0) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    c.attrs = attrs;
    return c;
}

MircCell mirc(char32_t ch, std::uint8_t attrs = 0, std::uint8_t fg = 0, std::uint8_t bg = 1) {
    return MircCell{ch, fg, bg, attrs};
}

Project oneLayer(const Canvas& cells) {
    Project p;
    p.layers = LayerStack(cells.width(), cells.height());
    Layer l = makeLayer(LayerKind::Cells, cells.width(), cells.height(), "art");
    l.cells = cells;
    p.layers.add(std::move(l));
    return p;
}

QJsonObject manifest(const Entries& e) {
    const std::string& m = e.at("manifest.json");
    return QJsonDocument::fromJson(QByteArray(m.data(), qsizetype(m.size()))).object();
}

void setVersion(Entries& e, const char* v) {
    QJsonObject o = manifest(e);
    o["version"] = v;
    e["manifest.json"] = QJsonDocument(o).toJson(QJsonDocument::Indented).toStdString();
}

} // namespace

TEST_CASE("a project with bold, italic or underline is format 5.0 and reads back", "[irc][attrs][project]") {
    Canvas plain(4, 1);
    plain.at(0, 0) = cell(U'A', Grey, Black, attr::Blink);
    const Entries before = project::encode(oneLayer(plain));
    CHECK(manifest(before).value("version").toString().toStdString() ==
          std::to_string(project::kFormatMajor) + "." + std::to_string(project::kFormatMinor));

    for (const std::uint8_t a : {attr::Bold, attr::Italic, attr::Underline}) {
        Canvas c = plain;
        c.at(2, 0) = cell(U'B', Yellow, Blue, a);
        const Entries e = project::encode(oneLayer(c));
        CHECK(manifest(e).value("version").toString() == "5.0");
        const Project back = project::decode(e);
        CHECK(back.layers == oneLayer(c).layers);
        CHECK(back.layers[0].cells.at(2, 0).attrs == a);
    }
}

TEST_CASE("formatting in a project before 5.0 is cleared on load, and counted", "[irc][attrs][project]") {
    // no build before 5.0 wrote it, so it is a stray bit, not formatting
    Canvas c(2, 1);
    c.at(1, 0) = cell(U'x', Grey, Black, attr::Underline);
    Canvas plain = c;
    plain.at(1, 0).attrs = 0;
    Entries e = project::encode(oneLayer(c));
    for (const char* v : {"4.0", "3.0", "1.8"}) {
        INFO(v);
        setVersion(e, v);
        project::ReadNotes notes;
        CHECK(project::decode(e, &notes).layers == oneLayer(plain).layers);
        CHECK(notes.strayAttributes == 1);
    }
    setVersion(e, "5.1");  // a newer minor reads
    project::ReadNotes notes;
    CHECK(project::decode(e, &notes).layers == oneLayer(c).layers);
    CHECK(notes.strayAttributes == 0);
}

TEST_CASE("an encoded row with formatting reads back as its cells", "[irc][attrs][encode][view]") {
    const std::uint8_t attrs[] = {0, attr::Bold, attr::Italic, attr::Underline, attr::Bold | attr::Underline,
                                  attr::Italic | attr::Underline, attr::Bold | attr::Italic};
    std::vector<MircCell> row;
    for (int i = 0; i < 40; ++i)
        // never a glyph in its own background, which draws as a blank
        row.push_back(mirc(char32_t(U'A' + i % 26), attrs[(i * 5) % 7], std::uint8_t((i / 3) % 16),
                           std::uint8_t(((i / 3) % 16 + 1 + (i / 7) % 15) % 16)));
    const std::string line = encodeMircRow(row);
    const auto back = decodeLine(line);
    REQUIRE(back.size() == row.size());
    for (std::size_t i = 0; i < row.size(); ++i) {
        INFO(i);
        CHECK(back[i].cell.ch == row[i].ch);
        CHECK(back[i].cell.attrs == row[i].attrs);
        CHECK(back[i].cell.fg == row[i].fg);
        CHECK(back[i].cell.bg == row[i].bg);
    }
}

TEST_CASE(".ans, XBIN and BIN report the formatting they leave out", "[irc][attrs][ansi]") {
    AnsiDocument doc;
    doc.canvas = Canvas(5, 1);
    doc.canvas.at(0, 0) = cell(U'A', Grey, Black, attr::Bold);
    doc.canvas.at(1, 0) = cell(U'B', Grey, Black, attr::Italic | attr::Underline);
    doc.canvas.at(2, 0) = cell(U'C', Grey, Black, attr::Blink);  // not formatting
    doc.canvas.at(3, 0) = cell(U'D', Grey, Black, attr::Bold);
    doc.canvas.at(3, 0).transparent = true;  // not drawn
    CHECK(formattedCellCount(doc.canvas) == 2);
    for (const ArtFormat f : {ArtFormat::Ansi, ArtFormat::Xbin, ArtFormat::Bin}) {
        const AnsiOutput out = writeArt(doc, f);
        CHECK(out.formattingDropped == 2);
        CHECK(out.lossy());
    }
    AnsiDocument plain;
    plain.canvas = Canvas(2, 1);
    CHECK(writeAnsi(plain).formattingDropped == 0);
}
