// Projects (PLAN §6): the .cells codec, the manifest, every layer kind
// through zip and directory, snapshots, and flattening through the
// compositor.

#include "blockwright/project.h"
#include "blockwright/brushes/shading.h"
#include "blockwright/composite.h"
#include "blockwright/cp437.h"
#include "blockwright/lint.h"
#include "blockwright/ramp.h"
#include "blockwright/shapes.h"
#include "fifo_guard.h"
#include "fs_quirks.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <zip.h>
#include <zstd.h>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <future>
#include <memory>
#include <thread>
#endif
#if defined(__linux__)
#include <poll.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <thread>
#endif

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <csignal>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// An allocation a test makes fail: set, the next one on this thread throws
// std::bad_alloc (and clears it). The whole test binary allocates through
// this, which otherwise is malloc.
namespace bwtest {
thread_local bool failNextAllocation = false;
// While `allocations` is 0 or more, each allocation on this thread counts
// in it, and the one it counts as `failAllocation` (from 0) throws
// std::bad_alloc instead.
thread_local long allocations = -1;
thread_local long failAllocation = -1;
// While set, every allocation on this thread throws std::bad_alloc.
thread_local bool failAllocations = false;
// While not 0, an allocation on this thread of more bytes than this throws
// std::bad_alloc.
thread_local std::size_t largestAllocation = 0;
}

void* operator new(std::size_t size) {
    if (bwtest::failAllocations || (bwtest::largestAllocation && size > bwtest::largestAllocation))
        throw std::bad_alloc();
    if (bwtest::failNextAllocation) {
        bwtest::failNextAllocation = false;
        throw std::bad_alloc();
    }
    if (bwtest::allocations >= 0 && bwtest::allocations++ == bwtest::failAllocation)
        throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

#if defined(__linux__)
#include <dlfcn.h>

// The archives and open entries libzip hands the project code that aren't
// freed yet: zip_open takes an archive, zip_discard and a zip_close that
// succeeds give it back; zip_fopen_index takes an entry, zip_fclose gives it
// back. Kept without allocating, so a test counting allocations counts none
// here.
namespace bwtest {
struct Held {
    const void* at[64] = {};
    void take(const void* p) {
        for (const void*& a : at)
            if (!a) {
                a = p;
                return;
            }
    }
    void give(const void* p) {
        for (const void*& a : at)
            if (a == p)
                a = nullptr;
    }
    long count() const { return std::count_if(std::begin(at), std::end(at), [](const void* a) { return a; }); }
};
inline Held zips, zipFiles;
template <typename F>
F nextSymbol(const char* name) {
    return reinterpret_cast<F>(::dlsym(RTLD_NEXT, name));
}
} // namespace bwtest

extern "C" {
zip_t* zip_open(const char* path, int flags, int* err) {
    static const auto next = bwtest::nextSymbol<zip_t* (*)(const char*, int, int*)>("zip_open");
    zip_t* z = next(path, flags, err);
    if (z)
        bwtest::zips.take(z);
    return z;
}
int zip_close(zip_t* z) {
    static const auto next = bwtest::nextSymbol<int (*)(zip_t*)>("zip_close");
    const int r = next(z);
    if (r == 0)
        bwtest::zips.give(z);
    return r;
}
zip_file_t* zip_fopen_index(zip_t* z, zip_uint64_t i, zip_flags_t flags) {
    static const auto next = bwtest::nextSymbol<zip_file_t* (*)(zip_t*, zip_uint64_t, zip_flags_t)>("zip_fopen_index");
    zip_file_t* f = next(z, i, flags);
    if (f)
        bwtest::zipFiles.take(f);
    return f;
}
int zip_fclose(zip_file_t* f) {
    static const auto next = bwtest::nextSymbol<int (*)(zip_file_t*)>("zip_fclose");
    bwtest::zipFiles.give(f);
    return next(f);
}
void zip_discard(zip_t* z) {
    static const auto next = bwtest::nextSymbol<void (*)(zip_t*)>("zip_discard");
    bwtest::zips.give(z);
    next(z);
}
}
#endif

using namespace bw;
using bw::project::Entries;
using bw::project::Project;
using bw::project::ProjectError;
namespace fs = std::filesystem;

namespace {

Cell cell(char32_t ch, std::uint8_t fg, std::uint8_t bg, std::uint8_t attrs = 0) {
    return Cell{ch, Color::indexed(fg), Color::indexed(bg), attrs, false};
}

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "project" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void writeBytes(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << bytes;
}

std::string json(const QJsonObject& o) {
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Compact);
    return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

QJsonObject object(const std::string& text) {
    return QJsonDocument::fromJson(QByteArray(text.data(), static_cast<qsizetype>(text.size()))).object();
}

// The 14 bytes encodeCells writes for one cell: code point, foreground
// (kind, three bytes), background as the foreground, attributes, flags.
std::string cellRecord(std::uint32_t cp, int fgKind, int fg0, int fg1, int bgKind, int bg0, int bg1, int attrs,
                       int flags) {
    std::string r(14, '\0');
    for (int i = 0; i < 4; ++i)
        r[i] = char((cp >> (8 * i)) & 0xff);
    r[4] = char(fgKind);
    r[5] = char(fg0);
    r[6] = char(fg1);
    r[8] = char(bgKind);
    r[9] = char(bg0);
    r[10] = char(bg1);
    r[12] = char(attrs);
    r[13] = char(flags);
    return r;
}

// A .cells file around `records`, compressed as they are.
std::string rawCells(std::uint32_t w, std::uint32_t h, const std::string& records) {
    std::string out = "BWCL";
    out += std::string("\x01\0\0\0", 4);
    for (std::uint32_t v : {w, h})
        for (int i = 0; i < 4; ++i)
            out += char((v >> (8 * i)) & 0xff);
    std::string frame(ZSTD_compressBound(records.size()), '\0');
    frame.resize(ZSTD_compress(frame.data(), frame.size(), records.data(), records.size(), 3));
    return out + frame;
}

// A project with one layer of every kind and every field set away from
// its default.
Project everything() {
    Project p;
    p.layers = LayerStack(20, 8);

    Layer background = makeLayer(LayerKind::Cells, 20, 8, "Background");
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 20; ++x)
            background.cells.at(x, y) = cell(x % 2 ? kShadeLight : kShadeMedium, std::uint8_t(x % 16),
                                             std::uint8_t(y % 8), y == 3 ? attr::Blink : 0);
    background.cells.at(4, 4).fg = Color::fromRgb({0x12, 0x34, 0x56});
    background.cells.at(5, 4).bg = Color::fromRgb({0xfe, 0x01, 0x80});
    background.cells.at(6, 4).ch = U'\U0001F600';  // no CP437 byte: kept in the project
    p.layers.add(std::move(background));

    Layer scratchLayer = makeLayer(LayerKind::Cells, 2, 2, "gone");
    const LayerId gone = p.layers.add(std::move(scratchLayer));

    Layer px = makeLayer(LayerKind::Pixels, 6, 4, "moon", -2, 5);
    px.cells.at(0, 0) = setLayerPixel(px.cells.at(0, 0), false, Yellow);
    px.cells.at(1, 0) = setLayerPixel(px.cells.at(1, 0), true, White);
    px.cells.at(2, 1) = setLayerPixel(setLayerPixel(px.cells.at(2, 1), false, Red), true, Blue);
    px.props.alphaLocked = true;
    p.layers.add(std::move(px));

    Layer text = makeLayer(LayerKind::Text, 5, 1, "title", 3, 0);
    for (int x = 0; x < 5; ++x)
        text.cells.at(x, 0) = cell(U"HELLO"[x], White, Black);
    text.props.mode = LayerMode::CharsOnly;
    text.props.locked = true;
    p.layers.add(std::move(text), 1);

    Layer gen = makeLayer(LayerKind::Generator, 4, 3, "stars", 30, -1);
    gen.cells.at(1, 1) = cell(U'*', Yellow, Black);
    gen.props.visible = false;
    const LayerId genId = p.layers.add(std::move(gen));

    Layer ref = makeLayer(LayerKind::Reference, 20, 8, "sketch");
    ref.props.mode = LayerMode::ColoursOnly;
    p.layers.add(std::move(ref), 0);

    p.layers.remove(gone);  // so nextId is past an id no layer holds

    p.ice = false;
    Sauce s = Sauce::fresh(20, 8);
    s.title = "Moon \x82t\xE9";  // CP437: é, Θ
    s.author = "funkpower";
    s.group = "LRH";
    s.date = "20261023";
    s.font = "IBM VGA50";
    s.setIce(false);
    s.setLetterSpacing(2);
    s.setAspectRatio(2);
    s.comments = {"one", "two \xB0\xB1\xB2"};
    p.sauce = s;
    p.ircBudget = {"custom", 380};
    p.notes = "# brief\n\nA moon over steel.\n";
    p.snapshots = {{1, "first round"}, {2, std::string("\x1b[0m\0x", 6)}};
    p.files["refs/sketch.png"] = std::string("\x89PNG\r\n\x1a\n\0\1", 10);
    p.files["scripts/" + std::to_string(genId) + "/scene.py"] = "print('stars')\n";
    p.files["scripts/" + std::to_string(genId) + "/params.json"] = "{\"n\": 40}\n";
    p.files["thumbnail.png"] = "not really a png";
    p.files["log.md"] = "first pass: too dark\n";
    return p;
}

// A shaded steel field with a pixel layer cutting its shade cells in half,
// as PLAN §11's Phase 3 done-when draws it.
LayerStack shadeUnderPixels() {
    const Ramp steel = *findRamp("steel");
    constexpr int W = 80, H = 26;
    Canvas field(W, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            field.at(x, y) = stepRung(steel, Cell{}, y / 2).value_or(Cell{});
    LayerStack s = LayerStack::fromCanvas(field);
    Layer px = makeLayer(LayerKind::Pixels, W, H, "shapes");
    const auto put = [&](const Pixels& pixels, std::uint8_t colour) {
        for (const auto& [x, py] : pixels) {
            Cell& c = px.cells.at(x, py >> 1);
            c = setLayerPixel(c, (py & 1) != 0, colour);
        }
    };
    put(ellipseShape(5, 21, 30, 51, true, W, 2 * H), Black);
    put(rectShape(34, 13, 45, 30, true, W, 2 * H), Black);
    s.add(std::move(px));
    return s;
}

} // namespace

TEST_CASE("layer cells round-trip through the .cells codec", "[project][cells]") {
    Canvas c(7, 3);
    c.at(0, 0) = cell(U'▀', Yellow, Blue, attr::Blink);
    c.at(1, 0).transparent = true;
    c.at(1, 0).ch = U'▄';
    c.at(2, 1).fg = Color::fromRgb({1, 2, 3});
    c.at(3, 1).bg = Color::fromRgb({250, 128, 0});
    c.at(4, 2).ch = U'\U0010FFFF';
    c.at(5, 2).attrs = attr::Bold | attr::Italic | attr::Underline;
    c.at(6, 2).attrs = attr::Underline | attr::Blink;
    const std::string data = project::encodeCells(c);
    REQUIRE(data.size() > 16);
    CHECK(data.substr(0, 4) == "BWCL");
    CHECK(data.substr(4, 4) == std::string("\x01\0\0\0", 4));
    CHECK(data.substr(8, 8) == std::string("\x07\0\0\0\x03\0\0\0", 8));
    CHECK(project::decodeCells(data) == c);

    // a 24-bit colour keeps its RGB, not just its palette index
    const Canvas back = project::decodeCells(data);
    CHECK_FALSE(back.at(2, 1).fg.isIndexed());
    CHECK(back.at(2, 1).fg.rgb == Rgb{1, 2, 3});

    CHECK(project::decodeCells(project::encodeCells(Canvas(0, 0))) == Canvas(0, 0));
}

TEST_CASE("the .cells codec refuses what it can't read exactly", "[project][cells]") {
    Canvas c(3, 2);
    const std::string good = project::encodeCells(c);
    const auto refused = [](std::string data) { CHECK_THROWS_AS(project::decodeCells(data), ProjectError); };
    refused("");
    refused(good.substr(0, 12));
    refused("BWCX" + good.substr(4));
    // an attribute bit nothing defines: the reserved strikethrough and bits 5-7
    for (const std::uint8_t bit : {std::uint8_t(1u << 4), std::uint8_t(1u << 5), std::uint8_t(1u << 7)}) {
        Canvas d(1, 1);
        d.at(0, 0).attrs = bit;
        refused(project::encodeCells(d));
    }
    std::string v2 = good;
    v2[4] = 2;  // version 2 has a cluster table after the cells
    refused(v2);
    std::string v3 = good;
    v3[4] = 3;
    refused(v3);
    std::string reserved = good;
    reserved[6] = 1;
    refused(reserved);
    refused(good.substr(0, good.size() - 1));  // the frame cut short
    refused(good + "x");                        // bytes after the frame
    std::string wider = good;
    wider[8] = 4;  // says 4 wide: the frame holds 3
    refused(wider);
    std::string huge = good;
    huge[10] = 1;  // 65,539 wide
    refused(huge);

    // a frame that says nothing of its size, or holds cells that aren't cells
    const std::string blank = cellRecord(U' ', 0, 7, 0, 0, 0, 0, 0, 0);
    CHECK(project::decodeCells(rawCells(1, 1, blank)) == Canvas(1, 1));
    std::string unsized = rawCells(1, 1, blank);
    unsized.resize(16);
    unsized += [&] {
        ZSTD_CCtx* cx = ZSTD_createCCtx();
        ZSTD_CCtx_setParameter(cx, ZSTD_c_contentSizeFlag, 0);
        std::string out(ZSTD_compressBound(blank.size()), '\0');
        out.resize(ZSTD_compress2(cx, out.data(), out.size(), blank.data(), blank.size()));
        ZSTD_freeCCtx(cx);
        return out;
    }();
    refused(unsized);
    refused(rawCells(1, 1, blank + blank));  // two cells in a one-cell layer
    refused(rawCells(2, 1, blank));
    refused(rawCells(1, 1, cellRecord(0x110000, 0, 7, 0, 0, 0, 0, 0, 0)));
    refused(rawCells(1, 1, cellRecord(0xD800, 0, 7, 0, 0, 0, 0, 0, 0)));  // a surrogate
    refused(rawCells(1, 1, cellRecord(U' ', 2, 7, 0, 0, 0, 0, 0, 0)));     // no colour kind 2
    refused(rawCells(1, 1, cellRecord(U' ', 0, 16, 0, 0, 0, 0, 0, 0)));    // no palette index 16
    refused(rawCells(1, 1, cellRecord(U' ', 0, 7, 1, 0, 0, 0, 0, 0)));     // an index's padding set
    refused(rawCells(1, 1, cellRecord(U' ', 0, 7, 0, 0, 0, 0, 0, 2)));     // no flag bit 1 in version 1
    CHECK(project::decodeCells(rawCells(1, 1, cellRecord(U' ', 1, 9, 8, 0, 0, 0, 0, 1))).at(0, 0) ==
          Cell{U' ', Color::fromRgb({9, 8, 0}), Color::indexed(0), 0, true});
}

TEST_CASE("every layer kind and field survives encode and decode", "[project]") {
    const Project p = everything();
    const Entries e = project::encode(p);
    CHECK(e.count("manifest.json"));
    CHECK(e.count("notes.md"));
    CHECK(e.count("snapshots/r1.ans"));
    CHECK(e.count("snapshots/r2.ans"));
    for (const Layer& l : p.layers.layers()) {
        const std::string id = std::to_string(l.props.id);
        CHECK(e.count("layers/" + id + ".json"));
        CHECK(e.count("layers/" + id + ".cells"));
    }
    const Project back = project::decode(e);
    CHECK(back.layers == p.layers);
    CHECK(back.layers.nextId() == p.layers.nextId());
    CHECK(back.ice == p.ice);
    REQUIRE(back.sauce);
    CHECK(*back.sauce == *p.sauce);
    CHECK(back.ircBudget == p.ircBudget);
    CHECK(back.notes == p.notes);
    CHECK(back.snapshots == p.snapshots);
    CHECK(back.files == p.files);
    CHECK(back == p);

    // the manifest is readable JSON with the layout PLAN §6 gives
    const QJsonObject m = object(e.at("manifest.json"));
    CHECK(m.value("format").toString() == "blockwright");
    CHECK(m.value("version").toString() == "1.3");
    CHECK(m.value("width").toInt() == 20);
    CHECK(m.value("height").toInt() == 8);
    CHECK(m.value("palette").toString() == "cga");
    CHECK(m.value("ice").toBool() == false);
    CHECK(m.value("layers").toArray().size() == qsizetype(p.layers.size()));
    CHECK(m.value("ircBudget").toObject().value("bytes").toInt() == 380);
    const QJsonObject sauce = m.value("sauce").toObject();
    CHECK(sauce.value("title").toString() == QString::fromUtf8("Moon étΘ"));
    CHECK(sauce.value("letterSpacing").toInt() == 9);
    CHECK(sauce.value("aspectRatio").toString() == "square");
    CHECK(sauce.value("font").toString() == "IBM VGA50");
    const QJsonObject title = object(e.at("layers/" + std::to_string(p.layers[2].props.id) + ".json"));
    CHECK(title.value("kind").toString() == "text");
    CHECK(title.value("mode").toString() == "chars-only");
}

TEST_CASE("every layer kind survives a zip and a directory", "[project][io]") {
    const Project p = everything();
    const fs::path dir = scratch("kinds");

    project::writeZip(p, dir / "moon.bwp");
    CHECK(project::isProject(dir / "moon.bwp"));
    CHECK(project::read(dir / "moon.bwp") == p);

    project::writeDirectory(p, dir / "moon");
    CHECK(project::isProject(dir / "moon"));
    CHECK(fs::is_regular_file(dir / "moon" / "manifest.json"));
    CHECK(fs::is_regular_file(dir / "moon" / "refs" / "sketch.png"));
    CHECK(project::read(dir / "moon") == p);

    // a zip writes the same bytes every time
    project::writeZip(p, dir / "again.bwp");
    CHECK(bwtest::readFile(dir / "moon.bwp") == bwtest::readFile(dir / "again.bwp"));
    // and in memory the bytes it writes to a file
    CHECK(project::zipBytes(p) == bwtest::readFile(dir / "moon.bwp"));

    // and zip to directory to zip is the same project
    project::writeZip(project::read(dir / "moon"), dir / "third.bwp");
    CHECK(bwtest::readFile(dir / "moon.bwp") == bwtest::readFile(dir / "third.bwp"));

    CHECK_FALSE(project::isProject(dir));
    CHECK_FALSE(project::isProject(bwtest::dataDir() / "golden" / "tux.ans"));
    CHECK_FALSE(project::isProject(dir / "missing"));
}

TEST_CASE("a reader refuses another major version and reads a newer minor", "[project][version]") {
    Project p = everything();
    Entries e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));

    m["version"] = "6.0";
    e["manifest.json"] = json(m);
    CHECK_THROWS_AS(project::decode(e), ProjectError);
    m["version"] = "5.0";
    e["manifest.json"] = json(m);
    CHECK(project::decode(e).layers == p.layers);
    m["version"] = "4.0";
    e["manifest.json"] = json(m);
    CHECK(project::decode(e).layers == p.layers);
    m["version"] = "3.0";
    e["manifest.json"] = json(m);
    CHECK(project::decode(e).layers == p.layers);

    m["version"] = "1.8";
    m["mask"] = "nick!user@host";  // a key 1.8 added: ignored
    e["manifest.json"] = json(m);
    e["layers/" + std::to_string(p.layers[0].props.id) + ".mask"] = "a file 1.8 added";
    const Project newer = project::decode(e);
    CHECK(newer.layers == p.layers);
    CHECK(newer.files.at("layers/" + std::to_string(p.layers[0].props.id) + ".mask") == "a file 1.8 added");

    for (const char* v : {"1", "one.0", "1.0.0", "-1.0", "1.x", ""}) {
        INFO(v);
        m["version"] = v;
        e["manifest.json"] = json(m);
        CHECK_THROWS_AS(project::decode(e), ProjectError);
    }
    m["version"] = "1.0";
    m["format"] = "icy-draw";
    e["manifest.json"] = json(m);
    CHECK_THROWS_AS(project::decode(e), ProjectError);
}

TEST_CASE("a project keeps the encoding of the .ans it was made from, and an old one is CP437", "[project][utf8]") {
    Project p = everything();
    CHECK(p.ansEncoding == TextEncoding::Cp437);
    Entries e = project::encode(p);
    // a CP437 project writes no key: its manifest is what an older build wrote
    const QJsonObject cp437 = object(e.at("manifest.json"));
    CHECK_FALSE(cp437.contains("ansEncoding"));
    CHECK(project::decode(e).ansEncoding == TextEncoding::Cp437);

    p.ansEncoding = TextEncoding::Utf8;
    e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));
    CHECK(m.value("ansEncoding").toString() == QStringLiteral("utf-8"));
    // an optional key a reader of the same major ignores: no version bump
    CHECK(m.value("version") == cp437.value("version"));
    const Project back = project::decode(e);
    CHECK(back.ansEncoding == TextEncoding::Utf8);
    CHECK(back.layers == p.layers);

    m["ansEncoding"] = "cp437";
    e["manifest.json"] = json(m);
    CHECK(project::decode(e).ansEncoding == TextEncoding::Cp437);
    // a value this build doesn't know is a preference it can't follow: CP437,
    // and the project opens with every cell it had
    for (const char* unknown : {"latin1", "UTF-8", "utf-16", ""}) {
        INFO(unknown);
        m["ansEncoding"] = unknown;
        e["manifest.json"] = json(m);
        Project read;
        REQUIRE_NOTHROW(read = project::decode(e));
        CHECK(read.ansEncoding == TextEncoding::Cp437);
        CHECK(read.layers == p.layers);
    }
    // the key is still a string when it is there: a malformed manifest is refused
    for (const QJsonValue bad : {QJsonValue(1), QJsonValue(true), QJsonValue(QJsonValue::Null)}) {
        INFO(json(QJsonObject{{"v", bad}}));
        m["ansEncoding"] = bad;
        e["manifest.json"] = json(m);
        CHECK_THROWS_AS(project::decode(e), ProjectError);
    }

    // fromAnsi takes the .ans's encoding and toAnsi gives it back
    AnsiDocument doc = parseAnsi("\xe2\x96\x88\r\n");
    REQUIRE(doc.encoding == TextEncoding::Utf8);
    const Project made = project::fromAnsi(doc);
    CHECK(made.ansEncoding == TextEncoding::Utf8);
    CHECK(project::toAnsi(made).encoding == TextEncoding::Utf8);
    CHECK(project::fromAnsi(parseAnsi("\xdb\r\n")).ansEncoding == TextEncoding::Cp437);
    CHECK(project::toAnsi(everything()).encoding == TextEncoding::Cp437);
}

TEST_CASE("a project keeps its target, and one without the key is ANSI", "[project][target]") {
    Project p = everything();
    CHECK(p.target == Target::Ansi);
    Entries e = project::encode(p);
    const QJsonObject ansi = object(e.at("manifest.json"));
    CHECK_FALSE(ansi.contains("target"));

    p.target = Target::Irc;
    e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));
    CHECK(m.value("target").toString() == QStringLiteral("irc"));
    CHECK(m.value("version") == ansi.value("version"));
    const Project back = project::decode(e);
    CHECK(back.target == Target::Irc);
    CHECK(back.layers == p.layers);
    // the target is a preference, not art: the flat .ans is the same
    CHECK(project::toAnsi(back).canvas == project::toAnsi(everything()).canvas);

    p.target = Target::Micron;
    e = project::encode(p);
    CHECK(object(e.at("manifest.json")).value("target").toString() == QStringLiteral("micron"));
    CHECK(project::decode(e).target == Target::Micron);
    CHECK(project::toAnsi(project::decode(e)).canvas == project::toAnsi(everything()).canvas);
    m = object(e.at("manifest.json"));

    // "ansi", or a value this build doesn't know, is ANSI
    for (const char* other : {"ansi", "IRC", "Micron", "mirc", "mu", ""}) {
        INFO(other);
        m["target"] = other;
        e["manifest.json"] = json(m);
        Project read;
        REQUIRE_NOTHROW(read = project::decode(e));
        CHECK(read.target == Target::Ansi);
        CHECK(read.layers == p.layers);
    }
    for (const QJsonValue bad : {QJsonValue(1), QJsonValue(true), QJsonValue(QJsonValue::Null)}) {
        INFO(json(QJsonObject{{"v", bad}}));
        m["target"] = bad;
        e["manifest.json"] = json(m);
        CHECK_THROWS_AS(project::decode(e), ProjectError);
    }
}

TEST_CASE("a project keeps its light, and one without the key is lit from the north-west", "[project][light]") {
    Project p = everything();
    CHECK(p.light == Compass::NW);
    CHECK(project::kDefaultLight == Compass::NW);
    Entries e = project::encode(p);
    // the default light writes no key: the manifest is what an older build wrote
    const QJsonObject nw = object(e.at("manifest.json"));
    CHECK_FALSE(nw.contains("light"));
    CHECK(project::decode(e).light == Compass::NW);

    p.light = Compass::SE;
    e = project::encode(p);
    QJsonObject m = object(e.at("manifest.json"));
    CHECK(m.value("light").toString() == QStringLiteral("se"));
    // an optional key a reader of the same major ignores: no version bump
    CHECK(m.value("version") == nw.value("version"));
    const Project back = project::decode(e);
    CHECK(back.light == Compass::SE);
    CHECK(back == p);
    // a preference, not art: the flat .ans is the same
    CHECK(project::toAnsi(back).canvas == project::toAnsi(everything()).canvas);

    // every point, by its compass point name
    for (const Compass c : {Compass::N, Compass::NE, Compass::E, Compass::SE, Compass::S, Compass::SW, Compass::W}) {
        Project q = everything();
        q.light = c;
        const Entries qe = project::encode(q);
        CHECK(object(qe.at("manifest.json")).value("light").toString().toStdString() == compassPointName(c));
        CHECK(project::decode(qe).light == c);
    }

    // a name this build doesn't know is a preference it can't follow: the
    // default light, and the project opens with every cell it had
    for (const char* unknown : {"NW", "SE", "north", "south-east", "x", ""}) {
        INFO(unknown);
        m["light"] = unknown;
        e["manifest.json"] = json(m);
        Project read;
        REQUIRE_NOTHROW(read = project::decode(e));
        CHECK(read.light == Compass::NW);
        CHECK(read.layers == p.layers);
    }
    // the key is still a string when it is there: a malformed manifest is refused
    for (const QJsonValue bad : {QJsonValue(3), QJsonValue(true), QJsonValue(QJsonValue::Null),
                                 QJsonValue(QJsonArray{"se"})}) {
        INFO(json(QJsonObject{{"v", bad}}));
        m["light"] = bad;
        e["manifest.json"] = json(m);
        CHECK_THROWS_AS(project::decode(e), ProjectError);
    }
}

TEST_CASE("decode refuses a manifest and layers that disagree", "[project]") {
    const Project p = everything();
    const Entries good = project::encode(p);
    const std::string id0 = std::to_string(p.layers[0].props.id);
    const std::string id1 = std::to_string(p.layers[1].props.id);
    const auto refused = [](const Entries& e) { CHECK_THROWS_AS(project::decode(e), ProjectError); };
    const auto withManifest = [&](auto change) {
        Entries e = good;
        QJsonObject m = object(e.at("manifest.json"));
        change(m);
        e["manifest.json"] = json(m);
        return e;
    };
    const auto withLayer = [&](const std::string& id, auto change) {
        Entries e = good;
        QJsonObject l = object(e.at("layers/" + id + ".json"));
        change(l);
        e["layers/" + id + ".json"] = json(l);
        return e;
    };

    {
        Entries e = good;
        e.erase("manifest.json");
        refused(e);
        e["manifest.json"] = "{not json";
        refused(e);
        e["manifest.json"] = "[]";
        refused(e);
    }
    {
        // a key twice, at the top or in an object under it: JSON readers
        // disagree on which one counts
        Entries e = good;
        std::string m = good.at("manifest.json");
        e["manifest.json"] = "{\"ice\": true, " + m.substr(m.find('{') + 1);
        refused(e);
        e["manifest.json"] = std::regex_replace(m, std::regex("\"bytes\":"), "\"bytes\": 1, \"bytes\":");
        REQUIRE(e["manifest.json"] != m);
        refused(e);
        // the same name in two objects is fine
        e["manifest.json"] = m;
        CHECK(project::decode(e) == project::decode(good));
        std::string l = good.at("layers/" + id0 + ".json");
        e["layers/" + id0 + ".json"] = "{\"n\\u0061me\": \"x\", " + l.substr(l.find('{') + 1);
        refused(e);
    }
    {
        Entries e = good;
        e.erase("layers/" + id0 + ".cells");
        refused(e);
    }
    {
        Entries e = good;
        e.erase("layers/" + id0 + ".json");
        refused(e);
    }
    {
        // a layer file the manifest doesn't list
        Entries e = good;
        e["layers/999.json"] = good.at("layers/" + id0 + ".json");
        refused(e);
        e.erase("layers/999.json");
        e["layers/999.cells"] = good.at("layers/" + id0 + ".cells");
        refused(e);
    }
    refused(withManifest([&](QJsonObject& m) {
        QJsonArray order = m["layers"].toArray();
        order.append(order.at(0));  // one id twice
        m["layers"] = order;
    }));
    refused(withManifest([&](QJsonObject& m) { m["nextLayerId"] = qint64(p.layers[0].props.id); }));
    refused(withManifest([&](QJsonObject& m) { m["width"] = 0; }));
    refused(withManifest([&](QJsonObject& m) { m["width"] = kMaxColumns + 1; }));
    refused(withManifest([&](QJsonObject& m) { m["height"] = 2.5; }));
    refused(withManifest([&](QJsonObject& m) { m["palette"] = "amiga"; }));
    refused(withManifest([&](QJsonObject& m) { m["ice"] = 1; }));
    refused(withManifest([&](QJsonObject& m) { m.remove("layers"); }));
    refused(withManifest([&](QJsonObject& m) { m["ircBudget"] = QJsonObject{{"profile", "x"}, {"bytes", 0}}; }));
    refused(withManifest([&](QJsonObject& m) {
        QJsonObject s = m["sauce"].toObject();
        s["title"] = QString::fromUtf8("★");  // no CP437 byte
        m["sauce"] = s;
    }));
    refused(withManifest([&](QJsonObject& m) {
        QJsonObject s = m["sauce"].toObject();
        s["letterSpacing"] = 10;
        m["sauce"] = s;
    }));
    refused(withLayer(id0, [&](QJsonObject& l) { l["id"] = qint64(p.layers[1].props.id); }));
    refused(withLayer(id0, [&](QJsonObject& l) { l["width"] = l["width"].toInt() + 1; }));
    refused(withLayer(id0, [&](QJsonObject& l) { l["kind"] = "group"; }));
    refused(withLayer(id0, [&](QJsonObject& l) { l["mode"] = "multiply"; }));
    refused(withLayer(id1, [&](QJsonObject& l) { l["visible"] = "yes"; }));
    refused(withLayer(id1, [&](QJsonObject& l) { l["x"] = 1e12; }));
    refused(withLayer(id1, [&](QJsonObject& l) { l.remove("name"); }));
}

TEST_CASE("paths in a project are relative, plain and not the format's own", "[project][paths]") {
    for (const char* ok : {"refs/a.png", "scripts/3/scene.py", "thumbnail.png", "a b/c-d_e.f"})
        CHECK(project::safeEntryPath(ok));
    for (const char* bad : {"", "/etc/passwd", "../x", "refs/../../x", "refs//a", "refs/", "./a", ".git/config",
                            "refs/.hidden", "a\\b", "c:x", "a\nb", "refs/a\x7f"})
        CHECK_FALSE(project::safeEntryPath(bad));

    for (const char* owned : {"manifest.json", "notes.md", "layers/1.json", "layers/1.cells", "snapshots/r1.ans",
                              "../escape", ".hidden"}) {
        INFO(owned);
        Project p;
        p.files[owned] = "x";
        CHECK_THROWS_AS(project::encode(p), ProjectError);
    }
    // under the format's directories, other names are anyone's
    Project p;
    p.files["layers/1.mask"] = "m";
    p.files["snapshots/notes.txt"] = "n";
    p.files["snapshots/r01.ans"] = "not a round: r01 isn't r1";
    CHECK(project::decode(project::encode(p)) == p);
}

TEST_CASE("a zip with an unsafe path is refused", "[project][io]") {
    const fs::path dir = scratch("unsafe");
    const Entries good = project::encode(everything());
    const auto zipWith = [&](const fs::path& path, const std::string& extra) {
        int err = 0;
        zip_t* z = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
        REQUIRE(z);
        const auto add = [&](const std::string& name, const std::string& bytes) {
            zip_source_t* src = zip_source_buffer(z, bytes.data(), bytes.size(), 0);
            REQUIRE(src);
            REQUIRE(zip_file_add(z, name.c_str(), src, ZIP_FL_ENC_UTF_8) >= 0);
        };
        for (const auto& [name, bytes] : good)
            add(name, bytes);
        const std::string x = "x";  // zip_close reads it, so it must outlive the call
        add(extra, x);
        REQUIRE(zip_close(z) == 0);
    };
    zipWith(dir / "ok.bwp", "refs/fine.txt");
    CHECK(project::read(dir / "ok.bwp").files.at("refs/fine.txt") == "x");
    zipWith(dir / "hidden.bwp", "__MACOSX/.DS_Store");
    CHECK(project::read(dir / "hidden.bwp").files.count("__MACOSX/.DS_Store") == 0);
    for (const char* bad : {"../evil", "/abs", "refs/../../evil", "a\\b"}) {
        INFO(bad);
        zipWith(dir / "bad.bwp", bad);
        CHECK_THROWS_AS(project::read(dir / "bad.bwp"), ProjectError);
    }
    writeBytes(dir / "junk.bwp", "PK\x03\x04 but not a zip");
    CHECK_THROWS_AS(project::read(dir / "junk.bwp"), ProjectError);
    CHECK_THROWS_AS(project::read(dir / "missing.bwp"), ProjectError);
    CHECK_THROWS_AS(project::read(bwtest::dataDir() / "golden" / "tux.ans"), ProjectError);
}

TEST_CASE("a directory save keeps hidden files and removes what the project dropped", "[project][io]") {
    const fs::path dir = scratch("dirsave") / "piece";
    Project p = everything();
    project::writeDirectory(p, dir);
    writeBytes(dir / ".git" / "HEAD", "ref: refs/heads/main\n");
    writeBytes(dir / "refs" / ".keep", "");
    CHECK(project::read(dir) == p);  // hidden files are not part of it

    // drop a layer, a snapshot, the notes and a ref, then save over it
    const LayerId dropped = p.layers[1].props.id;
    p.layers.remove(dropped);
    p.snapshots.pop_back();
    p.notes.clear();
    p.files.erase("refs/sketch.png");
    project::writeDirectory(p, dir);
    CHECK_FALSE(fs::exists(dir / "layers" / (std::to_string(dropped) + ".cells")));
    CHECK_FALSE(fs::exists(dir / "layers" / (std::to_string(dropped) + ".json")));
    CHECK_FALSE(fs::exists(dir / "snapshots" / "r2.ans"));
    CHECK_FALSE(fs::exists(dir / "notes.md"));
    CHECK_FALSE(fs::exists(dir / "refs" / "sketch.png"));
    CHECK(fs::exists(dir / "refs" / ".keep"));
    CHECK(fs::exists(dir / ".git" / "HEAD"));
    CHECK(project::read(dir) == p);
    // nothing left behind from writing
    for (const auto& e : fs::recursive_directory_iterator(dir))
        CHECK(e.path().filename().string().find("bw-tmp") == std::string::npos);

    // the files directory removed once empty
    p.files.erase("scripts/" + std::to_string(p.layers[3].props.id) + "/scene.py");
    p.files.erase("scripts/" + std::to_string(p.layers[3].props.id) + "/params.json");
    project::writeDirectory(p, dir);
    CHECK_FALSE(fs::exists(dir / "scripts"));
}

TEST_CASE("a directory save refuses a directory that isn't a project", "[project][io]") {
    const fs::path dir = scratch("notproject");
    writeBytes(dir / "holiday.jpg", "precious");
    CHECK_THROWS_AS(project::writeDirectory(everything(), dir), ProjectError);
    CHECK(bwtest::readFile(dir / "holiday.jpg") == "precious");
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator()) == 1);

    // an empty directory, or one with only hidden files, is fine
    const fs::path empty = scratch("emptydir");
    writeBytes(empty / ".git" / "HEAD", "x");
    project::writeDirectory(everything(), empty);
    CHECK(project::read(empty) == everything());

    // and a file in the way is an error, not overwritten
    writeBytes(dir / "file", "keep");
    CHECK_THROWS_AS(project::writeDirectory(everything(), dir / "file"), ProjectError);
    CHECK(bwtest::readFile(dir / "file") == "keep");
}

TEST_CASE("a project flattens to .ans through the compositor", "[project][flatten]") {
    Project p;
    p.layers = shadeUnderPixels();
    p.ice = true;
    Sauce s = Sauce::fresh(80, 26);
    s.title = "steel";
    s.author = "funkpower";
    p.sauce = s;

    const fs::path dir = scratch("flatten");
    project::writeZip(p, dir / "steel.bwp");
    const Project back = project::read(dir / "steel.bwp");
    const AnsiDocument doc = project::toAnsi(back);
    CHECK(doc.canvas == flatten(p.layers, {}));
    CHECK(doc.ice);
    REQUIRE(doc.sauce);
    CHECK(doc.sauce->title == "steel");
    CHECK(doc.sauce->tinfo1 == 80);
    CHECK(doc.sauce->tinfo2 == 26);

    // the .ans holds the composite, and the composite has no specks
    const AnsiOutput out = writeAnsi(doc);
    CHECK_FALSE(out.lossy());
    const AnsiDocument parsed = parseAnsi(out.bytes);
    const auto rep = lint::checkLadder(parsed.canvas, *findRamp("steel"));
    for (const auto& f : rep.findings)
        UNSCOPED_INFO(f.message);
    CHECK(rep.clean());

    // hidden layers and iCE off flatten as the compositor has them
    Project off = back;
    off.ice = false;
    off.layers[1].props.visible = false;
    CompositeOptions o;
    o.ice = false;
    CHECK(project::toAnsi(off).canvas == flatten(off.layers, o));
    CHECK_FALSE(project::toAnsi(off).ice);
    CHECK_FALSE(project::toAnsi(off).sauce->ice());
}

TEST_CASE("a flat .ans opens as a project and writes back the same bytes", "[project][flatten]") {
    const std::string file = bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans");
    const AnsiDocument doc = parseAnsi(file);
    const Project p = project::fromAnsi(doc);
    REQUIRE(p.layers.size() == 1);
    CHECK(p.layers[0].props.name == "Background");
    CHECK(p.layers[0].props.kind == LayerKind::Cells);
    const Project back = project::decode(project::encode(p));
    CHECK(back == p);
    CHECK(writeAnsi(project::toAnsi(back)).bytes == file);

    // without SAUCE, flatten writes a fresh record
    AnsiDocument bare = doc;
    bare.sauce.reset();
    const AnsiDocument flat = project::toAnsi(project::fromAnsi(bare));
    REQUIRE(flat.sauce);
    CHECK(flat.sauce->tinfo1 == doc.canvas.width());
}

TEST_CASE("snapshots are numbered rounds of the flattened project", "[project][snapshots]") {
    Project p;
    p.layers = shadeUnderPixels();
    const AnsiOutput r1 = project::takeSnapshot(p);
    REQUIRE(p.snapshots.size() == 1);
    CHECK(p.snapshots[0].round == 1);
    CHECK(p.snapshots[0].ans == r1.bytes);
    CHECK(r1.bytes == writeAnsi(project::toAnsi(p)).bytes);
    CHECK(project::toAnsi(p).canvas == flatten(p.layers));

    p.layers[1].props.visible = false;
    project::takeSnapshot(p);
    REQUIRE(p.snapshots.size() == 2);
    CHECK(p.snapshots[1].round == 2);
    const AnsiDocument field = project::toAnsi(p);
    CHECK(field.canvas == p.layers[0].cells);  // the hidden layer isn't in it
    CHECK(p.snapshots[1].ans == writeAnsi(field).bytes);
    CHECK(p.snapshots[1].ans != p.snapshots[0].ans);

    // rounds sort by number, and a new one goes past the last
    p.snapshots.push_back({9, "nine"});
    const Entries e = [&] {
        Entries x = project::encode(p);
        x["snapshots/r10.ans"] = "ten";
        return x;
    }();
    Project back = project::decode(e);
    REQUIRE(back.snapshots.size() == 4);
    CHECK(back.snapshots[2].round == 9);
    CHECK(back.snapshots[3].round == 10);
    project::takeSnapshot(back);
    CHECK(back.snapshots.back().round == 11);

    // a snapshot of a glyph with no CP437 byte says so
    Project lossy;
    lossy.layers = LayerStack(2, 1);
    Layer l = makeLayer(LayerKind::Cells, 2, 1);
    l.cells.at(0, 0) = cell(U'★', White, Black);
    lossy.layers.add(std::move(l));
    CHECK(project::takeSnapshot(lossy).unwritable.size() == 1);
    CHECK(lossy.snapshots.size() == 1);
}

namespace {

using project::kMaxEntries, project::kMaxLayers, project::kMaxTotalCells;

// Writes `entries` as a zip; an entry named in `modes` gets that UNIX mode
// (file type and permissions) in its external attributes.
void zipEntries(const fs::path& path, const Entries& entries, const std::map<std::string, zip_uint32_t>& modes = {}) {
    int err = 0;
    zip_t* z = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    REQUIRE(z);
    for (const auto& [name, bytes] : entries) {
        zip_source_t* src = zip_source_buffer(z, bytes.data(), bytes.size(), 0);
        REQUIRE(src);
        const zip_int64_t i = zip_file_add(z, name.c_str(), src, ZIP_FL_ENC_UTF_8);
        REQUIRE(i >= 0);
        if (const auto m = modes.find(name); m != modes.end())
            REQUIRE(zip_file_set_external_attributes(z, zip_uint64_t(i), 0, ZIP_OPSYS_UNIX, m->second << 16) == 0);
    }
    REQUIRE(zip_close(z) == 0);
}

// The entries of a project with `layers` layers of w × h blank cells, all
// sharing one .cells payload.
Entries blankLayers(std::size_t layers, int w, int h) {
    Project one;
    one.layers = LayerStack(w, h);
    one.layers.add(makeLayer(LayerKind::Cells, w, h));
    const Entries base = project::encode(one);
    Entries out;
    QJsonArray order;
    for (std::size_t i = 1; i <= layers; ++i) {
        QJsonObject l = object(base.at("layers/1.json"));
        l["id"] = qint64(i);
        out["layers/" + std::to_string(i) + ".json"] = json(l);
        out["layers/" + std::to_string(i) + ".cells"] = base.at("layers/1.cells");
        order.append(qint64(i));
    }
    QJsonObject m = object(base.at("manifest.json"));
    m["layers"] = order;
    m["nextLayerId"] = qint64(layers + 1);
    out["manifest.json"] = json(m);
    return out;
}

} // namespace

TEST_CASE("a directory save doesn't follow symbolic links", "[project][io][safety]") {
    const fs::path root = scratch("links");
    const fs::path dir = root / "piece";
    const Project p = everything();
    project::writeDirectory(p, dir);
    writeBytes(root / "victim", "precious");
    if (!bwtest::symlinksWork())
        SKIP("the symbolic-link tests don't run here: no right to make links (fs_quirks.h)");

    // a hidden link where a predictable temporary file would go
    fs::create_symlink("../victim", dir / ".manifest.json.bw-tmp");
    CHECK(project::read(dir) == p);   // the reader skips it, as any hidden entry
    project::writeDirectory(p, dir);  // the writer leaves it alone
    CHECK(bwtest::readFile(root / "victim") == "precious");
    CHECK(fs::is_symlink(dir / ".manifest.json.bw-tmp"));
    fs::remove(dir / ".manifest.json.bw-tmp");

    // a linked directory isn't written through
    fs::create_directories(root / "outside");
    fs::remove_all(dir / "refs");
    fs::create_directory_symlink("../outside", dir / "refs");
    CHECK_THROWS_AS(project::writeDirectory(p, dir), ProjectError);
    CHECK(fs::is_empty(root / "outside"));
    fs::remove(dir / "refs");

    // nor is a linked file
    fs::remove(dir / "notes.md");
    fs::create_symlink("../victim", dir / "notes.md");
    CHECK_THROWS_AS(project::writeDirectory(p, dir), ProjectError);
    CHECK(bwtest::readFile(root / "victim") == "precious");
    CHECK(fs::is_symlink(dir / "notes.md"));
}

TEST_CASE("a project over the cell budget is refused before its cells are decoded", "[project][limits][safety]") {
    // nine full-size layers: each within the limits, together over the budget
    const std::size_t full = std::size_t(kMaxColumns) * kMaxRows;
    const std::size_t over = kMaxTotalCells / full + 1;
    const Entries big = blankLayers(over, kMaxColumns, kMaxRows);
    CHECK_THROWS_AS(project::decode(big), ProjectError);
    const fs::path dir = scratch("budget");
    zipEntries(dir / "big.bwp", big);
    CHECK(fs::file_size(dir / "big.bwp") < (std::size_t{1} << 20));
    CHECK_THROWS_AS(project::read(dir / "big.bwp"), ProjectError);

    // too many layers, however small
    CHECK(project::decode(blankLayers(kMaxLayers, 1, 1)).layers.size() == kMaxLayers);
    CHECK_THROWS_AS(project::decode(blankLayers(kMaxLayers + 1, 1, 1)), ProjectError);

    // too many entries, however small
    Entries many = blankLayers(1, 1, 1);
    for (std::size_t i = 0; many.size() < kMaxEntries; ++i)
        many["refs/" + std::to_string(i)] = "";
    CHECK_NOTHROW(project::decode(many));
    many["refs/one-more"] = "";
    CHECK_THROWS_AS(project::decode(many), ProjectError);
    zipEntries(dir / "many.bwp", many);
    CHECK_THROWS_AS(project::read(dir / "many.bwp"), ProjectError);
}

TEST_CASE("a zip's links and special files are refused", "[project][io][safety]") {
    const fs::path dir = scratch("ziptypes");
    Entries e = project::encode(everything());
    e["refs/link.txt"] = "../target";
    zipEntries(dir / "plain.bwp", e, {{"refs/link.txt", 0100644u}});
    CHECK(project::read(dir / "plain.bwp").files.at("refs/link.txt") == "../target");
    for (const zip_uint32_t mode : {0120777u, 0010644u, 0020644u, 0060644u, 0140755u}) {
        INFO(mode);
        zipEntries(dir / "bad.bwp", e, {{"refs/link.txt", mode}});
        CHECK_THROWS_AS(project::read(dir / "bad.bwp"), ProjectError);
    }
    // hidden ones too, and a directory entry that is a link
    Entries hidden = project::encode(everything());
    hidden[".link"] = "/etc";
    zipEntries(dir / "hidden.bwp", hidden, {{".link", 0120777u}});
    CHECK_THROWS_AS(project::read(dir / "hidden.bwp"), ProjectError);
    Entries d = project::encode(everything());
    d["refs/sub/"] = "";
    zipEntries(dir / "dir.bwp", d, {{"refs/sub/", 0040755u}});
    CHECK_NOTHROW(project::read(dir / "dir.bwp"));
    zipEntries(dir / "dirlink.bwp", d, {{"refs/sub/", 0120777u}});
    CHECK_THROWS_AS(project::read(dir / "dirlink.bwp"), ProjectError);
}

TEST_CASE("paths that are one file on a case-insensitive disk are refused", "[project][paths][safety]") {
    const Entries good = project::encode(everything());
    for (const auto& [a, b] : std::vector<std::pair<std::string, std::string>>{
             {"MANIFEST.JSON", ""},
             {"refs/A", "refs/a"},
             {"refs/x", "refs/x/y"},
             {"refs/X/y", "refs/x/z"},
             {"refs/Notes", "refs/notes/n"},
             {"refs/\xC3\xA9", "refs/e\xCC\x81"},  // é composed and decomposed
             {"refs/\xC3\x9F", "refs/ss"},          // ß, folded in full
             {"refs/\xEF\xAC\x81", "refs/fi"},      // the fi ligature
             {"refs/\xC4\xB1", "refs/I"},           // dotless i
             {"refs/\xE1\xBA\x9E", "refs/\xC3\x9F"},   // capital and small sharp s
             {"refs/\xE1\xBA\x9E", "refs/ss"},
             {"refs/\xE1\xBA\x9E", "refs/SS"},
             {"LAYERS/9.txt", ""},
         }) {
        INFO(a << " " << b);
        Entries e = good;
        e[a] = "keep";
        if (!b.empty())
            e[b] = "keep";
        CHECK_THROWS_AS(project::decode(e), ProjectError);
        const fs::path dir = scratch("collide");
        zipEntries(dir / "c.bwp", e);
        CHECK_THROWS_AS(project::read(dir / "c.bwp"), ProjectError);

        Project p = everything();
        p.files[a] = "keep";
        if (!b.empty())
            p.files[b] = "keep";
        CHECK_THROWS_AS(project::encode(p), ProjectError);
        CHECK_THROWS_AS(project::writeZip(p, dir / "w.bwp"), ProjectError);
        CHECK_FALSE(fs::exists(dir / "w.bwp"));
        CHECK_THROWS_AS(project::writeDirectory(p, dir / "w"), ProjectError);
        CHECK_FALSE(fs::exists(dir / "w"));
    }
    // case alone is fine where nothing else is that name
    Project p = everything();
    p.files["refs/Moon.png"] = "m";
    CHECK(project::decode(project::encode(p)) == p);
}

namespace {

std::string utf8(const QString& s) { return s.toStdString(); }

} // namespace

TEST_CASE("a flat file's SAUCE survives a project as an .ans save keeps it", "[project][flatten][sauce]") {
    AnsiDocument doc = parseAnsi(bwtest::readFile(bwtest::dataDir() / "golden" / "tux.ans"));
    REQUIRE(doc.sauce);
    for (const std::uint8_t flags : {std::uint8_t(0x80), std::uint8_t(0xE0 | 0x06 | 0x18)}) {
        INFO(int(flags));
        AnsiDocument d = doc;
        d.sauce->tinfo3 = 7;
        d.sauce->tinfo4 = 9;
        d.sauce->flags |= flags;
        const std::string want = writeAnsi(d).bytes;
        const Project p = project::fromAnsi(d);
        CHECK(writeAnsi(project::toAnsi(p)).bytes == want);
        CHECK(writeAnsi(project::toAnsi(project::decode(project::encode(p)))).bytes == want);
        const fs::path dir = scratch("sauce");
        project::writeZip(p, dir / "s.bwp");
        CHECK(writeAnsi(project::toAnsi(project::read(dir / "s.bwp"))).bytes == want);
    }
}

TEST_CASE("a writer refuses what a reader would refuse, before writing anything", "[project][limits][safety]") {
    const fs::path dir = scratch("writelimits");
    Project p = everything();
    p.files["refs/blob"] = std::string(project::kMaxEntryBytes + 1, 'x');
    CHECK_THROWS_AS(project::encode(p), ProjectError);
    CHECK_THROWS_AS(project::writeZip(p, dir / "blob.bwp"), ProjectError);
    CHECK_FALSE(fs::exists(dir / "blob.bwp"));
    CHECK_THROWS_AS(project::writeDirectory(p, dir / "blob"), ProjectError);
    CHECK_FALSE(fs::exists(dir / "blob"));
    p.files.erase("refs/blob");

    // a snapshot that takes a readable project over a limit isn't saved
    const std::size_t room = kMaxEntries - project::encode(p).size();
    for (std::size_t i = 0; i < room; ++i)
        p.files["refs/f" + std::to_string(i)] = "";
    REQUIRE(project::encode(p).size() == kMaxEntries);
    project::writeZip(p, dir / "full.bwp");
    project::writeDirectory(p, dir / "full");
    const std::string zipBefore = bwtest::readFile(dir / "full.bwp");
    for (const fs::path& path : {dir / "full.bwp", dir / "full"}) {
        INFO(path);
        Project q = project::read(path);
        CHECK(q == p);
        project::takeSnapshot(q);
        if (fs::is_directory(path))
            CHECK_THROWS_AS(project::writeDirectory(q, path), ProjectError);
        else
            CHECK_THROWS_AS(project::writeZip(q, path), ProjectError);
        CHECK(project::read(path) == p);
    }
    const bool same = bwtest::readFile(dir / "full.bwp") == zipBefore;
    CHECK(same);
    CHECK_FALSE(fs::exists(dir / "full" / "snapshots" / "r3.ans"));
}

#if defined(__unix__) || defined(__APPLE__)
TEST_CASE("a first directory save that fails part way leaves nothing behind", "[project][io]") {
    const fs::path root = scratch("firstfail");
    Project p = everything();
    p.files["refs/big.bin"] = std::string(std::size_t{1} << 20, 'b');  // written after layers/ and notes.md
    // files can't grow past 256 KiB, so refs/big.bin fails part way
    const auto failingSave = [&](const fs::path& dir) {
        rlimit old{};
        REQUIRE(::getrlimit(RLIMIT_FSIZE, &old) == 0);
        rlimit low = old;
        low.rlim_cur = 256 << 10;
        const auto handler = std::signal(SIGXFSZ, SIG_IGN);
        REQUIRE(::setrlimit(RLIMIT_FSIZE, &low) == 0);
        bool threw = false;
        try {
            project::writeDirectory(p, dir);
        } catch (const ProjectError&) {
            threw = true;
        }
        ::setrlimit(RLIMIT_FSIZE, &old);
        std::signal(SIGXFSZ, handler);
        CHECK(threw);
    };

    // a directory the save made is gone, so the next save can make it
    failingSave(root / "new");
    CHECK_FALSE(fs::exists(root / "new"));
    project::writeDirectory(p, root / "new");
    CHECK(project::read(root / "new") == p);

    // one that was there holds what it held
    writeBytes(root / "old" / ".git" / "HEAD", "x");
    failingSave(root / "old");
    std::vector<std::string> left;
    for (const auto& e : fs::recursive_directory_iterator(root / "old"))
        left.push_back(e.path().lexically_relative(root / "old").generic_string());
    std::sort(left.begin(), left.end());
    CHECK(left == std::vector<std::string>{".git", ".git/HEAD"});
    project::writeDirectory(p, root / "old");
    CHECK(project::read(root / "old") == p);

    // nor do the directories it made on the way to one
    failingSave(root / "a" / "b" / "c");
    CHECK_FALSE(fs::exists(root / "a"));
    CHECK(fs::is_directory(root));
    project::writeDirectory(p, root / "a" / "b" / "c");
    CHECK(project::read(root / "a" / "b" / "c") == p);

    // and never one that was there before it, however the path reaches it
    fs::create_directory(root / "keep");
    failingSave(root / "gone" / ".." / "keep" / "piece");
    CHECK(fs::is_directory(root / "keep"));
    CHECK_FALSE(fs::exists(root / "keep" / "piece"));
    CHECK_FALSE(fs::exists(root / "gone"));
}

namespace {

// Every path under `dir`, relative to it, with each file's bytes.
std::map<std::string, std::string> tree(const fs::path& dir) {
    std::map<std::string, std::string> out;
    for (const auto& e : fs::recursive_directory_iterator(dir))
        out[e.path().lexically_relative(dir).generic_string()] =
            e.is_regular_file() ? bwtest::readFile(e.path()) : std::string("<dir>");
    return out;
}

// `p` with an existing layer's cells changed, a new layer, and new notes:
// a save of it rewrites files the old manifest lists and adds two it doesn't.
Project edited(Project p) {
    p.layers[0].cells.at(0, 0) = cell(U'#', White, Red);
    Layer added = makeLayer(LayerKind::Cells, 3, 2, "added", 1, 1);
    added.cells.at(1, 1) = cell(U'@', Yellow, Blue);
    p.layers.add(std::move(added));
    p.notes = "saved again\n";
    return p;
}

} // namespace

TEST_CASE("a directory save over a project that fails before replacing a file leaves it as it was",
          "[project][io]") {
    if (::geteuid() == 0)
        SKIP("root writes into a read-only directory");
    const fs::path dir = scratch("overfail") / "piece";
    const Project p = everything();
    project::writeDirectory(p, dir);
    const auto before = tree(dir);
    const Project q = edited(p);

    // refs/ comes after layers/, log.md and notes.md, and can't be written
    REQUIRE(::chmod((dir / "refs").c_str(), 0555) == 0);
    CHECK_THROWS_AS(project::writeDirectory(q, dir), ProjectError);
    ::chmod((dir / "refs").c_str(), 0755);
    CHECK(tree(dir) == before);  // no new layer, no temporary, no file rewritten
    CHECK(project::read(dir) == p);

    project::writeDirectory(q, dir);
    CHECK(project::read(dir) == q);
}

TEST_CASE("a directory save over a project that fails while replacing files puts them back", "[project][io]") {
    const fs::path dir = scratch("overfail-rename") / "piece";
    Project p = everything();
    p.files["refs/a/x"] = "in a folder";
    project::writeDirectory(p, dir);
    const auto before = tree(dir);

    // refs/a is a file now, but the folder holding refs/a/x is still in the
    // way when its temporary is renamed, after the layers and the notes
    Project q = edited(p);
    q.files.erase("refs/a/x");
    q.files["refs/a"] = "a file";
    CHECK_THROWS_AS(project::writeDirectory(q, dir), ProjectError);
    CHECK(tree(dir) == before);
    CHECK(project::read(dir) == p);
}

TEST_CASE("a directory save that fails at the manifest puts back every file and directory", "[project][io]") {
    const fs::path dir = scratch("overfail-manifest") / "piece";
    const Project p = everything();
    project::writeDirectory(p, dir);
    const auto before = tree(dir);

    // a reference replaced and one added in two new folders, both renamed
    // into place before the manifest's rename fails
    Project q = edited(p);
    q.files["refs/sketch.png"] = "redrawn";
    q.files["refs/new/sub/file"] = "added";
    struct Reset {
        ~Reset() { project::testing::directoryStep = nullptr; }
    } reset;
    bool failed = false;
    project::testing::directoryStep = [&](std::string_view step, const fs::path&) {
        if (step != "wrote" || failed)
            return;
        // the manifest's temporary is renamed last, so once it is the only
        // one left, taking it away fails that rename
        std::vector<fs::path> tmps;
        for (const auto& e : fs::recursive_directory_iterator(dir))
            if (e.path().filename().string().starts_with(".bw-tmp-"))
                tmps.push_back(e.path());
        if (tmps.size() == 1 && tmps[0].parent_path() == dir) {
            fs::remove(tmps[0]);
            failed = true;
        }
    };
    std::string error;
    try {
        project::writeDirectory(q, dir);
    } catch (const ProjectError& e) {
        error = e.what();
    }
    project::testing::directoryStep = nullptr;
    REQUIRE(failed);
    CHECK(error.find("manifest.json") != std::string::npos);
    CHECK(tree(dir) == before);
    CHECK(project::read(dir) == p);
}

TEST_CASE("a directory save that can't remove a file the project dropped leaves the project as it was",
          "[project][io]") {
    if (::geteuid() == 0)
        SKIP("root writes into a read-only directory");
    const fs::path dir = scratch("stalefail") / "piece";
    const Project p = everything();
    project::writeDirectory(p, dir);
    const auto before = tree(dir);

    // a layer and the only reference dropped: nothing is written into refs/,
    // so only taking the reference away fails, after the layer's files are
    // gone from layers/ and the manifest is replaced
    Project q = edited(p);
    REQUIRE(q.layers.remove(3));
    q.files.erase("refs/sketch.png");
    REQUIRE(::chmod((dir / "refs").c_str(), 0555) == 0);
    CHECK_THROWS_AS(project::writeDirectory(q, dir), ProjectError);
    ::chmod((dir / "refs").c_str(), 0755);
    CHECK(tree(dir) == before);
    CHECK(project::read(dir) == p);

    // and once it can, nothing it set aside is left behind
    project::writeDirectory(q, dir);
    CHECK(project::read(dir) == q);
    for (const auto& [name, bytes] : tree(dir))
        CHECK(name.find(".bw-") == std::string::npos);
    CHECK_FALSE(fs::exists(dir / "refs"));
}

TEST_CASE("a directory save that can't remove what it set aside leaves a project that reads",
          "[project][io][safety]") {
    // as in "a directory save removes a link put at an entry's own name",
    // with a layer dropped too, but nothing set aside can be removed once
    // the save is done
    const fs::path dir = scratch("asidefail") / "piece";
    project::writeDirectory(everything(), dir);
    Project p = everything();
    p.notes = "saved again";
    REQUIRE(p.layers.remove(3));
    struct Reset {
        ~Reset() {
            project::testing::directoryStep = nullptr;
            project::testing::systemCall = nullptr;
        }
    } reset;
    project::testing::directoryStep = [&](std::string_view step, const fs::path& at) {
        if (step != "scan")
            return;
        fs::rename(at / "notes.md", at / "moved");
        fs::create_symlink("moved", at / "notes.md");
    };
    std::vector<fs::path> refused;
    project::testing::systemCall = [&](std::string_view call, const fs::path& at) {
        if (call != "unlinkat" || !at.filename().string().starts_with(".bw-old-"))
            return 0;
        refused.push_back(at);
        return EACCES;
    };
    project::writeDirectory(p, dir);
    project::testing::directoryStep = nullptr;
    project::testing::systemCall = nullptr;
    // the link and the layer's two files stay under their hidden names
    REQUIRE(refused.size() == 3);
    std::size_t links = 0, inLayers = 0;
    for (const fs::path& at : refused) {
        CHECK(fs::exists(fs::symlink_status(at)));
        links += fs::is_symlink(fs::symlink_status(at));
        inLayers += at.parent_path() == dir / "layers";
    }
    CHECK(links == 1);
    CHECK(inLayers == 2);
    Project kept = p;
    kept.notes.clear();
    kept.files["moved"] = "saved again";
    CHECK(project::read(dir) == kept);

    // and the next save leaves them, as it leaves every hidden file it
    // didn't make
    project::writeDirectory(kept, dir);
    for (const fs::path& at : refused)
        CHECK(fs::exists(fs::symlink_status(at)));
    CHECK(project::read(dir) == kept);
}

TEST_CASE("a directory save without a no-replace rename never replaces a file put at its hidden name",
          "[project][io][safety]") {
    // renameat2 can't refuse to replace (as on a disk without it), and just
    // as the save is about to move a dropped file to a hidden name, someone
    // puts a file there
    const fs::path dir = scratch("noreplace") / "piece";
    project::writeDirectory(everything(), dir);
    Project p = everything();
    p.notes.clear();
    struct Reset {
        ~Reset() { project::testing::systemCall = nullptr; }
    } reset;
    fs::path raced;
    project::testing::systemCall = [&](std::string_view call, const fs::path& at) {
        if (call == "renameat2")
            return ENOSYS;
        if (call == "noreplace" && raced.empty()) {
            raced = at;
            writeBytes(at, "sentinel");
        }
        return 0;
    };
    project::writeDirectory(p, dir);
    project::testing::systemCall = nullptr;
    REQUIRE_FALSE(raced.empty());
    CHECK(raced.filename().string().starts_with(".bw-old-"));
    REQUIRE(fs::is_regular_file(fs::symlink_status(raced)));
    CHECK(bwtest::readFile(raced) == "sentinel");
    CHECK_FALSE(fs::exists(dir / "notes.md"));
    CHECK(project::read(dir) == p);

    // and on a disk without hard links either, where no rename can refuse
    // to replace, the save refuses the move and puts the directory back
    fs::remove(raced);
    project::writeDirectory(everything(), dir);
    const auto before = tree(dir);
    int links = 0;
    project::testing::systemCall = [&](std::string_view call, const fs::path&) {
        if (call == "renameat2")
            return ENOSYS;
        if (call == "linkat") {
            ++links;
            return EPERM;
        }
        return 0;
    };
    CHECK_THROWS_AS(project::writeDirectory(p, dir), ProjectError);
    project::testing::systemCall = nullptr;
    CHECK(links == 1);
    CHECK(tree(dir) == before);
    CHECK(project::read(dir) == everything());
}

TEST_CASE("a directory save refuses to replace a file it can't read", "[project][io][safety]") {
    // a failure after notes.md is replaced would have no old bytes to give
    // it back, so the save never gets that far
    const fs::path dir = scratch("unreadable-old") / "piece";
    const Project p = everything();
    project::writeDirectory(p, dir);
    Project q = p;
    q.notes = "saved again\n";
    struct Reset {
        ~Reset() { project::testing::directoryStep = nullptr; }
    } reset;
    bool scanned = false;
    project::testing::directoryStep = [&](std::string_view step, const fs::path&) {
        if (step != "scan")
            return;
        scanned = true;
        throw ProjectError("failed on purpose");
    };
    std::string error;
    const auto save = [&] {
        try {
            project::writeDirectory(q, dir);
        } catch (const ProjectError& e) {
            error = e.what();
        }
        project::testing::directoryStep = nullptr;
    };

    SECTION("a file it can't read") {
        if (::geteuid() == 0)
            SKIP("root reads any file");
        const auto before = tree(dir);
        REQUIRE(::chmod((dir / "notes.md").c_str(), 0) == 0);
        save();
        ::chmod((dir / "notes.md").c_str(), 0644);
        INFO(error);
        CHECK(error.find((dir / "notes.md").string()) != std::string::npos);
        CHECK_FALSE(scanned);
        CHECK(tree(dir) == before);
        CHECK(project::read(dir) == p);
    }
    SECTION("something that isn't a file or a directory") {
        fs::remove(dir / "notes.md");
        REQUIRE(::mkfifo((dir / "notes.md").c_str(), 0600) == 0);
        const auto before = tree(dir);
        save();
        INFO(error);
        CHECK(error.find((dir / "notes.md").string()) != std::string::npos);
        CHECK_FALSE(scanned);
        CHECK(fs::is_fifo(fs::symlink_status(dir / "notes.md")));
        CHECK(tree(dir) == before);
    }
}

namespace {

// The descriptors this process holds open.
long openDescriptors() {
    return long(std::distance(fs::directory_iterator("/dev/fd"), fs::directory_iterator()));
}

// Stops counting allocations; how many were counted.
long stopCounting() {
    const long made = bwtest::allocations;
    bwtest::allocations = bwtest::failAllocation = -1;
    return made;
}

// Stops counting allocations, and clears the hooks, however a test leaves.
struct AllocationReset {
    ~AllocationReset() {
        bwtest::allocations = bwtest::failAllocation = -1;
        bwtest::failNextAllocation = bwtest::failAllocations = false;
        project::testing::directoryStep = nullptr;
        project::testing::systemCall = nullptr;
    }
};

} // namespace

TEST_CASE("a directory save that runs out of memory at any allocation leaves the directory as it was",
          "[project][io][safety]") {
    // A run for each allocation the save makes, in which that one fails:
    // the save fails with std::bad_alloc and leaves the directory as it
    // found it, or (the failure falling after it is done, or caught where
    // the save gives nothing up) succeeds; and either way it leaves no
    // descriptor open.
    if (!fs::is_directory("/dev/fd"))
        SKIP("no /dev/fd to count descriptors in");
    // `root` is made anew for each run, holding `old` saved at `dir`, or
    // where `there` says an empty directory at `dir`, which a failed save
    // leaves
    const auto sweep = [](const fs::path& root, const fs::path& dir, const std::optional<Project>& old,
                          const Project& q, bool there = false) {
        AllocationReset reset;
        long failed = 0;
        for (long n = 0;; ++n) {
            fs::remove_all(root);
            fs::create_directories(root);
            if (old)
                project::writeDirectory(*old, dir);
            else if (there)
                fs::create_directory(dir);
            REQUIRE(fs::is_directory(dir) == (old || there));
            const auto before = tree(root);
            const long fds = openDescriptors();
            std::string error;
            bool threw = false;
            long made = 0;
            bwtest::failAllocation = n;
            bwtest::allocations = 0;
            try {
                project::writeDirectory(q, dir);
            } catch (const std::bad_alloc&) {
                threw = true;
            } catch (const std::exception& e) {
                made = stopCounting();  // before the test's own allocations
                threw = true;
                error = e.what();
            }
            if (bwtest::allocations >= 0)
                made = stopCounting();
            INFO("allocation " << n << " of " << made << ": " << error);
            CHECK(openDescriptors() == fds);
            if (made <= n) {  // none failed
                REQUIRE_FALSE(threw);
                CHECK(project::read(dir) == q);
                break;
            }
            if (threw) {
                ++failed;
                CHECK(error.empty());
                CHECK(tree(root) == before);
                CHECK(fs::is_directory(dir) == (old || there));
            } else {
                CHECK(project::read(dir) == q);
            }
        }
        return failed;
    };

    SECTION("over a project") {
        const fs::path root = scratch("alloc-every-over");
        Project p = everything();
        p.files["refs/old/gone"] = "dropped";
        Project q = edited(p);
        REQUIRE(q.layers.remove(3));
        q.files.erase("refs/old/gone");
        q.files["refs/new/sub/file"] = "added";
        CHECK(sweep(root, root / "piece", p, q) > 100);
    }
    SECTION("a first save, its parents made") {
        const fs::path root = scratch("alloc-every-first");
        CHECK(sweep(root, root / "a" / "b" / "piece", std::nullopt, edited(everything())) > 100);
    }
    SECTION("a first save into a directory that is there") {
        const fs::path root = scratch("alloc-every-empty");
        CHECK(sweep(root, root / "piece", std::nullopt, edited(everything()), true) > 100);
    }
}

TEST_CASE("a rollback that runs out of memory at any allocation still takes every step it can",
          "[project][io][safety]") {
    // The save fails at the scan and the rollback can't remove zz-added; in
    // a run for each allocation from there on, that one fails. The save
    // fails with a ProjectError; every path left otherwise than the save
    // found it is named in it, or it says some couldn't be; and no
    // descriptor is left open.
    if (!fs::is_directory("/dev/fd"))
        SKIP("no /dev/fd to count descriptors in");
    const fs::path dir = scratch("alloc-every-rollback") / "piece";
    Project p = everything();
    p.files["refs/old/gone"] = "dropped";
    Project q = edited(p);
    q.files["zz-added"] = "new";
    q.files["refs/new/sub/file"] = "added";
    AllocationReset reset;
    long runs = 0;
    for (long n = 0;; ++n) {
        fs::remove_all(dir);
        project::writeDirectory(p, dir);
        const auto before = tree(dir);
        const long fds = openDescriptors();
        project::testing::directoryStep = [n](std::string_view step, const fs::path&) {
            if (step == "scan") {
                bwtest::failAllocation = n;
                bwtest::allocations = 0;
                throw 7;
            }
        };
        project::testing::systemCall = [&](std::string_view call, const fs::path& at) {
            return bwtest::allocations >= 0 && call == "unlinkat" && at == dir / "zz-added" ? EIO : 0;
        };
        std::string error = "not a ProjectError";
        long made = 0;
        try {
            project::writeDirectory(q, dir);
        } catch (const ProjectError& e) {
            made = stopCounting();  // before the test's own allocations
            error = e.what();
        } catch (...) {
        }
        if (bwtest::allocations >= 0)
            made = stopCounting();
        project::testing::directoryStep = nullptr;
        project::testing::systemCall = nullptr;
        ++runs;
        INFO("allocation " << n << " of " << made << ": " << error);
        CHECK(openDescriptors() == fds);
        REQUIRE(error.find("couldn't be put back") != std::string::npos);
        const bool unnamed = error.find("couldn't be named") != std::string::npos;
        const auto after = tree(dir);
        std::set<std::string> differ;
        for (const auto& [name, bytes] : before)
            if (!after.count(name) || after.at(name) != bytes)
                differ.insert(name);
        for (const auto& [name, bytes] : after)
            if (!before.count(name))
                differ.insert(name);
        CHECK(differ.count("zz-added"));
        for (const std::string& name : differ) {
            INFO(name);
            CHECK((unnamed || error.find((dir / fs::path(name)).string()) != std::string::npos));
        }
        if (made <= n) {  // none failed: only zz-added is left
            CHECK(differ == std::set<std::string>{"zz-added"});
            break;
        }
    }
    CHECK(runs > 10);
}

#endif

TEST_CASE("the gradient's dither marks survive a save and a reload, in a 1.7 project or 2.3 styled",
          "[project][version][dither]") {
    // #160: a layer's "dither" holds its cells' marks (Cell::dithered), a bit
    // a cell in reading order
    const auto marksOf = [](const Canvas& c) {
        std::vector<std::pair<int, int>> at;
        for (int y = 0; y < c.height(); ++y)
            for (int x = 0; x < c.width(); ++x)
                if (c.at(x, y).dithered)
                    at.emplace_back(x, y);
        return at;
    };
    using At = std::vector<std::pair<int, int>>;
    Project p;
    p.layers = LayerStack(6, 2);
    Layer l = makeLayer(LayerKind::Cells, 6, 2, "fill");
    l.cells.at(1, 0).dithered = true;
    l.cells.at(5, 1).dithered = true;  // cell 11: the second byte
    const LayerId id = p.layers.add(std::move(l));
    const std::string key = "layers/" + std::to_string(id) + ".json";
    const auto layerOf = [&](const Project& q) -> const Layer& {
        const Layer* found = q.layers.find(id);
        REQUIRE(found);
        return *found;
    };

    Entries e = project::encode(p);
    CHECK(object(e.at("manifest.json")).value("version").toString() == "1.7");
    CHECK(object(e.at(key)).contains("dither"));
    CHECK(marksOf(layerOf(project::decode(e)).cells) == At{{1, 0}, {5, 1}});

    const fs::path dir = scratch("dither");
    project::writeZip(p, dir / "fill.bwp");
    CHECK(marksOf(layerOf(project::read(dir / "fill.bwp")).cells) == At{{1, 0}, {5, 1}});
    project::writeDirectory(p, dir / "fill");
    CHECK(marksOf(layerOf(project::read(dir / "fill")).cells) == At{{1, 0}, {5, 1}});

    SECTION("styled, it is 2.3") {
        Project styled = p;
        TextStyle style;
        style.effects.push_back(Effect{true, OutlineEffect{}});
        styled.layers.find(id)->props.style = style;
        const Entries se = project::encode(styled);
        CHECK(object(se.at("manifest.json")).value("version").toString() == "2.3");
        CHECK(marksOf(layerOf(project::decode(se)).cells) == At{{1, 0}, {5, 1}});
    }
    SECTION("without marks it stays 1.3 and writes no dither") {
        Project plain = p;
        plain.layers.find(id)->cells.at(1, 0).dithered = false;
        plain.layers.find(id)->cells.at(5, 1).dithered = false;
        const Entries pe = project::encode(plain);
        CHECK(object(pe.at("manifest.json")).value("version").toString() == "1.3");
        CHECK_FALSE(object(pe.at(key)).contains("dither"));
    }
    SECTION("a dither that isn't the layer's bitmap is refused") {
        for (const char* bad : {"!!!!", "AA==", "AAAA", "AAAAAA==", "ABA="}) {
            // not base64; one byte for 12 cells; three; four; a bit past cell 11
            INFO(bad);
            QJsonObject lo = object(e.at(key));
            lo["dither"] = bad;
            Entries broken = e;
            broken[key] = json(lo);
            CHECK_THROWS_AS(project::decode(broken), ProjectError);
        }
        QJsonObject lo = object(e.at(key));
        lo["dither"] = 7;
        Entries broken = e;
        broken[key] = json(lo);
        CHECK_THROWS_AS(project::decode(broken), ProjectError);
    }
}
