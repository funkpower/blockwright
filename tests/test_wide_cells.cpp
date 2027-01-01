// .cells format version 2 and project format 4.0: wide pairs and clusters in
// a layer's cells (PLAN §16, Project format), the limits and every refusal,
// and version 1 written as before for a layer without them.

#include "blockwright/project.h"
#include "blockwright/glyph.h"
#include "blockwright/text_style.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <zip.h>
#include <zstd.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace bw;
using namespace bwtest;
using bw::project::Entries;
using bw::project::Project;
using bw::project::ProjectError;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

const Glyph kCont = Glyph::continuation();

Cell cell(Glyph ch, std::uint8_t fg = 7, std::uint8_t bg = 0) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(fg);
    c.bg = Color::indexed(bg);
    return c;
}

Glyph cluster(std::vector<char32_t> cps) {
    const std::optional<Glyph> g = clusterPool().intern(cps, PoolCap::Capped);
    REQUIRE(g);
    REQUIRE(g->isCluster());
    return *g;
}

std::string u32(std::uint32_t v) {
    std::string out;
    for (int i = 0; i < 4; ++i)
        out += char((v >> (8 * i)) & 0xff);
    return out;
}

// The 14 bytes of one cell: the code point field, a palette foreground and
// background, attributes and flags.
std::string record(std::uint32_t field, int flags = 0, int fg = 7, int bg = 0, int attrs = 0) {
    std::string r = u32(field);
    r += char(0);
    r += char(fg);
    r += std::string(2, '\0');
    r += char(0);
    r += char(bg);
    r += std::string(2, '\0');
    r += char(attrs);
    r += char(flags);
    return r;
}
std::string lead(char32_t cp = U'中') { return record(std::uint32_t(cp)); }
std::string cont(int flags = 0, int fg = 7) { return record(0, 0x02 | flags, fg); }
std::string clusterCell(std::uint32_t index, int flags = 0) { return record(index, 0x04 | flags); }
std::string blank() { return record(U' '); }

// A cluster table: its count and each entry.
std::string table(const std::vector<std::vector<std::uint32_t>>& entries) {
    std::string out = u32(std::uint32_t(entries.size()));
    for (const auto& e : entries) {
        out += char(e.size());
        for (std::uint32_t cp : e)
            out += u32(cp);
    }
    return out;
}
const std::vector<std::uint32_t> kAcute{U'e', 0x301};

// A .cells file of `version` around `content`, compressed as it is.
std::string rawCells(std::uint32_t w, std::uint32_t h, const std::string& content, int version = 2) {
    std::string out = "BWCL";
    out += char(version);
    out += std::string(3, '\0');
    out += u32(w) + u32(h);
    std::string frame(ZSTD_compressBound(content.size()), '\0');
    frame.resize(ZSTD_compress(frame.data(), frame.size(), content.data(), content.size(), 3));
    return out + frame;
}

void refused(const std::string& data, const std::string& why) {
    INFO(why);
    CHECK_THROWS_AS(project::decodeCells(data), ProjectError);
    CHECK_THROWS_WITH(project::decodeCells(data), ContainsSubstring(why));
}

std::string version(const std::string& cells) { return cells.substr(4, 4); }

Project oneLayer(const Canvas& cells) {
    Project p;
    p.layers = LayerStack(cells.width(), cells.height());
    Layer l = makeLayer(LayerKind::Cells, cells.width(), cells.height(), "art");
    l.cells = cells;
    p.layers.add(std::move(l));
    return p;
}

std::string manifestVersion(const Entries& e) {
    const std::string& m = e.at("manifest.json");
    return QJsonDocument::fromJson(QByteArray(m.data(), qsizetype(m.size())))
        .object()
        .value("version")
        .toString()
        .toStdString();
}

// A canvas with a pair of each kind: palette, RGB, transparent, a cluster
// lead; clusters, one used twice; and a lone wide cell.
Canvas widePiece() {
    Canvas c(8, 3);
    c.at(0, 0) = cell(U'中', 14, 1);
    c.at(1, 0) = cell(kCont, 14, 1);
    c.at(2, 0) = cell(cluster({U'e', 0x301}));
    c.at(3, 0) = cell(cluster({U'♥', 0xFE0F}), 12);
    c.at(4, 0) = cell(cluster({U'e', 0x301}), 3);
    c.at(0, 1) = cell(U'中');
    c.at(0, 1).fg = c.at(0, 1).bg = Color::fromRgb({250, 128, 0});
    c.at(1, 1) = c.at(0, 1);
    c.at(1, 1).ch = kCont;
    c.at(3, 1) = cell(U'国');
    c.at(3, 1).transparent = true;
    c.at(4, 1) = c.at(3, 1);
    c.at(4, 1).ch = kCont;
    c.at(6, 1) = cell(cluster({U'👍', 0x1F3FD}), 11, 2);
    c.at(6, 1).attrs = attr::Blink;
    c.at(7, 1) = c.at(6, 1);
    c.at(7, 1).ch = kCont;
    c.at(2, 2) = cell(U'中');  // a lone wide cell is a code point
    return c;
}

} // namespace

TEST_CASE("a layer with pairs and clusters round-trips as .cells version 2", "[wide][cells]") {
    const Canvas c = widePiece();
    const std::string data = project::encodeCells(c);
    CHECK(version(data) == std::string("\x02\0\0\0", 4));
    const Canvas back = project::decodeCells(data);
    CHECK(back == c);
    for (int y = 0; y < c.height(); ++y)
        for (int x = 0; x < c.width(); ++x)
            CHECK(identical(back.at(x, y), c.at(x, y)));

    // the table holds each cluster once, in the order the cells first use them
    const std::string frame = data.substr(16);
    std::string raw(ZSTD_getFrameContentSize(frame.data(), frame.size()), '\0');
    raw.resize(ZSTD_decompress(raw.data(), raw.size(), frame.data(), frame.size()));
    const std::size_t cells = 8 * 3 * 14;
    CHECK(raw.substr(cells) ==
          table({kAcute, {U'♥', 0xFE0F}, {U'👍', 0x1F3FD}}));
    CHECK(raw.substr(14, 14) == record(0, 0x02, 14, 1));  // the continuation of 中
    CHECK(raw.substr(4 * 14, 4) == u32(0));  // the second e + U+0301: entry 0 again
}

TEST_CASE("a .cells version 2 refuses every malformed cell and table", "[wide][cells][safety]") {
    const std::string none = table({});
    refused(rawCells(2, 1, blank() + blank() + none), "no wide glyph or cluster");
    refused(rawCells(2, 1, lead() + cont()), "no cluster table");
    refused(rawCells(2, 1, lead() + cont() + none + "x"), "bytes after the cluster table");
    refused(rawCells(2, 1, lead() + cont() + u32(1)), "the cluster table is short");
    refused(rawCells(2, 1, clusterCell(0) + blank() + u32(1) + char(2) + u32(U'e')), "the cluster table is short");

    // the table's entries
    refused(rawCells(1, 1, clusterCell(0) + table({{U'e'}})), "has 1 code points, not 2 to 16");
    std::vector<std::uint32_t> long17{U'a'};
    long17.resize(17, 0x301);
    refused(rawCells(1, 1, clusterCell(0) + table({long17})), "has 17 code points");
    refused(rawCells(1, 1, clusterCell(0) + table({{U'e', 0xD800}})), "a code point a cluster can't");
    refused(rawCells(1, 1, clusterCell(0) + table({{U'e', 0x110000}})), "a code point a cluster can't");
    refused(rawCells(1, 1, clusterCell(0) + table({{U'e', 0x1B}})), "a code point a cluster can't");
    refused(rawCells(1, 1, clusterCell(0) + table({{0x85, 0x301}})), "a code point a cluster can't");
    refused(rawCells(2, 1, clusterCell(0) + clusterCell(1) + table({kAcute, kAcute})), "repeats an earlier one");
    refused(rawCells(2, 1, clusterCell(0) + blank() + table({kAcute, {U'a', 0x301}})), "cluster 1 is never used");

    // the cells' uses of it
    refused(rawCells(1, 1, clusterCell(1) + table({kAcute})), "uses cluster 1 of 1");
    refused(rawCells(2, 1, clusterCell(1) + clusterCell(0) + table({kAcute, {U'a', 0x301}})),
            "uses cluster 1 before cluster 0");

    // flags
    refused(rawCells(2, 1, lead() + record(0, 0x06) + none), "both a continuation and a cluster");
    refused(rawCells(2, 1, lead() + cont(0x08) + none), "an unknown flag");
    refused(rawCells(2, 1, lead() + record(0, 0x80) + none), "an unknown flag");
    refused(rawCells(2, 1, lead() + cont(), 1), "an unknown flag");  // a continuation in version 1
    refused(rawCells(1, 1, clusterCell(0), 1), "an unknown flag");

    // continuations
    refused(rawCells(2, 1, lead() + record(U'x', 0x02) + none), "a continuation, has a code point");
    refused(rawCells(2, 1, cont() + blank() + none), "has no lead to its left");
    refused(rawCells(2, 2, lead() + blank() + cont() + blank() + none), "cell 2, a continuation, has no lead");
    refused(rawCells(3, 1, lead() + cont() + cont() + none), "cell 2, a continuation, has no lead");
    refused(rawCells(2, 1, lead() + cont(0, 12) + none), "differs from its lead");
    refused(rawCells(2, 1, lead() + record(0, 0x02, 7, 1) + none), "differs from its lead");
    refused(rawCells(2, 1, lead() + record(0, 0x02, 7, 0, 1) + none), "differs from its lead");
    refused(rawCells(2, 1, lead() + cont(0x01) + none), "differs from its lead");
    refused(rawCells(2, 1, record(U'中', 0x01) + cont() + none), "differs from its lead");

    // a code point field in a version 2 cell is checked as in version 1
    refused(rawCells(2, 1, record(0x110000) + cont() + none), "not a Unicode character");
}

TEST_CASE("a project with a pair or a cluster is format 4.0, and one without keeps its version",
          "[wide][project][version]") {
    Canvas plain(4, 2);
    plain.at(0, 0) = cell(U'中');
    const Entries before = project::encode(oneLayer(plain));
    CHECK(manifestVersion(before) == std::to_string(project::kFormatMajor) + "." + std::to_string(project::kFormatMinor));

    Canvas pair = plain;
    pair.at(1, 0) = cell(kCont);
    const Entries wide = project::encode(oneLayer(pair));
    CHECK(manifestVersion(wide) == "4.0");
    CHECK(project::decode(wide).layers == oneLayer(pair).layers);

    Canvas clustered = plain;
    clustered.at(3, 1) = cell(cluster({U'e', 0x301}));
    CHECK(manifestVersion(project::encode(oneLayer(clustered))) == "4.0");

    // 4.0 implies every 3.x and 2.x minor: a Glow on a cells layer (3.0)
    Project glow = oneLayer(pair);
    TextStyle style;
    style.effects.push_back(Effect{true, GlowEffect{}});
    glow.layers[0].props.style = style;
    const Entries glowing = project::encode(glow);
    CHECK(manifestVersion(glowing) == "4.0");
    CHECK(project::decode(glowing).layers == glow.layers);
}

TEST_CASE("a project without pairs or clusters writes the entries it was read from", "[wide][project][golden]") {
    // the samples and a test project, saved by builds before version 2:
    // every entry the writer writes is the file as it was (the samples' cells
    // in raw frames, as bw-make-samples writes them)
    for (const char* name : {"01-layers-showcase"}) {
        INFO(name);
        const fs::path dir = fs::path(BW_SAMPLES_SOURCE) / name;
        const Entries e = project::encode(project::read(dir), project::CellsFrame::Raw);
        std::size_t cells = 0;
        for (const auto& [path, bytes] : e) {
            INFO(path);
            CHECK(bytes == readFile(dir / path));
            cells += path.ends_with(".cells");
        }
        CHECK(cells > 0);
    }

    // a project an older build wrote (its manifest at 1.0, which this
    // build writes as 1.3): its cells as they were
    const fs::path bwp = dataDir() / "projects" / "unwritable.bwp";
    const Entries e = project::encode(project::read(bwp));
    int err = 0;
    zip_t* z = zip_open(bwp.string().c_str(), ZIP_RDONLY, &err);
    REQUIRE(z);
    std::size_t cells = 0;
    for (const auto& [path, bytes] : e) {
        if (!path.ends_with(".cells"))
            continue;
        ++cells;
        INFO(path);
        zip_stat_t st;
        REQUIRE(zip_stat(z, path.c_str(), 0, &st) == 0);
        std::string on(st.size, '\0');
        zip_file_t* f = zip_fopen(z, path.c_str(), 0);
        REQUIRE(f);
        CHECK(zip_fread(f, on.data(), st.size) == zip_int64_t(st.size));
        zip_fclose(f);
        CHECK(bytes == on);
    }
    zip_close(z);
    CHECK(cells > 0);
}
