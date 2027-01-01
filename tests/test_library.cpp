// The Library's stamps (PLAN §12): the .ans + .json format, reading and
// checking it, scanning a library, categories, search and where the
// libraries are.

#include "fs_quirks.h"
#include "util.h"

#include "blockwright/irc.h"
#include "blockwright/library.h"
#include "blockwright/selection.h"

#include <catch2/interfaces/catch_interfaces_capture.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>

#include <chrono>
#include <future>
#include <memory>
#include <thread>

#include <csignal>

#include <QByteArray>
#include <QtGlobal>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/resource.h>
#include <sys/wait.h>
#endif

using namespace bw;
using namespace bw::library;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::path(BW_TEST_TMP) / "library" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << bytes;
}

Cell cell(char32_t ch, int fg, int bg = Black) {
    Cell c;
    c.ch = ch;
    c.fg = Color::indexed(std::uint8_t(fg));
    c.bg = Color::indexed(std::uint8_t(bg));
    return c;
}

// A 4x2 tree-ish block: blank cells round a trunk, black drawn as █.
CellBlock tree() {
    CellBlock b(4, 2);
    b.at(1, 0) = cell(U'▄', Green);
    b.at(2, 0) = cell(U'▄', LightGreen);
    b.at(1, 1) = cell(U'█', Black);  // black inside the part
    b.at(2, 1) = cell(U'▌', Brown);
    return b;
}

std::string sidecar(const std::string& body) { return "{" + body + "}"; }

constexpr std::string_view kBom = "\xEF\xBB\xBF";

Glyph stampCluster(std::vector<char32_t> cps) {
    const std::optional<Glyph> g = clusterPool().intern(cps, PoolCap::Capped);
    REQUIRE(g);
    return *g;
}

struct EnvGuard {
    const char* name;
    explicit EnvGuard(const char* n, const std::string& value) : name(n) {
        qputenv(n, QByteArray::fromStdString(value));
    }
    ~EnvGuard() { qunsetenv(name); }
};

} // namespace

TEST_CASE("a stamp written from cells reads back with its name, sidecar and cells") {
    const fs::path dir = scratch("roundtrip");
    const CellBlock b = tree();
    const StampFiles f = encodeStamp("Pine", "trees", {"tree", "night"}, b, true);
    writeStamp(dir / "pine.ans", f);
    REQUIRE(fs::exists(dir / "pine.json"));

    const Stamp s = readStamp(dir / "pine.ans");
    CHECK(s.name == "Pine");
    CHECK(s.displayName() == "Pine");
    CHECK(s.meta.category == "trees");
    CHECK(s.meta.tags == std::vector<std::string>{"tree", "night"});
    REQUIRE(s.art.sauce);
    CHECK(s.art.sauce->title == "Pine");
    CHECK(s.art.canvas.width() == 4);
    CHECK(s.art.canvas.height() == 2);
    const CellBlock back = s.block();
    REQUIRE(back.width == 4);
    REQUIRE(back.height == 2);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 4; ++x) {
            INFO(x << "," << y);
            CHECK(back.at(x, y).ch == b.at(x, y).ch);
            CHECK(back.at(x, y).fg.paletteIndex() == b.at(x, y).fg.paletteIndex());
            CHECK(back.at(x, y).bg.paletteIndex() == b.at(x, y).bg.paletteIndex());
            CHECK(isBlank(back.at(x, y)) == isBlank(b.at(x, y)));
        }
    // The black █ is not blank: it is drawn.
    CHECK_FALSE(isBlank(back.at(1, 1)));
    CHECK(isBlank(back.at(0, 0)));
    CHECK(isBlank(back.at(3, 1)));

    // The sidecar's bytes are the encoder's widest row.
    std::size_t widest = 0;
    for (const std::string& line : irc::encodeCanvas(s.art.canvas))
        widest = std::max(widest, line.size());
    CHECK(widest > 0);
    CHECK(s.meta.ircBytes == widest);
    CHECK(widestRowBytes(s.art.canvas) == widest);
}

TEST_CASE("a malformed sidecar is refused") {
    const char* bad[] = {
        "",
        "not json",
        "[1, 2]",
        R"({"category": "sky", "tags": [], "ircBytes": 1, "name": "x"})",  // unknown key
        R"({"tags": [], "ircBytes": 1})",                                   // no category
        R"({"category": "", "tags": [], "ircBytes": 1})",
        R"({"category": "  ", "tags": [], "ircBytes": 1})",
        R"({"category": 3, "tags": [], "ircBytes": 1})",
        R"({"category": "sky", "ircBytes": 1})",                            // no tags
        R"({"category": "sky", "tags": "star", "ircBytes": 1})",
        R"({"category": "sky", "tags": [1], "ircBytes": 1})",
        R"({"category": "sky", "tags": [""], "ircBytes": 1})",
        R"({"category": "sky", "tags": ["a\tb"], "ircBytes": 1})",
        R"({"category": "sky", "tags": ["a,b"], "ircBytes": 1})",           // library list joins tags with ','
        R"({"category": "sky", "tags": []})",                               // no ircBytes
        R"({"category": "sky", "tags": [], "ircBytes": -1})",
        R"({"category": "sky", "tags": [], "ircBytes": 1.5})",
        R"({"category": "sky", "tags": [], "ircBytes": "12"})",
    };
    for (const char* j : bad) {
        INFO(j);
        CHECK_THROWS_AS(parseSidecar(j), LibraryError);
    }
}

TEST_CASE("readStamp refuses a sidecar that disagrees with the art, or a stamp missing a part") {
    const fs::path dir = scratch("refuse");
    const StampFiles f = encodeStamp("Pine", "trees", {}, tree(), true);
    const StampMeta m = parseSidecar(f.json);

    put(dir / "wrong.ans", f.ans);
    put(dir / "wrong.json", sidecarJson({"trees", {}, m.ircBytes + 1}));
    try {
        readStamp(dir / "wrong.ans");
        FAIL("read a stamp whose sidecar is wrong");
    } catch (const LibraryError& e) {
        CHECK(std::string(e.what()) == "sidecar says the widest row is " + std::to_string(m.ircBytes + 1) +
                                           " IRC bytes; the art's is " + std::to_string(m.ircBytes));
    }

    put(dir / "alone.ans", f.ans);
    CHECK_THROWS_AS(readStamp(dir / "alone.ans"), LibraryError);

    // No SAUCE, so no name.
    put(dir / "plain.ans", "\x1b[0;32mx\x1b[0m\r\n");
    put(dir / "plain.json", sidecarJson({"trees", {}, 0}));
    CHECK_THROWS_AS(readStamp(dir / "plain.ans"), LibraryError);

    // A SAUCE record with an empty title.
    AnsiDocument d = parseAnsi(f.ans);
    d.sauce->title.clear();
    put(dir / "untitled.ans", writeAnsi(d).bytes);
    put(dir / "untitled.json", f.json);
    CHECK_THROWS_AS(readStamp(dir / "untitled.ans"), LibraryError);

    CHECK_THROWS_AS(readStamp(dir / "missing.ans"), LibraryError);

    // Every cell blank: placing it would write nothing.
    AnsiDocument blank;
    blank.canvas = Canvas(3, 1);
    blank.sauce = Sauce::fresh(3, 1);
    blank.sauce->title = "Blank";
    const std::string blankAns = writeAnsi(blank).bytes;
    put(dir / "blank.ans", blankAns);
    put(dir / "blank.json", sidecarJson({"test", {}, widestRowBytes(parseAnsi(blankAns).canvas)}));
    try {
        readStamp(dir / "blank.ans");
        FAIL("read an all-blank stamp");
    } catch (const LibraryError& e) {
        CHECK(std::string(e.what()).find("every cell is blank") != std::string::npos);
    }
}

TEST_CASE("a stamp with a wide glyph and a cluster is written as UTF-8 with a byte order mark and reads back") {
    const fs::path dir = scratch("utf8");
    const Glyph acute = stampCluster({U'e', U'́'});
    CellBlock b(5, 2);
    b.at(0, 0) = cell(U'中', Yellow, Blue);  // 中, a pair
    b.at(1, 0) = cell(U'中', Yellow, Blue);
    b.at(1, 0).ch = Glyph::continuation();
    b.at(2, 0) = cell(U'e', LightGreen);
    b.at(2, 0).ch = acute;
    b.at(3, 0) = cell(U'▄', Green);  // CP437 cells beside them stay as they are
    b.at(1, 1) = cell(U'█', Black);
    const StampFiles f = encodeStamp("Han", "symbols", {"wide"}, b, true);
    REQUIRE(f.ans.starts_with(kBom));
    CHECK(f.ans.find("中") != std::string::npos);
    CHECK(f.ans.find("é") != std::string::npos);
    CHECK(f.json.find("\"encoding\": \"utf-8\"") != std::string::npos);
    writeStamp(dir / "han.ans", f);
    CHECK(bwtest::readFile(dir / "han.ans") == f.ans);

    const Stamp s = readStamp(dir / "han.ans");
    CHECK(s.meta.encoding == TextEncoding::Utf8);
    CHECK(s.art.encoding == TextEncoding::Utf8);
    REQUIRE(s.art.canvas.width() == 5);
    REQUIRE(s.art.canvas.height() == 2);
    const Canvas& cv = s.art.canvas;
    CHECK(cv.at(0, 0).ch == Glyph(U'中'));
    CHECK(cv.at(1, 0).ch.isContinuation());
    CHECK(cv.at(0, 0).fg == b.at(0, 0).fg);
    CHECK(cv.at(0, 0).bg == b.at(0, 0).bg);
    CHECK(cv.at(2, 0).ch == acute);
    CHECK(cv.at(2, 0).fg == b.at(2, 0).fg);
    CHECK(cv.at(3, 0).ch == Glyph(U'▄'));
    CHECK(cv.at(1, 1).ch == Glyph(U'█'));
    // saved again from what it read, it is the same stamp
    const StampFiles again = encodeStamp(s.name, s.meta.category, s.meta.tags, s.block(), s.art.ice);
    CHECK(again.ans.substr(0, again.ans.size() - 128) == f.ans.substr(0, f.ans.size() - 128));
    CHECK(again.json == f.json);
}

TEST_CASE("writeStamp leaves the old stamp intact when a file can't be written") {
    const fs::path dir = scratch("atomic");
    const StampFiles old = encodeStamp("Pine", "trees", {"old"}, tree(), true);
    CellBlock wide(5, 1);
    wide.at(0, 0) = cell(U'#', Red);
    const StampFiles next = encodeStamp("Pine", "trees", {"new"}, wide, true);

    SECTION("the sidecar can't be written") {
        writeStamp(dir / "pine.ans", old);
        // A sidecar that can't be replaced: a directory in its place.
        fs::remove(dir / "pine.json");
        fs::create_directory(dir / "pine.json");
        put(dir / "pine.json" / "keep", "x");
        CHECK_THROWS_AS(writeStamp(dir / "pine.ans", next), LibraryError);
        CHECK(bwtest::readFile(dir / "pine.ans") == old.ans);
    }
    SECTION("the art can't be written") {
        writeStamp(dir / "pine.ans", old);
        fs::remove(dir / "pine.ans");
        fs::create_directory(dir / "pine.ans");
        put(dir / "pine.ans" / "keep", "x");
        CHECK_THROWS_AS(writeStamp(dir / "pine.ans", next), LibraryError);
        CHECK(bwtest::readFile(dir / "pine.json") == old.json);
    }
    SECTION("both replace the old pair when they can") {
        writeStamp(dir / "pine.ans", old);
        writeStamp(dir / "pine.ans", next);
        CHECK(readStamp(dir / "pine.ans").meta.tags == std::vector<std::string>{"new"});
        CHECK(readStamp(dir / "pine.ans").art.canvas.width() == 5);
    }
    SECTION("a symbolic link is never written through") {
        if (!bwtest::symlinksWork())
            SKIP("the symbolic-link tests don't run here: no right to make links (fs_quirks.h)");
        const fs::path outside = scratch("atomic-outside") / "target.ans";
        put(outside, "outside");
        fs::create_symlink(outside, dir / "pine.ans");
        CHECK_THROWS_AS(writeStamp(dir / "pine.ans", next), LibraryError);
        CHECK(bwtest::readFile(outside) == "outside");
        CHECK_FALSE(fs::exists(dir / "pine.json"));
    }
}

TEST_CASE("a name only replaces the stamp with that title; others get -2, -3") {
    const fs::path dir = scratch("names");
    const auto save = [&](const std::string& name) {
        const StampTarget t = stampPathFor(dir, name);
        writeStamp(t.path, encodeStamp(name, "test", {}, tree(), true));
        return t;
    };
    // ♥ and ☺ (CP437 0x03 and 0x01) have no ASCII letter or digit.
    const StampTarget heart = save("\x03");
    CHECK(heart.path == dir / "u2665.ans");
    CHECK_FALSE(heart.exists);
    const StampTarget smile = save("\x01");
    CHECK(smile.path == dir / "u263a.ans");
    CHECK(readStamp(dir / "u2665.ans").name == "\x03");
    CHECK(readStamp(dir / "u263a.ans").displayName() == "☺");

    CHECK(save("Oak Tree").path == dir / "oak-tree.ans");
    const StampTarget other = save("oak-tree");
    CHECK(other.path == dir / "oak-tree-2.ans");
    CHECK_FALSE(other.exists);
    CHECK(save("OAK TREE").path == dir / "oak-tree-3.ans");
    // The same title again finds its own file, wherever it is.
    const StampTarget again = stampPathFor(dir, "oak-tree");
    CHECK(again.path == dir / "oak-tree-2.ans");
    CHECK(again.exists);
    CHECK(stampPathFor(dir, "Oak Tree").path == dir / "oak-tree.ans");
    CHECK(readStamp(dir / "oak-tree.ans").name == "Oak Tree");

    // A lone sidecar holds its name too.
    put(dir / "fir.json", "{}");
    CHECK(stampPathFor(dir, "Fir").path == dir / "fir-2.ans");
}

TEST_CASE("a gap in the -n series never lets a name be saved twice") {
    const fs::path dir = scratch("gap");
    for (const char* n : {"Oak Tree", "oak-tree", "OAK TREE"})
        writeStamp(stampPathFor(dir, n).path, encodeStamp(n, "test", {}, tree(), true));
    REQUIRE(fs::exists(dir / "oak-tree-3.ans"));
    fs::remove(dir / "oak-tree-2.ans");
    fs::remove(dir / "oak-tree-2.json");
    // #582 N1: OAK TREE is still in -3, so that is where it goes.
    const StampTarget t = stampPathFor(dir, "OAK TREE");
    CHECK(t.path == dir / "oak-tree-3.ans");
    CHECK(t.exists);
    // A new title takes the lowest free slot.
    const StampTarget fresh = stampPathFor(dir, "Oak; Tree");
    CHECK(fresh.path == dir / "oak-tree-2.ans");
    CHECK_FALSE(fresh.exists);
    // Other slugs that start the same way are not this one's slots.
    writeStamp(dir / "oak-tree-x.ans", encodeStamp("Oak Tree X", "test", {}, tree(), true));
    writeStamp(dir / "oak-tree-02.ans", encodeStamp("Oak Tree 02", "test", {}, tree(), true));
    CHECK(stampPathFor(dir, "Oak; Tree").path == dir / "oak-tree-2.ans");
}

TEST_CASE("writeStamp says when the old sidecar can't be put back") {
    const fs::path dir = scratch("restore");
    const StampFiles old = encodeStamp("Pine", "trees", {"old"}, tree(), true);
    CellBlock wide(5, 1);
    wide.at(0, 0) = cell(U'#', Red);
    const StampFiles next = encodeStamp("Pine", "trees", {"new"}, wide, true);
    writeStamp(dir / "pine.ans", old);
    struct Reset {
        ~Reset() { testing::writeStampFault = nullptr; }
    } reset;

    SECTION("the art's rename fails: the old pair is put back") {
        testing::writeStampFault = [](std::string_view step) {
            if (step == "art")
                throw LibraryError("art: injected");
        };
        try {
            writeStamp(dir / "pine.ans", next);
            FAIL("no error");
        } catch (const LibraryError& e) {
            CHECK(std::string(e.what()) == "art: injected");
        }
        CHECK(bwtest::readFile(dir / "pine.ans") == old.ans);
        CHECK(bwtest::readFile(dir / "pine.json") == old.json);
        CHECK_NOTHROW(readStamp(dir / "pine.ans"));
    }
    SECTION("and the restore fails too: the error says so") {
        testing::writeStampFault = [](std::string_view step) {
            if (step == "art" || step == "restore")
                throw LibraryError(std::string(step) + ": injected");
        };
        try {
            writeStamp(dir / "pine.ans", next);
            FAIL("no error");
        } catch (const LibraryError& e) {
            CHECK(std::string(e.what()) == "art: injected; the old sidecar could not be put back either (restore: "
                                           "injected), so the new sidecar no longer matches the old art");
        }
    }
    SECTION("a new stamp whose art fails leaves no sidecar") {
        testing::writeStampFault = [](std::string_view step) {
            if (step == "art")
                throw LibraryError("art: injected");
        };
        CHECK_THROWS_AS(writeStamp(dir / "fir.ans", next), LibraryError);
        CHECK_FALSE(fs::exists(dir / "fir.json"));
        CHECK_FALSE(fs::exists(dir / "fir.ans"));
    }
}

namespace {

std::vector<std::string> namesIn(const fs::path& dir) {
    std::vector<std::string> out;
    for (const auto& e : fs::directory_iterator(dir))
        out.push_back(e.path().filename().string());
    std::sort(out.begin(), out.end());
    return out;
}

#if defined(__linux__) || defined(__APPLE__)
// The descriptors this process holds open, as /dev/fd lists them (Linux's
// links to /proc/self/fd; macOS's is the fdesc file system)
std::size_t openDescriptors() {
    std::size_t n = 0;
    for ([[maybe_unused]] const auto& e : fs::directory_iterator("/dev/fd"))
        ++n;
    return n;
}
#endif

} // namespace

TEST_CASE("a failed write leaves no temporary file, no open descriptor, and the old pair") {
    const fs::path dir = scratch("staged");
    const StampFiles old = encodeStamp("Pine", "trees", {"old"}, tree(), true);
    CellBlock big(300, 10);
    for (int x = 0; x < 300; ++x)
        big.at(x, 0) = cell(U'#', Red);
    const StampFiles next = encodeStamp("Pine", "trees", {"new"}, big, true);
    writeStamp(dir / "pine.ans", old);
    const std::vector<std::string> before = namesIn(dir);
    REQUIRE(before == std::vector<std::string>{"pine.ans", "pine.json"});

#ifndef _WIN32
    SECTION("a write that runs out of room part way (RLIMIT_FSIZE, in a child)") {
        const pid_t child = ::fork();
        REQUIRE(child >= 0);
        if (child == 0) {
            ::signal(SIGXFSZ, SIG_IGN);
            const rlimit lim{100, RLIM_INFINITY};
            ::setrlimit(RLIMIT_FSIZE, &lim);
            int status = 1;
            try {
                writeStamp(dir / "pine.ans", next);
            } catch (const LibraryError& e) {
                status = std::string(e.what()).find("File too large") != std::string::npos ? 0 : 2;
            }
            ::_exit(status);
        }
        int status = -1;
        REQUIRE(::waitpid(child, &status, 0) == child);
        REQUIRE(WIFEXITED(status));
        CHECK(WEXITSTATUS(status) == 0);
        CHECK(namesIn(dir) == before);
        CHECK(bwtest::readFile(dir / "pine.ans") == old.ans);
        CHECK(bwtest::readFile(dir / "pine.json") == old.json);
    }
#endif
    SECTION("fsync fails") {
        struct Reset {
            ~Reset() { testing::writeStampFault = nullptr; }
        } reset;
        testing::writeStampFault = [](std::string_view step) {
            if (step == "fsync")
                throw LibraryError("fsync: injected");
        };
#if defined(__linux__) || defined(__APPLE__)
        const std::size_t fds = openDescriptors();
#endif
        try {
            writeStamp(dir / "pine.ans", next);
            FAIL("no error");
        } catch (const LibraryError& e) {
            CHECK(std::string(e.what()).find("write failed: No space left on device") != std::string::npos);
        }
#if defined(__linux__) || defined(__APPLE__)
        CHECK(openDescriptors() == fds);
#endif
        CHECK(namesIn(dir) == before);
        CHECK(bwtest::readFile(dir / "pine.ans") == old.ans);
        CHECK(bwtest::readFile(dir / "pine.json") == old.json);
    }
}

TEST_CASE("a text style preset gets the lowest free <slug>.style.json and never replaces a file") {
    const fs::path dir = scratch("presets");
    TextStyleEntry entry;
    entry.name = "Neon Sign";
    entry.category = "neon";
    entry.style = TextStyle{{Effect{true, OutlineEffect{}}}};

    // a folder that doesn't exist yet is made
    const fs::path inside = dir / "user";
    CHECK(textStylePathFor(inside, entry.name) == inside / "neon-sign.style.json");
    const fs::path first = writeTextStyle(inside, entry);
    CHECK(first == inside / "neon-sign.style.json");
    CHECK(readTextStyleEntry(first).style == entry.style);

    // a file in any case, of any kind, holds its slot
    put(inside / "NEON-SIGN-2.STYLE.JSON", "not mine");
    entry.tags = {"second"};
    const fs::path third = writeTextStyle(inside, entry);
    CHECK(third == inside / "neon-sign-3.style.json");
    CHECK(bwtest::readFile(inside / "NEON-SIGN-2.STYLE.JSON") == "not mine");
    CHECK(readTextStyleEntry(first).tags.empty());
    CHECK(readTextStyleEntry(third).tags == std::vector<std::string>{"second"});

    // an entry the parser would refuse is refused before anything is written
    TextStyleEntry bad = entry;
    bad.name = "Bad";
    bad.category = "";
    CHECK_THROWS_AS(writeTextStyle(inside, bad), LibraryError);
    CHECK_FALSE(fs::exists(inside / "bad.style.json"));
}

namespace {

std::vector<std::string> names(const std::vector<Collection>& cs) {
    std::vector<std::string> out;
    for (const Collection& c : cs)
        out.push_back(c.name);
    return out;
}

// The bytes of every file under `dir`, by relative path.
std::map<std::string, std::string> snapshot(const fs::path& dir) {
    std::map<std::string, std::string> out;
    for (const fs::directory_entry& e : fs::recursive_directory_iterator(dir))
        out[e.path().lexically_relative(dir).generic_string()] =
            e.is_regular_file() ? bwtest::readFile(e.path()) : std::string("<dir>");
    return out;
}

std::string refusal(const std::function<void()>& f) {
    try {
        f();
    } catch (const LibraryError& e) {
        return e.what();
    }
    return "no error";
}

} // namespace

TEST_CASE("deleting a collection removes its folder and only that") {
    const fs::path lib = scratch("coll-delete");
    createCollection(lib, "Trees");
    createCollection(lib, "Rocks");
    addStamp(lib, "Trees", "Pine", {}, tree(), true);
    addStamp(lib, "Trees", "Oak", {}, tree(), true);
    writeStamp(lib / "top.ans", encodeStamp("Top", "loose", {}, tree(), true));

    const Removed r = deleteCollection(lib, "Trees", Removal::Delete);
    CHECK(r.stamps == 2);
    CHECK_FALSE(r.trashed);
    CHECK_FALSE(fs::exists(lib / "trees"));
    CHECK(names(collections(lib)) == std::vector<std::string>{"Rocks"});
    CHECK(fs::exists(lib / "top.ans"));
    CHECK(refusal([&] { deleteCollection(lib, "Trees", Removal::Delete); }) ==
          "no collection named \"Trees\" in " + lib.string());
}

TEST_CASE("renaming a collection moves its folder and rewrites its stamps' category") {
    const fs::path lib = scratch("coll-rename");
    createCollection(lib, "Trees");
    const fs::path pine = addStamp(lib, "Trees", "Pine", {"green"}, tree(), true);
    const std::string art = bwtest::readFile(pine);

    const Collection c = renameCollection(lib, "Trees", "Forest Things");
    CHECK(c.name == "Forest Things");
    CHECK(c.dir == lib / "forest-things");
    CHECK(c.stamps == 1);
    CHECK_FALSE(fs::exists(lib / "trees"));
    const Stamp s = readStamp(lib / "forest-things" / "pine.ans");
    CHECK(s.meta.category == "Forest Things");
    CHECK(s.meta.tags == std::vector<std::string>{"green"});
    CHECK(bwtest::readFile(s.path) == art);
    CHECK(bwtest::readFile(c.dir / kCollectionMarker) == "Forest Things\n");

    SECTION("a new name with the same slug keeps the folder") {
        const Collection d = renameCollection(lib, "Forest Things", "forest things");
        CHECK(d.dir == lib / "forest-things");
        CHECK(names(collections(lib)) == std::vector<std::string>{"forest things"});
        CHECK(readStamp(d.dir / "pine.ans").meta.category == "forest things");
    }
    SECTION("onto another collection's name or folder: refused, nothing moves") {
        createCollection(lib, "Rocks");
        const auto before = snapshot(lib);
        CHECK(refusal([&] { renameCollection(lib, "Forest Things", "Rocks"); }) ==
              "a collection named \"Rocks\" already exists");
        CHECK_THAT(refusal([&] { renameCollection(lib, "Forest Things", "rocks?"); }),
                   Catch::Matchers::ContainsSubstring("already exists"));
        CHECK(refusal([&] { renameCollection(lib, "Nope", "Other"); }) ==
              "no collection named \"Nope\" in " + lib.string());
        CHECK(snapshot(lib) == before);
    }
}

TEST_CASE("removing a stamp takes its art and sidecar, inside the library only") {
    const fs::path root = scratch("coll-remove");
    const fs::path lib = root / "user";
    createCollection(lib, "Mine");
    const fs::path p = addStamp(lib, "Mine", "Pine", {}, tree(), true);
    addStamp(lib, "Mine", "Oak", {}, tree(), true);
    writeStamp(root / "bundled" / "fir.ans", encodeStamp("Fir", "trees", {}, tree(), true));

    const Removed r = removeStamp(lib, p, Removal::Delete);
    CHECK(r.stamps == 1);
    CHECK_FALSE(fs::exists(p));
    CHECK_FALSE(fs::exists(lib / "mine" / "pine.json"));
    CHECK(fs::exists(lib / "mine" / "oak.ans"));

    CHECK_THAT(refusal([&] { removeStamp(lib, root / "bundled" / "fir.ans", Removal::Delete); }),
               Catch::Matchers::ContainsSubstring("isn't in the library"));
    CHECK_THAT(refusal([&] { removeStamp(lib, lib / "mine" / ".." / ".." / "bundled" / "fir.ans", Removal::Delete); }),
               Catch::Matchers::ContainsSubstring("isn't in the library"));
    CHECK(fs::exists(root / "bundled" / "fir.ans"));
    CHECK_THAT(refusal([&] { removeStamp(lib, p, Removal::Delete); }), Catch::Matchers::EndsWith("doesn't exist"));
    CHECK_THAT(refusal([&] { removeStamp(lib, lib / "mine" / "oak.json", Removal::Delete); }),
               Catch::Matchers::EndsWith("isn't a stamp's .ans"));
}

TEST_CASE("editing a stamp keeps its file where it can") {
    const fs::path lib = scratch("coll-edit");
    createCollection(lib, "Trees");
    createCollection(lib, "Rocks");
    const fs::path p = addStamp(lib, "Trees", "Pine", {"a"}, tree(), true);
    const std::string body = std::string(splitSauce(bwtest::readFile(p)).content);

    SECTION("a new name retitles it in place") {
        CHECK(editStamp(lib, p, {.name = "Tall Pine"}) == p);
        const Stamp s = readStamp(p);
        CHECK(s.name == "Tall Pine");
        CHECK(std::string(splitSauce(bwtest::readFile(p)).content) == body);
        CHECK(s.meta.category == "Trees");
    }
    SECTION("new tags stay in place; an empty list clears them") {
        CHECK(editStamp(lib, p, {.tags = std::vector<std::string>{"x", "y"}}) == p);
        CHECK(readStamp(p).meta.tags == std::vector<std::string>{"x", "y"});
        editStamp(lib, p, {.tags = std::vector<std::string>{}});
        CHECK(readStamp(p).meta.tags.empty());
    }
    SECTION("another collection's name moves it there") {
        const fs::path q = editStamp(lib, p, {.category = "Rocks"});
        CHECK(q == lib / "rocks" / "pine.ans");
        CHECK_FALSE(fs::exists(p));
        CHECK_FALSE(fs::exists(lib / "trees" / "pine.json"));
        CHECK(readStamp(q).meta.category == "Rocks");
        // A category no collection has: out to the top of the library.
        const fs::path t = editStamp(lib, q, {.category = "loose"});
        CHECK(t == lib / "pine.ans");
        CHECK(readStamp(t).meta.category == "loose");
        // And a top-level stamp given a collection's name goes into it.
        CHECK(editStamp(lib, t, {.category = "Trees"}) == p);
    }
    SECTION("a clash is refused and nothing changes") {
        addStamp(lib, "Rocks", "Pine", {}, tree(), true);
        addStamp(lib, "Trees", "Oak", {}, tree(), true);
        const auto before = snapshot(lib);
        CHECK_THAT(refusal([&] { editStamp(lib, p, {.category = "Rocks"}); }),
                   Catch::Matchers::ContainsSubstring("already holds a stamp named \"Pine\""));
        CHECK_THAT(refusal([&] { editStamp(lib, p, {.name = "Oak"}); }),
                   Catch::Matchers::ContainsSubstring("already holds a stamp named \"Oak\""));
        CHECK_THAT(refusal([&] { editStamp(lib, p, {.name = std::string(36, 'x')}); }),
                   Catch::Matchers::ContainsSubstring("35"));
        CHECK_THAT(refusal([&] { editStamp(lib, p, {.tags = std::vector<std::string>{"a,b"}}); }),
                   Catch::Matchers::ContainsSubstring("comma"));
        CHECK(snapshot(lib) == before);
    }
    SECTION("a failed write leaves the old files") {
        const auto before = snapshot(lib);
        struct Reset {
            ~Reset() { testing::writeStampFault = nullptr; }
        } reset;
        testing::writeStampFault = [](std::string_view step) {
            if (step == "art")
                throw LibraryError("art: injected");
        };
        CHECK_THROWS_AS(editStamp(lib, p, {.name = "Tall Pine"}), LibraryError);
        CHECK_THROWS_AS(editStamp(lib, p, {.category = "Rocks"}), LibraryError);
        CHECK(snapshot(lib) == before);
    }
}

TEST_CASE("collections never touch a read-only bundled library") {
#ifdef _WIN32
    SKIP("no POSIX file modes on Windows");
#else
    if (::geteuid() == 0)
        SKIP("root writes every folder");
    const fs::path root = scratch("coll-bundled");
    const fs::path bundled = root / "bundled", lib = root / "user";
    writeStamp(bundled / "trees" / "pine.ans", encodeStamp("Pine", "trees", {}, tree(), true));
    fs::permissions(bundled / "trees", fs::perms::owner_read | fs::perms::owner_exec);
    fs::permissions(bundled, fs::perms::owner_read | fs::perms::owner_exec);
    struct Unlock {
        fs::path a, b;
        ~Unlock() {
            fs::permissions(a, fs::perms::owner_all);
            fs::permissions(b, fs::perms::owner_all);
        }
    } unlock{bundled, bundled / "trees"};
    const auto before = snapshot(bundled);

    // A collection named like a bundled category is the user's own.
    createCollection(lib, "trees");
    const Added a = addStampFile(lib, "trees", bundled / "trees" / "pine.ans");
    CHECK(a.path == lib / "trees" / "pine.ans");
    editStamp(lib, a.path, {.name = "My Pine"});
    renameCollection(lib, "trees", "evergreens");
    deleteCollection(lib, "evergreens", Removal::Delete);
    CHECK_THROWS_AS(removeStamp(lib, bundled / "trees" / "pine.ans", Removal::Delete), LibraryError);
    CHECK_THROWS_AS(editStamp(lib, bundled / "trees" / "pine.ans", {.name = "X"}), LibraryError);
    CHECK(snapshot(bundled) == before);
#endif
}

namespace {

struct TrashHook {
    explicit TrashHook(std::function<bool(const fs::path&)> f) { testing::moveToTrash = std::move(f); }
    ~TrashHook() { testing::moveToTrash = nullptr; }
};

} // namespace

TEST_CASE("a trash that refuses removes nothing and never deletes instead") {
    const fs::path lib = scratch("coll-notrash") / "user";
    createCollection(lib, "Trees");
    const fs::path pine = addStamp(lib, "Trees", "Pine", {}, tree(), true);
    addStamp(lib, "Trees", "Oak", {}, tree(), true);
    const auto before = snapshot(lib);
    std::vector<fs::path> asked;
    TrashHook hook([&](const fs::path& p) {
        asked.push_back(p);
        return false;
    });

    CHECK_THROWS_AS(deleteCollection(lib, "Trees"), TrashUnavailable);
    CHECK_THAT(refusal([&] { deleteCollection(lib, "Trees"); }), Catch::Matchers::ContainsSubstring("nothing was removed"));
    CHECK_THROWS_AS(removeStamp(lib, pine), TrashUnavailable);
    CHECK(snapshot(lib) == before);
    // The whole folder in one call, not stamp by stamp.
    REQUIRE_FALSE(asked.empty());
    CHECK(asked.front() == fs::canonical(lib) / "trees");

    // Deleting outright is the caller's own choice.
    CHECK(removeStamp(lib, pine, Removal::Delete).stamps == 1);
    CHECK_FALSE(fs::exists(pine));
    const Removed r = deleteCollection(lib, "Trees", Removal::Delete);
    CHECK_FALSE(r.trashed);
    CHECK_FALSE(fs::exists(lib / "trees"));
}

// A stamp whose .ans is a link goes to the trash as the link: the file it
// points at, outside the library, stays where it is.
TEST_CASE("a linked stamp is handed to the trash as the link") {
    const fs::path root = fs::canonical(scratch("coll-linked-stamp-trash"));
    createCollection(root / "user", "Trees");
    addStamp(root / "user", "Trees", "Pine", {}, tree(), true);
    fs::create_directories(root / "outside");
    fs::rename(root / "user" / "trees" / "pine.ans", root / "outside" / "pine.ans");
    fs::create_symlink(fs::path("..") / ".." / "outside" / "pine.ans", root / "user" / "trees" / "pine.ans");
    const fs::path bin = root / "bin";
    fs::create_directories(bin);
    std::vector<fs::path> asked;
    TrashHook hook([&](const fs::path& p) {
        asked.push_back(p);
        fs::rename(p, bin / p.filename());
        return true;
    });
    try {
        removeStamp(root / "user", root / "user" / "trees" / "pine.ans");
    } catch (const LibraryError&) {
    }
    CHECK(fs::exists(root / "outside" / "pine.ans"));
    REQUIRE(asked.size() == 2);
    for (const fs::path& p : asked) {
        INFO(p);
        CHECK(p.parent_path() == root / "user" / "trees");
    }
}

// Fix round 2: a stamp's two files go one at a time, so a trash that takes
// one and refuses the other must still leave the stamp whole.
TEST_CASE("a trash that refuses half a stamp leaves the stamp whole") {
    const fs::path root = scratch("coll-halftrash");
    const fs::path lib = root / "user";
    const fs::path bin = root / "trash";
    fs::create_directories(bin);
    createCollection(lib, "Trees");
    const fs::path pine = addStamp(lib, "Trees", "Pine", {}, tree(), true);
    const fs::path side = lib / "trees" / "pine.json";
    REQUIRE(fs::exists(side));
    const auto before = snapshot(lib);
    // A trash that takes every file but those with the extension `refuse`.
    std::string refuse;
    TrashHook hook([&](const fs::path& p) {
        if (p.extension() == refuse)
            return false;
        fs::rename(p, bin / p.filename());
        return true;
    });

    SECTION("the sidecar refused") {
        refuse = ".json";
        const std::string why = refusal([&] { removeStamp(lib, pine); });
        CHECK_THROWS_AS(removeStamp(lib, pine), TrashUnavailable);
        CHECK_THAT(why, Catch::Matchers::ContainsSubstring("nothing was removed"));
        CHECK_THAT(why, Catch::Matchers::ContainsSubstring(side.string()));
        CHECK(snapshot(lib) == before);
        CHECK(fs::is_empty(bin));
    }
    SECTION("the art refused, after its sidecar went") {
        refuse = ".ans";
        const std::string why = refusal([&] { removeStamp(lib, pine); });
        CHECK_THROWS_AS(removeStamp(lib, pine), TrashUnavailable);
        CHECK_THAT(why, Catch::Matchers::ContainsSubstring("nothing was removed"));
        CHECK_THAT(why, Catch::Matchers::ContainsSubstring("put back"));
        CHECK(snapshot(lib) == before);
        CHECK(readStamp(pine).name == "Pine");
    }
    // Then a trash that takes both removes the stamp.
    refuse = ".none";
    const Removed r = removeStamp(lib, pine);
    CHECK(r.trashed);
    CHECK_FALSE(fs::exists(pine));
    CHECK_FALSE(fs::exists(side));
    CHECK(fs::exists(bin / "pine.ans"));
    CHECK(fs::exists(bin / "pine.json"));
}

TEST_CASE("a delete a permission would stop halfway removes nothing") {
#ifdef _WIN32
    SKIP("no POSIX file modes on Windows");
#else
    if (::geteuid() == 0)
        SKIP("root writes every folder");
    const fs::path lib = scratch("coll-half") / "user";
    createCollection(lib, "Half");
    for (const char* n : {"H1", "H2", "H3"})
        addStamp(lib, "Half", n, {}, tree(), true);
    writeStamp(lib / "half" / "sub" / "s.ans", encodeStamp("S", "Half", {}, tree(), true));
    fs::permissions(lib / "half" / "sub", fs::perms::owner_read | fs::perms::owner_exec);
    struct Unlock {
        fs::path p;
        ~Unlock() { fs::permissions(p, fs::perms::owner_all); }
    } unlock{lib / "half" / "sub"};
    const auto before = snapshot(lib);
    CHECK_THAT(refusal([&] { deleteCollection(lib, "Half", Removal::Delete); }),
               Catch::Matchers::ContainsSubstring("nothing was removed"));
    CHECK(snapshot(lib) == before);

    // The library itself read-only: the folder can't be taken out of it, so
    // nothing inside it is deleted either.
    fs::permissions(lib / "half" / "sub", fs::perms::owner_all);
    fs::permissions(lib, fs::perms::owner_read | fs::perms::owner_exec);
    struct Unlock2 {
        fs::path p;
        ~Unlock2() { fs::permissions(p, fs::perms::owner_all); }
    } unlock2{lib};
    const auto before2 = snapshot(lib);
    CHECK_THROWS_AS(deleteCollection(lib, "Half", Removal::Delete), LibraryError);
    CHECK(snapshot(lib) == before2);
#endif
}

TEST_CASE("a second path to the bundled library or a folder in it is refused, by file identity") {
    // sameFolderHook stands in for a bind mount, which needs a mount
    // namespace (cli_library_bind does it for real where it can)
    const fs::path root = scratch("coll-bundled-identity");
    const fs::path bundled = root / "top" / "bundled";
    writeStamp(bundled / "trees" / "pine.ans", encodeStamp("Pine", "trees", {}, tree(), true));
    put(root / "in" / "moon.ans", "\x1b[31mAB\r\n");
    EnvGuard env("BLOCKWRIGHT_BUNDLED_LIBRARY", bundled.string());
    const auto canon = [](const fs::path& p) { return fs::weakly_canonical(p); };
    // alias = bundled, alias-trees = bundled/trees, alias-top = top, and
    // a user library whose collection user/trees = bundled/trees
    const std::vector<std::pair<fs::path, fs::path>> mounts = {
        {canon(root / "alias"), canon(bundled)},
        {canon(root / "alias-trees"), canon(bundled / "trees")},
        {canon(root / "alias-top"), canon(root / "top")},
        {canon(root / "user" / "trees"), canon(bundled / "trees")},
        // a folder below a collection of another user library
        {canon(root / "user2" / "wood" / "nested"), canon(bundled / "trees")},
        {canon(root / "user2" / "oak" / "up"), canon(root / "top")},
    };
    for (const auto& [from, to] : mounts)
        fs::create_directories(from);
    writeStamp(root / "user" / "trees" / "pine.ans", encodeStamp("Pine", "trees", {}, tree(), true));
    writeStamp(root / "user" / "rocks" / "pebble.ans", encodeStamp("Pebble", "rocks", {}, tree(), true));
    writeStamp(root / "user2" / "wood" / "elm.ans", encodeStamp("Elm", "wood", {}, tree(), true));
    writeStamp(root / "user2" / "oak" / "ash.ans", encodeStamp("Ash", "oak", {}, tree(), true));
    const auto beforeBundled = snapshot(bundled);
    const auto beforeUser = snapshot(root / "user");
    const auto beforeUser2 = snapshot(root / "user2");
    struct Unhook {
        ~Unhook() { library::sameFolderHook() = {}; }
    } unhook;
    library::sameFolderHook() = [&](const fs::path& a, const fs::path& b) {
        const fs::path ca = canon(a), cb = canon(b);
        return std::any_of(mounts.begin(), mounts.end(), [&](const auto& m) {
            return (m.first == ca && m.second == cb) || (m.first == cb && m.second == ca);
        });
    };
    const auto says = [](const std::string& how) {
        return Catch::Matchers::ContainsSubstring(how + " the bundled library");
    };
    CHECK_THAT(refusal([&] { createCollection(root / "alias", "New"); }), says("alias is"));
    CHECK_THAT(refusal([&] { createCollection(root / "alias-trees", "New"); }), says("alias-trees is inside"));
    CHECK_THAT(refusal([&] { createCollection(root / "alias-trees" / "deeper", "New"); }), says("is inside"));
    CHECK_THAT(refusal([&] { createCollection(root / "alias-top", "New"); }), says("alias-top holds"));
    // the user library itself is no second path, but its collection is
    const fs::path user = root / "user";
    const auto inside = says("trees is inside");
    CHECK_THAT(refusal([&] { addStamp(user, "trees", "Oak", {}, tree(), true); }), inside);
    CHECK_THAT(refusal([&] { addStampFile(user, "trees", root / "in" / "moon.ans"); }), inside);
    CHECK_THAT(refusal([&] { editStamp(user, user / "trees" / "pine.ans", {.name = "X"}); }), inside);
    CHECK_THAT(refusal([&] { removeStamp(user, user / "trees" / "pine.ans", Removal::Delete); }), inside);
    CHECK_THAT(refusal([&] { renameCollection(user, "trees", "Woods"); }), inside);
    CHECK_THAT(refusal([&] { deleteCollection(user, "trees", Removal::Delete); }), inside);
    // an edit that would move a stamp into it
    CHECK_THAT(refusal([&] { editStamp(user, user / "rocks" / "pebble.ans", {.category = "trees"}); }), inside);
    // a bind mount below a collection folder: rename and delete act on
    // everything under it, so each folder there is checked too
    const fs::path user2 = root / "user2";
    const auto below = Catch::Matchers::ContainsSubstring("nested is inside the bundled library");
    CHECK_THAT(refusal([&] { renameCollection(user2, "wood", "Woods"); }), below);
    CHECK_THAT(refusal([&] { deleteCollection(user2, "wood", Removal::Delete); }), below);
    CHECK_THAT(refusal([&] { deleteCollection(user2, "wood", Removal::Trash); }), below);
    // one bound to a folder that holds the bundled library
    const auto holds = Catch::Matchers::ContainsSubstring("up is inside the bundled library");
    CHECK_THAT(refusal([&] { renameCollection(user2, "oak", "Oaks"); }), holds);
    CHECK_THAT(refusal([&] { deleteCollection(user2, "oak", Removal::Delete); }), holds);
    CHECK(snapshot(user2) == beforeUser2);
    CHECK(snapshot(bundled) == beforeBundled);
    CHECK(snapshot(user) == beforeUser);
    // the other collection is the user's own
    CHECK(addStampFile(user, "rocks", root / "in" / "moon.ans").name == "moon");
}

TEST_CASE("a title is checked across the collection, a stamp renamed in place included") {
    const fs::path root = scratch("coll-title");
    const fs::path lib = root / "user";
    createCollection(lib, "Trees");
    const fs::path pine = addStamp(lib, "Trees", "Pine", {}, tree(), true);
    CHECK(editStamp(lib, pine, {.name = "Birch"}) == pine);  // kept as pine.ans
    const fs::path oak = addStamp(lib, "Trees", "Oak", {}, tree(), true);
    writeStamp(lib / "trees" / "sub" / "elm.ans", encodeStamp("Elm", "Trees", {}, tree(), true));
    const auto before = snapshot(lib);

    CHECK_THAT(refusal([&] { addStamp(lib, "Trees", "Birch", {}, tree(), true); }),
               Catch::Matchers::ContainsSubstring("already holds a stamp named \"Birch\" (" + pine.string() + ")"));
    put(root / "in" / "Birch.ans", "\x1b[31mAB\r\n");
    CHECK_THAT(refusal([&] { addStampFile(lib, "Trees", root / "in" / "Birch.ans"); }),
               Catch::Matchers::ContainsSubstring("already holds a stamp named \"Birch\""));
    CHECK_THAT(refusal([&] { editStamp(lib, oak, {.name = "Birch"}); }),
               Catch::Matchers::ContainsSubstring("already holds a stamp named \"Birch\""));
    // In a subfolder of the collection too.
    CHECK_THAT(refusal([&] { editStamp(lib, oak, {.name = "Elm"}); }),
               Catch::Matchers::ContainsSubstring("already holds a stamp named \"Elm\""));
    CHECK(snapshot(lib) == before);

    // A tags-only edit makes no new clash.
    CHECK(editStamp(lib, pine, {.tags = std::vector<std::string>{"white"}}) == pine);
    // Replacing writes over the stamp that has the title, wherever it is.
    CHECK(addStamp(lib, "Trees", "Birch", {"new"}, tree(), true, std::nullopt, true) == pine);
    CHECK(readStamp(pine).meta.tags == std::vector<std::string>{"new"});
    CHECK_FALSE(fs::exists(lib / "trees" / "birch.ans"));
}

TEST_CASE("a name two folders go by is refused, naming both") {
    const fs::path lib = scratch("coll-dupe");
    createCollection(lib, "Trees");
    addStamp(lib, "Trees", "Pine", {}, tree(), true);
    // A folder made by hand whose stamps share the name.
    writeStamp(lib / "zz" / "oak.ans", encodeStamp("Oak", "Trees", {}, tree(), true));
    CHECK(names(collections(lib)) == std::vector<std::string>{"Trees", "Trees"});
    const auto before = snapshot(lib);
    const std::string why = refusal([&] { findCollection(lib, "Trees"); });
    CHECK_THAT(why, Catch::Matchers::StartsWith("more than one folder goes by the collection name \"Trees\""));
    CHECK_THAT(why, Catch::Matchers::ContainsSubstring((lib / "trees").string()));
    CHECK_THAT(why, Catch::Matchers::ContainsSubstring((lib / "zz").string()));
    CHECK_THAT(refusal([&] { deleteCollection(lib, "Trees", Removal::Delete); }),
               Catch::Matchers::StartsWith("more than one folder"));
    CHECK_THAT(refusal([&] { renameCollection(lib, "Trees", "Woods"); }), Catch::Matchers::StartsWith("more than one folder"));
    CHECK_THAT(refusal([&] { addStamp(lib, "Trees", "Fir", {}, tree(), true); }),
               Catch::Matchers::StartsWith("more than one folder"));
    CHECK(snapshot(lib) == before);
    // Giving one a name of its own settles it.
    put(lib / "zz" / kCollectionMarker, "Oaks\n");
    CHECK(findCollection(lib, "Trees")->dir == lib / "trees");
}
