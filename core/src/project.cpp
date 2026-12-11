#include "blockwright/project.h"
#include "style_json.h"

#include "blockwright/composite.h"
#include "blockwright/cp437.h"
#include "blockwright/links.h"
#include "blockwright/style_draw.h"
#include "blockwright/text.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>

#include <zip.h>
#include <zstd.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>

#if defined(__unix__) || defined(__APPLE__)
#define BW_PROJECT_POSIX 1
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#define BW_PROJECT_POSIX 0
#endif
#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace bw::project {
namespace {

constexpr char kMagic[] = "BWCL";
constexpr std::uint16_t kCellsVersion = 1;
constexpr std::uint16_t kWideCellsVersion = 2;  // pairs and clusters (PLAN §16)
constexpr std::size_t kHeaderSize = 16;
constexpr std::size_t kCellSize = 14;
constexpr std::uint32_t kMaxSide = 65535;
constexpr int kZstdLevel = 3;
constexpr std::uint8_t kFlagTransparent = 0x01;
constexpr std::uint8_t kFlagContinuation = 0x02;  // version 2
constexpr std::uint8_t kFlagCluster = 0x04;       // version 2
// What a zip entry's time says: 1980-01-01 00:00, the first DOS date.
constexpr std::uint16_t kDosTime = 0, kDosDate = (1 << 5) | 1;
constexpr int kMaxRoundDigits = 9;  // r999999999.ans: an int either way
constexpr std::uint8_t kReservedFlags = 0xE0;  // SAUCE TFlags bits 5-7
constexpr std::size_t kMaxNameBytes = 255;     // a name on most disks (NAME_MAX)
constexpr std::size_t kMaxPathBytes = 1024;    // a path in a project, leaving room for where it goes
constexpr std::size_t kTmpNameBytes = 64;      // writeTemporary's temporary name, at most
#if BW_PROJECT_POSIX
// The longest path, in bytes with its terminator, a directory save writes on
// a POSIX system: PATH_MAX, or Linux's 4096 on a system that sets none (GNU
// Hurd), past which common tools and file managers fail anyway.
#ifdef PATH_MAX
constexpr std::size_t kMaxSystemPath = PATH_MAX;
#else
constexpr std::size_t kMaxSystemPath = 4096;
#endif
#endif

[[noreturn]] void fail(const std::string& what) { throw ProjectError(what); }

void put16(std::string& out, std::uint16_t v) {
    out += char(v & 0xff);
    out += char(v >> 8);
}
void put32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out += char((v >> (8 * i)) & 0xff);
}
std::uint16_t get16(const unsigned char* p) { return std::uint16_t(p[0] | (p[1] << 8)); }
std::uint32_t get32(const unsigned char* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

void putColour(std::string& out, const Color& c) {
    if (c.isIndexed()) {
        out += char(0);
        out += char(c.index & 15);
        out += char(0);
        out += char(0);
    } else {
        out += char(1);
        out += char(c.rgb.r);
        out += char(c.rgb.g);
        out += char(c.rgb.b);
    }
}

Color getColour(const unsigned char* p, std::size_t at) {
    if (p[0] == 0) {
        if (p[1] > 15 || p[2] || p[3])
            fail("layer cells: cell " + std::to_string(at) + " has a palette colour past index 15");
        return Color::indexed(p[1]);
    }
    if (p[0] == 1)
        return Color::fromRgb({p[1], p[2], p[3]});
    fail("layer cells: cell " + std::to_string(at) + " has an unknown colour kind " + std::to_string(p[0]));
}

// A .cells file's format version, from its header; 0 for one that isn't.
// Whether a cell of `cells` has bold, italic or underline (5.0).
bool hasFormatting(const Canvas& cells) {
    for (int y = 0; y < cells.height(); ++y)
        for (int x = 0; x < cells.width(); ++x)
            if (cells.at(x, y).attrs & attr::Formatting)
                return true;
    return false;
}

std::uint16_t cellsVersion(std::string_view data) {
    if (data.size() < kHeaderSize || data.substr(0, 4) != std::string_view(kMagic, 4))
        return 0;
    return get16(reinterpret_cast<const unsigned char*>(data.data()) + 4);
}

// ---- paths ----

std::vector<std::string_view> parts(std::string_view path) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = path.find('/', start);
        out.push_back(path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start));
        if (slash == std::string_view::npos)
            return out;
        start = slash + 1;
    }
}

bool hiddenPart(std::string_view part) { return !part.empty() && part[0] == '.' && part != "." && part != ".."; }

// A path a reader skips: one with a hidden part (.git/, .DS_Store) and no
// "." or ".." that would make it something else.
bool hiddenPath(std::string_view path) {
    bool hidden = false;
    for (std::string_view p : parts(path)) {
        if (p == "." || p == "..")
            return false;
        hidden = hidden || hiddenPart(p);
    }
    return hidden;
}

// A canonical number: digits, no leading zero, not 0, at most `digits` long.
std::optional<std::uint64_t> canonicalNumber(std::string_view s, std::size_t digits) {
    if (s.empty() || s.size() > digits || s[0] == '0')
        return std::nullopt;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9')
            return std::nullopt;
        v = v * 10 + std::uint64_t(c - '0');
    }
    return v;
}

// layers/<id>.json and .cells: the id, and whether it is the .cells file.
std::optional<std::pair<LayerId, bool>> layerFile(std::string_view path) {
    if (!path.starts_with("layers/"))
        return std::nullopt;
    std::string_view name = path.substr(7);
    bool cells;
    if (name.ends_with(".json")) {
        cells = false;
        name.remove_suffix(5);
    } else if (name.ends_with(".cells")) {
        cells = true;
        name.remove_suffix(6);
    } else {
        return std::nullopt;
    }
    const auto id = canonicalNumber(name, 10);
    if (!id || *id > UINT32_MAX)
        return std::nullopt;
    return std::pair{LayerId(*id), cells};
}

// snapshots/r<N>.ans: the round.
std::optional<int> snapshotFile(std::string_view path) {
    if (!path.starts_with("snapshots/r") || !path.ends_with(".ans"))
        return std::nullopt;
    const auto n = canonicalNumber(path.substr(11, path.size() - 15), kMaxRoundDigits);
    if (!n)
        return std::nullopt;
    return int(*n);
}

// fonts/<sha256>.tdf: the hash.
std::optional<std::string_view> fontFile(std::string_view path) {
    if (!path.starts_with("fonts/") || !path.ends_with(".tdf"))
        return std::nullopt;
    const std::string_view sha = path.substr(6, path.size() - 10);
    if (!isSha256Hex(sha))
        return std::nullopt;
    return sha;
}

bool ownedPath(std::string_view path) {
    return path == "manifest.json" || path == "notes.md" || layerFile(path) || snapshotFile(path) || fontFile(path);
}

std::string layerPath(LayerId id, bool cells) { return "layers/" + std::to_string(id) + (cells ? ".cells" : ".json"); }
std::string snapshotPath(int round) { return "snapshots/r" + std::to_string(round) + ".ans"; }
std::string fontPath(std::string_view sha) { return "fonts/" + std::string(sha) + ".tdf"; }

// A path as a case-insensitive, normalisation-insensitive disk may take it:
// Unicode's canonical caseless form, NFD(fold(NFD(path))), with full case
// folding ("ß" and "ẞ" are "ss", "ﬁ" is "fi", as Linux casefold takes them).
// Qt's toCaseFolded is simple folding, so the path is upper-cased in full
// between two simple folds: the first takes "ẞ", already upper-case, to "ß"
// so that it upper-cases to "SS". The upper-casing also makes "ı" one with
// "I", which over-refuses harmlessly.
QString foldedPath(std::string_view path) {
    return QString::fromUtf8(path.data(), qsizetype(path.size()))
        .normalized(QString::NormalizationForm_D)
        .toCaseFolded()
        .toUpper()
        .toCaseFolded()
        .normalized(QString::NormalizationForm_D);
}

// Refuses two paths samePath takes for one: each file and each directory on
// the way to one has a single spelling, and no path is both.
template <typename Paths>
void checkPaths(const Paths& paths) {
    std::map<QString, std::pair<std::string_view, bool>> seen;  // folded: as spelled, a file
    for (const auto& entry : paths) {
        const std::string_view path = entry.first;
        for (std::size_t end = 0;; ++end) {
            end = path.find('/', end);
            const bool file = end == std::string_view::npos;
            const std::string_view at = path.substr(0, end);
            const auto [it, fresh] = seen.try_emplace(foldedPath(at), at, file);
            if (!fresh && it->second.first != at)
                fail("\"" + std::string(it->second.first) + "\" and \"" + std::string(at) +
                     "\" are one path on some disks");
            if (!fresh && (file || it->second.second))
                fail("\"" + std::string(at) + "\" is a file and a directory");
            if (file)
                break;
        }
    }
}

// ---- JSON ----

void checkJsonSize(const std::string& name, std::size_t size) {
    if (size > kMaxJsonBytes)
        fail(name + " is over " + std::to_string(kMaxJsonBytes >> 10) + " KiB");
}

QString qstr(std::string_view s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
std::string utf8(const QString& s) { return s.toStdString(); }

std::string toJson(const QJsonObject& o) {
    const QByteArray b = QJsonDocument(o).toJson(QJsonDocument::Indented);
    return std::string(b.constData(), std::size_t(b.size()));
}

} // namespace

// style_json.h
std::optional<QString> repeatedKey(std::string_view json) {
    std::vector<std::optional<std::set<QString>>> open;  // nullopt: an array
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '{') {
            open.emplace_back(std::set<QString>{});
        } else if (c == '[') {
            open.emplace_back(std::nullopt);
        } else if ((c == '}' || c == ']') && !open.empty()) {
            open.pop_back();
        } else if (c == '"') {
            const std::size_t start = i;
            for (++i; i < json.size() && json[i] != '"'; ++i)
                if (json[i] == '\\')
                    ++i;
            if (open.empty() || !open.back())
                continue;
            std::size_t j = i + 1;
            while (j < json.size() && (json[j] == ' ' || json[j] == '\t' || json[j] == '\n' || json[j] == '\r'))
                ++j;
            if (j < json.size() && json[j] == ':') {
                const std::string raw = "[" + std::string(json.substr(start, i - start + 1)) + "]";
                const QString key = QJsonDocument::fromJson(QByteArray::fromStdString(raw)).array().at(0).toString();
                if (!open.back()->insert(key).second)
                    return key;
            }
        }
    }
    return std::nullopt;
}

namespace {

// A JSON entry as an object; one over kMaxJsonBytes is refused before it is
// parsed (Qt's parse takes about ten times the text).
QJsonObject parseObject(const std::string& text, const std::string& what) {
    checkJsonSize(what, text.size());
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(text.data(), qsizetype(text.size())), &err);
    if (err.error != QJsonParseError::NoError)
        fail(what + " is not JSON: " + utf8(err.errorString()) + " at offset " + std::to_string(err.offset));
    if (!doc.isObject())
        fail(what + " is not a JSON object");
    if (const auto key = repeatedKey(text))
        fail(what + " has the key \"" + utf8(*key) + "\" more than once");
    return doc.object();
}

// Reads the keys a format version holds, each of one type; a key it
// doesn't know is a newer minor version's and is skipped.
class Reader {
public:
    Reader(const QJsonObject& o, std::string what) : o_(o), what_(std::move(what)) {}

    QJsonValue value(const char* key) const {
        const QJsonValue v = o_.value(QLatin1String(key));
        if (v.isUndefined())
            fail(what_ + " has no \"" + key + "\"");
        return v;
    }
    std::string string(const char* key) const {
        const QJsonValue v = value(key);
        if (!v.isString())
            fail(what_ + ": \"" + key + "\" is not a string");
        return utf8(v.toString());
    }
    bool boolean(const char* key) const {
        const QJsonValue v = value(key);
        if (!v.isBool())
            fail(what_ + ": \"" + key + "\" is not true or false");
        return v.toBool();
    }
    std::int64_t integer(const char* key, std::int64_t lo, std::int64_t hi) const {
        return integerOf(value(key), key, lo, hi);
    }
    std::int64_t integerOf(const QJsonValue& v, const std::string& key, std::int64_t lo, std::int64_t hi) const {
        const double d = v.toDouble(std::nan(""));
        if (!v.isDouble() || !std::isfinite(d) || d != std::floor(d) || d < double(lo) || d > double(hi))
            fail(what_ + ": \"" + key + "\" is not a whole number from " + std::to_string(lo) + " to " +
                 std::to_string(hi));
        return std::int64_t(d);
    }
    QJsonArray array(const char* key) const {
        const QJsonValue v = value(key);
        if (!v.isArray())
            fail(what_ + ": \"" + key + "\" is not a list");
        return v.toArray();
    }
    QJsonObject object(const char* key) const {
        const QJsonValue v = value(key);
        if (!v.isObject())
            fail(what_ + ": \"" + key + "\" is not an object");
        return v.toObject();
    }
    bool has(const char* key) const { return o_.contains(QLatin1String(key)); }
    const std::string& what() const { return what_; }

private:
    QJsonObject o_;
    std::string what_;
};

// ---- SAUCE in the manifest ----

// A SAUCE text field: CP437 bytes in the record, UTF-8 in the manifest.
QJsonValue sauceText(const std::string& cp437) { return qstr(cp437ToUtf8(cp437)); }

void checkSauceText(const std::string& cp437, const std::string& what, std::size_t maxLen) {
    if (cp437.size() > maxLen)
        fail("manifest: SAUCE " + what + " is over " + std::to_string(maxLen) + " characters");
}

void checkSauceComments(std::size_t lines) {
    if (lines > Sauce::kMaxComments)
        fail("manifest: SAUCE has over " + std::to_string(Sauce::kMaxComments) + " comment lines");
}

std::string sauceBytes(const QJsonValue& v, const std::string& what, std::size_t maxLen) {
    if (!v.isString())
        fail("manifest: SAUCE " + what + " is not a string");
    std::string out;
    for (char32_t cp : v.toString().toStdU32String()) {
        const auto b = unicodeToCp437(cp);
        if (!b)
            fail("manifest: SAUCE " + what + " has a character with no CP437 byte (U+" + [&] {
                char hex[16];
                std::snprintf(hex, sizeof hex, "%04X", unsigned(cp));
                return std::string(hex);
            }() + ")");
        out += char(*b);
    }
    checkSauceText(out, what, maxLen);
    return out;
}

// What sauceFromJson refuses of a record's text, refused before a writer
// writes it.
void checkSauce(const Sauce& s) {
    checkSauceText(s.title, "title", Sauce::kTitleLen);
    checkSauceText(s.author, "author", Sauce::kAuthorLen);
    checkSauceText(s.group, "group", Sauce::kGroupLen);
    checkSauceText(s.date, "date", 8);
    checkSauceText(s.font, "font", Sauce::kFontLen);
    checkSauceComments(s.comments.size());
    for (const std::string& c : s.comments)
        checkSauceText(c, "comment", Sauce::kCommentLen);
}

QJsonObject sauceJson(const Sauce& s) {
    QJsonArray comments;
    for (const std::string& c : s.comments)
        comments.append(sauceText(c));
    QJsonValue spacing = QJsonValue::Null;
    if (s.letterSpacing() == 1)
        spacing = 8;
    else if (s.letterSpacing() == 2)
        spacing = 9;
    else if (s.letterSpacing() == 3)
        spacing = "reserved";
    const int a = s.aspectRatio();
    const char* aspect = a == 1 ? "legacy" : a == 2 ? "square" : a == 3 ? "reserved" : "none";
    return QJsonObject{
        {"title", sauceText(s.title)},   {"author", sauceText(s.author)}, {"group", sauceText(s.group)},
        {"date", sauceText(s.date)},     {"font", sauceText(s.font)},     {"comments", comments},
        {"letterSpacing", spacing},      {"aspectRatio", QLatin1String(aspect)},
        {"tinfo3", s.tinfo3},            {"tinfo4", s.tinfo4},           {"reservedFlags", s.flags & kReservedFlags},
    };
}

Sauce sauceFromJson(const Reader& r) {
    Sauce s;
    s.title = sauceBytes(r.value("title"), "title", Sauce::kTitleLen);
    s.author = sauceBytes(r.value("author"), "author", Sauce::kAuthorLen);
    s.group = sauceBytes(r.value("group"), "group", Sauce::kGroupLen);
    s.date = sauceBytes(r.value("date"), "date", 8);
    s.font = sauceBytes(r.value("font"), "font", Sauce::kFontLen);
    const QJsonArray comments = r.array("comments");
    checkSauceComments(std::size_t(comments.size()));
    for (const QJsonValue& c : comments)
        s.comments.push_back(sauceBytes(c, "comment", Sauce::kCommentLen));
    const QJsonValue spacing = r.value("letterSpacing");
    if (spacing == QJsonValue("reserved")) {
        s.setLetterSpacing(3);
    } else if (!spacing.isNull()) {
        const auto px = r.integerOf(spacing, "letterSpacing", 8, 9);
        s.setLetterSpacing(px == 8 ? 1 : 2);
    }
    const std::string aspect = r.string("aspectRatio");
    if (aspect == "legacy")
        s.setAspectRatio(1);
    else if (aspect == "square")
        s.setAspectRatio(2);
    else if (aspect == "reserved")
        s.setAspectRatio(3);
    else if (aspect != "none")
        fail("manifest: SAUCE aspectRatio is not none, legacy, square or reserved");
    s.tinfo3 = std::uint16_t(r.integer("tinfo3", 0, 65535));
    s.tinfo4 = std::uint16_t(r.integer("tinfo4", 0, 65535));
    const auto reserved = r.integer("reservedFlags", 0, 255);
    if (reserved & ~kReservedFlags)
        fail("manifest: SAUCE reservedFlags holds more than TFlags bits 5 to 7");
    s.flags = std::uint8_t(s.flags | reserved);
    return s;
}

// The fields a project keeps of a SAUCE record, every one an .ans save
// keeps (writeAnsi), the rest as flatten writes them: ANSi, the canvas size,
// the project's iCE, FileSize 0 (writeAnsi sets it).
Sauce normalSauce(const Sauce& from, int width, int height, bool ice) {
    Sauce s = from;
    s.fileSize = 0;
    s.dataType = 1;
    s.fileType = 1;
    s.tinfo1 = std::uint16_t(width);
    s.tinfo2 = std::uint16_t(height);
    s.setIce(ice);
    return s;
}

// ---- layers ----

// A live text layer's source (text.h): the text, the Text tool's settings
// and the face, named by its kind and the fields that kind has. A source in
// a pixel face is the layer's "source"; one in a TheDraw font (1.2) is its
// "tdfSource", the same shape, so a 1.1 reader, which refuses a face kind
// it doesn't know, drops the key instead and shows the saved cells.
// Whole-cell big text uses bigSource (1.4) for the same fallback, and Big
// rainbow bigRainbowSource (1.6), since a 1.4 reader refuses a big style it
// doesn't know under bigSource.
const char* sourceKey(const TextSource& t) {
    if (t.bigStyle == BigTextStyle::Rainbow)
        return "bigRainbowSource";
    if (t.bigStyle != BigTextStyle::None)
        return "bigSource";
    return t.face.kind == FaceRef::Kind::Tdf ? "tdfSource" : "source";
}

QJsonObject textSourceJson(const TextSource& t) {
    QJsonObject face{{"kind", qstr(faceKindName(t.face.kind))}};
    switch (t.face.kind) {
    case FaceRef::Kind::Pixel: face["name"] = qstr(t.face.name); break;
    case FaceRef::Kind::Tdf:
        face["file"] = qstr(t.face.file);
        face["index"] = t.face.index;
        face["name"] = qstr(t.face.name);
        break;
    }
    QJsonObject out{
        {"text", QString::fromStdU32String(t.text)},
        {"face", face},
        {"case", qstr(textCaseName(t.textCase))},
        {"letterSpacing", t.letterSpacing},
        {"lineSpacing", t.lineSpacing},
        {"align", qstr(textAlignName(t.align))},
        {"wrapWidth", t.wrapWidth},
        {"colour", int(t.colour)},
    };
    if (t.bigStyle != BigTextStyle::None || !t.bigColours.empty()) {
        out["bigStyle"] = qstr(bigTextStyleName(t.bigStyle));
        QJsonArray colours;
        for (const auto c : t.bigColours)
            colours.append(int(c));
        out["bigColours"] = colours;
    }
    return out;
}

TextSource textSourceFromJson(const QJsonObject& o, const std::string& what, const char* key,
                              const FontStore& fonts) {
    const Reader r(o, what + " " + key);
    TextSource t;
    const QJsonValue text = r.value("text");
    if (!text.isString())
        fail(r.what() + ": \"text\" is not a string");
    t.text = text.toString().toStdU32String();
    const Reader f(r.object("face"), r.what() + " face");
    const auto kind = faceKindFromName(f.string("kind"));
    if (!kind)
        fail(f.what() + ": unknown face kind \"" + f.string("kind") + "\"");
    t.face.kind = *kind;
    if (r.has("bigStyle")) {
        const auto style = bigTextStyleFromName(r.string("bigStyle"));
        if (!style)
            fail(r.what() + ": unknown big text style");
        t.bigStyle = *style;
        const auto colours = r.array("bigColours");
        if (colours.size() > int(TextSource::kMaxBigColours))
            fail(r.what() + ": too many big text colours");
        for (const auto c : colours)
            t.bigColours.push_back(std::uint8_t(r.integerOf(c, "bigColours", 0, 15)));
    } else if (r.has("bigColours"))
        fail(r.what() + ": bigColours without bigStyle");
    if (std::string_view(sourceKey(t)) != key)
        fail(f.what() + ": a " + f.string("kind") + " face under \"" + key + "\"");
    switch (*kind) {
    case FaceRef::Kind::Pixel: t.face.name = f.string("name"); break;
    case FaceRef::Kind::Tdf:
        t.face.file = f.string("file");
        if (!isSha256Hex(t.face.file))
            fail(f.what() + ": \"file\" is not a sha256 in lowercase hex");
        t.face.index = int(f.integer("index", 0, kMaxTdfFonts - 1));
        t.face.name = f.string("name");
        if (!fonts.file(t.face.file))
            fail(f.what() + ": no " + fontPath(t.face.file) + " in the project");
        break;
    }
    const auto textCase = textCaseFromName(r.string("case"));
    if (!textCase)
        fail(r.what() + ": unknown case \"" + r.string("case") + "\"");
    t.textCase = *textCase;
    t.letterSpacing = int(r.integer("letterSpacing", 0, TextSource::kMaxSpacing));
    t.lineSpacing = int(r.integer("lineSpacing", 0, TextSource::kMaxSpacing));
    const auto align = textAlignFromName(r.string("align"));
    if (!align)
        fail(r.what() + ": unknown alignment \"" + r.string("align") + "\"");
    t.align = *align;
    t.wrapWidth = int(r.integer("wrapWidth", 0, TextSource::kMaxWrapWidth));
    t.colour = std::uint8_t(r.integer("colour", 0, 15));
    if (const auto problem = textSourceProblem(t, {&fonts, nullptr}))
        fail(r.what() + ": " + *problem);
    return t;
}

// A name `from` knows, or a failure naming the key.
template <typename F>
auto named(const Reader& r, const char* key, F from) {
    const std::string name = r.string(key);
    const auto v = from(name);
    if (!v)
        fail(r.what() + ": unknown " + key + " \"" + name + "\"");
    return *v;
}

} // namespace

// A layer's text style (text_style.h): its effects in the stack's order,
// each its kind, its switch and its settings.
QJsonObject textStyleJson(const TextStyle& style) {
    QJsonArray effects;
    for (const Effect& e : style.effects) {
        QJsonObject o{{"kind", qstr(effectKindName(e.kind()))}, {"enabled", e.enabled}};
        std::visit(
            [&](const auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, PlateEffect>) {
                    o["colour"] = int(s.colour);
                    o["padding"] = s.padding;
                } else if constexpr (std::is_same_v<T, GlowEffect>) {
                    o["ramp"] = qstr(s.ramp);
                    o["width"] = s.width;
                    o["brightness"] = s.brightness;
                } else if constexpr (std::is_same_v<T, ShadowEffect>) {
                    o["form"] = qstr(shadowFormName(s.form));
                    o["direction"] = qstr(compassPointName(s.direction));
                    o["distance"] = s.distance;
                    o["colour"] = int(s.colour);
                } else if constexpr (std::is_same_v<T, OutlineEffect>) {
                    o["form"] = qstr(outlineFormName(s.form));
                    o["colour"] = int(s.colour);
                } else if constexpr (std::is_same_v<T, FillEffect>) {
                    o["mode"] = qstr(fillModeName(s.mode));
                    o["colour"] = int(s.colour);
                    o["ramp"] = qstr(s.ramp);
                } else {  // ShadeEffect, BevelEffect
                    o["ramp"] = qstr(s.ramp);
                    o["light"] = qstr(compassPointName(s.light));
                }
            },
            e.settings);
        effects.append(o);
    }
    return QJsonObject{{"effects", effects}};
}

TextStyle textStyleFromJson(const QJsonObject& o, const std::string& what) {
    const Reader r(o, what + " style");
    const QJsonArray effects = r.array("effects");
    if (std::size_t(effects.size()) > TextStyle::kMaxEffects)
        fail(r.what() + " has over " + std::to_string(TextStyle::kMaxEffects) + " effects");
    TextStyle style;
    for (qsizetype i = 0; i < effects.size(); ++i) {
        const std::string ewhat = r.what() + " effect " + std::to_string(i + 1);
        if (!effects[i].isObject())
            fail(ewhat + " is not an object");
        const Reader e(effects[i].toObject(), ewhat);
        Effect effect;
        effect.enabled = e.boolean("enabled");
        const auto colour = [&] { return std::uint8_t(e.integer("colour", 0, 15)); };
        switch (named(e, "kind", effectKindFromName)) {
        case EffectKind::Plate:
            effect.settings = PlateEffect{colour(), int(e.integer("padding", 0, TextStyle::kMaxPadding))};
            break;
        case EffectKind::Glow: {
            // before 1.8 / 2.4 the ring next to the letters was rung `width`
            const int width = int(e.integer("width", 1, TextStyle::kMaxGlow));
            effect.settings = GlowEffect{e.string("ramp"), width,
                                         e.has("brightness") ? int(e.integer("brightness", 1, TextStyle::kMaxGlow))
                                                             : width};
            break;
        }
        case EffectKind::Shadow:
            effect.settings = ShadowEffect{named(e, "form", shadowFormFromName),
                                           named(e, "direction", compassPointFromName),
                                           int(e.integer("distance", 1, TextStyle::kMaxDistance)), colour()};
            break;
        case EffectKind::Outline:
            effect.settings = OutlineEffect{named(e, "form", outlineFormFromName), colour()};
            break;
        case EffectKind::Fill:
            effect.settings = FillEffect{named(e, "mode", fillModeFromName), colour(), e.string("ramp")};
            break;
        case EffectKind::Shade:
            effect.settings = ShadeEffect{e.string("ramp"), named(e, "light", compassPointFromName)};
            break;
        case EffectKind::Bevel:
            effect.settings = BevelEffect{e.string("ramp"), named(e, "light", compassPointFromName)};
            break;
        }
        style.effects.push_back(std::move(effect));
    }
    if (const auto problem = textStyleProblem(style))
        fail(r.what() + ": " + *problem);
    return style;
}

namespace {

// refs/<sha256>.<png|jpg>: a reference layer's picture, named by the sha256
// of its bytes (#178).
std::string referencePath(const ReferenceImage& r) {
    return "refs/" + sha256Hex(*r.bytes) + "." + std::string(referenceImageType(*r.bytes).value_or("png"));
}

QJsonObject referenceJson(const ReferenceImage& r) {
    return QJsonObject{
        {"image", qstr(referencePath(r))},
        {"x", r.x},
        {"y", r.y},
        {"width", r.width},
        {"height", r.height},
        {"opacity", r.opacity},
    };
}

// What a reader refuses in a reference: a writer refuses it too.
std::optional<std::string> referenceProblem(const LayerProperties& p) {
    if (!p.reference)
        return std::nullopt;
    const ReferenceImage& r = *p.reference;
    if (p.kind != LayerKind::Reference)
        return "a " + std::string(layerKindName(p.kind)) + " layer has a reference image";
    if (!r.bytes || !referenceImageType(*r.bytes))
        return std::string("a reference image that is not a PNG or JPEG");
    if (r.bytes->size() > kMaxEntryBytes)
        return "a reference image over " + std::to_string(kMaxEntryBytes >> 20) + " MiB";
    const int m = ReferenceImage::kMaxPlace;
    if (r.x < -m || r.x > m || r.y < -m || r.y > m || r.width < 1 || r.width > m || r.height < 1 ||
        r.height > m || r.opacity < 0 || r.opacity > 100)
        return std::string("a reference image's place, size or opacity is out of range");
    return std::nullopt;
}

// The pictures read so far, by path: layers naming one share its bytes, and
// they are checked once.
using ReadRefs = std::map<std::string, std::shared_ptr<const std::string>>;

ReferenceImage referenceFromJson(const QJsonObject& o, const std::string& what, const Entries& entries,
                                 ReadRefs& refs) {
    const Reader r(o, what + " reference");
    const int m = ReferenceImage::kMaxPlace;
    ReferenceImage ref;
    const std::string path = r.string("image");
    const std::string_view name(path);
    const std::size_t dot = name.rfind('.');
    if (!name.starts_with("refs/") || dot == std::string_view::npos || !isSha256Hex(name.substr(5, dot - 5)) ||
        (name.substr(dot + 1) != "png" && name.substr(dot + 1) != "jpg"))
        fail(r.what() + ": \"" + path + "\" is not refs/<sha256>.png or .jpg");
    if (const auto known = refs.find(path); known != refs.end()) {
        ref.bytes = known->second;
    } else {
        const auto it = entries.find(path);
        if (it == entries.end())
            fail(r.what() + ": the project has no " + path);
        if (sha256Hex(it->second) != name.substr(5, dot - 5))
            fail(path + ": its bytes hash to " + sha256Hex(it->second) + ", not its name");
        if (referenceImageType(it->second) != name.substr(dot + 1))
            fail(path + ": not a " + std::string(name.substr(dot + 1)) + " file");
        ref.bytes = std::make_shared<const std::string>(it->second);
        refs.emplace(path, ref.bytes);
    }
    ref.x = int(r.integer("x", -m, m));
    ref.y = int(r.integer("y", -m, m));
    ref.width = int(r.integer("width", 1, m));
    ref.height = int(r.integer("height", 1, m));
    ref.opacity = int(r.integer("opacity", 0, 100));
    return ref;
}

// The cells of the gradient's dither (Cell::dithered) as a bitmap, cell i
// (row by row) bit i % 8 of byte i / 8, or empty when none is marked.
std::optional<std::string> ditherMarks(const Canvas& cells) {
    const std::size_t count = std::size_t(cells.width()) * std::size_t(cells.height());
    std::string bits((count + 7) / 8, '\0');
    bool any = false;
    for (std::size_t i = 0; i < count; ++i)
        if (cells.at(int(i % cells.width()), int(i / cells.width())).dithered) {
            bits[i / 8] = char(bits[i / 8] | (1 << (i % 8)));
            any = true;
        }
    return any ? std::optional(bits) : std::nullopt;
}

// Sets the marks a layer's "dither" holds on its cells.
void readDitherMarks(Canvas& cells, const Reader& r, const std::string& what) {
    const QByteArray b64 = QByteArray::fromStdString(r.string("dither"));
    const auto decoded = QByteArray::fromBase64Encoding(b64, QByteArray::AbortOnBase64DecodingErrors);
    const std::size_t count = std::size_t(cells.width()) * std::size_t(cells.height());
    if (!decoded || std::size_t(decoded.decoded.size()) != (count + 7) / 8)
        fail(what + ": \"dither\" is not a bitmap of the layer's " + std::to_string(count) + " cells");
    const QByteArray& bits = decoded.decoded;
    for (std::size_t i = 0; i < std::size_t(bits.size()) * 8; ++i) {
        if (!((static_cast<unsigned char>(bits[qsizetype(i / 8)]) >> (i % 8)) & 1))
            continue;
        if (i >= count)
            fail(what + ": \"dither\" marks a cell past the layer's " + std::to_string(count));
        cells.at(int(i % cells.width()), int(i / cells.width())).dithered = true;
    }
}

QJsonObject layerJson(const Layer& l) {
    const LayerProperties& p = l.props;
    QJsonObject o{
        {"id", qint64(p.id)},
        {"name", qstr(p.name)},
        {"kind", qstr(layerKindName(p.kind))},
        {"x", p.x},
        {"y", p.y},
        {"width", l.width()},
        {"height", l.height()},
        {"visible", p.visible},
        {"locked", p.locked},
        {"alphaLocked", p.alphaLocked},
        {"mode", qstr(layerModeName(p.mode))},
    };
    const bool big = p.text && p.text->bigStyle != BigTextStyle::None;
    if (p.text) {
        auto source = textSourceJson(*p.text);
        // A 1.3 reader refuses a styled text layer without a known source.
        // Keep both new properties under the key it skips together.
        if (big && p.style)
            source["style"] = textStyleJson(*p.style);
        o[QLatin1String(sourceKey(*p.text))] = source;
    }
    if (p.style && !big)
        o["style"] = textStyleJson(*p.style);
    if (p.reference)
        o["reference"] = referenceJson(*p.reference);
    if (const auto marks = ditherMarks(l.cells))
        o["dither"] = QString::fromLatin1(QByteArray::fromStdString(*marks).toBase64());
    return o;
}

// A version 2 layer's cluster table as read and checked, not yet interned,
// and the cells that use each entry: a project's clusters go into the
// process-wide pool, which never frees, only once the whole project has
// passed (PLAN §16, Project format).
struct PendingClusters {
    std::vector<char32_t> cps;  // every entry's code points, entry after entry
    std::vector<std::uint32_t> starts;  // entry e is cps[starts[e], starts[e + 1])
    std::vector<std::pair<std::uint32_t, std::uint32_t>> uses;  // a cell's index, its entry
    bool empty() const { return uses.empty(); }
};

// decodeCells without the interning: each cell holding a cluster holds
// U+FFFD until internClusters puts in the pool's glyph.
Canvas readCells(std::string_view data, PendingClusters& pending, int* stray = nullptr);
// Interns `pending`'s entries (PoolCap::Uncapped) and puts each in the
// cells that use it. A pool out of ids or memory part-way leaves the entries
// interned before it.
void internClusters(const PendingClusters& pending, Canvas& cells);

Layer layerFromEntries(LayerId id, const std::string& json, const std::string& cells, int major,
                       const FontStore& fonts, const Entries& entries, ReadRefs& refs,
                       PendingClusters& clusters, ReadNotes& notes) {
    const std::string what = layerPath(id, false);
    const Reader r(parseObject(json, what), what);
    Layer l;
    LayerProperties& p = l.props;
    if (LayerId(r.integer("id", 1, UINT32_MAX)) != id)
        fail(what + ": \"id\" is not " + std::to_string(id));
    p.id = id;
    p.name = r.string("name");
    const auto kind = layerKindFromName(r.string("kind"));
    if (!kind)
        fail(what + ": unknown layer kind \"" + r.string("kind") + "\"");
    p.kind = *kind;
    const auto mode = layerModeFromName(r.string("mode"));
    if (!mode)
        fail(what + ": unknown layer mode \"" + r.string("mode") + "\"");
    p.mode = *mode;
    p.x = int(r.integer("x", INT_MIN, INT_MAX));
    p.y = int(r.integer("y", INT_MIN, INT_MAX));
    p.visible = r.boolean("visible");
    p.locked = r.boolean("locked");
    p.alphaLocked = r.boolean("alphaLocked");
    // a live text layer's source; the cells are its drawn text as saved
    if (r.has("source") && r.has("tdfSource"))
        fail(what + " has both a \"source\" and a \"tdfSource\"");
    constexpr const char* sourceKeys[] = {"source", "tdfSource", "bigSource", "bigRainbowSource"};
    if (std::count_if(std::begin(sourceKeys), std::end(sourceKeys), [&](const char* k) { return r.has(k); }) > 1)
        fail(what + " has more than one text source");
    for (const char* key : sourceKeys)
        if (r.has(key)) {
            if (p.kind != LayerKind::Text)
                fail(what + ": a " + std::string(layerKindName(p.kind)) + " layer has a text source");
            p.text = textSourceFromJson(r.object(key), what, key, fonts);
        }
    // a style: a live text layer's is drawn into its cells; a cells or
    // pixels layer's is drawn at composite time, which a 1.x reader would
    // drop, so only a 2.x project has one
    if (r.has("style")) {
        if (p.text && p.text->bigStyle != BigTextStyle::None)
            fail(what + ": big text effects belong inside " + sourceKey(*p.text));
        p.style = textStyleFromJson(r.object("style"), what);
    } else
        for (const char* key : {"bigSource", "bigRainbowSource"})
            if (r.has(key)) {
                const Reader big(r.object(key), what + " " + key);
                if (big.has("style"))
                    p.style = textStyleFromJson(big.object("style"), big.what());
            }
    if (p.style) {
        if (const auto problem = layerStyleProblem(p, {&fonts, nullptr}))
            fail(what + ": " + *problem);
        // any style there, even one with nothing switched on
        if (!p.text && major < kStyledFormatMajor)
            fail(what + ": a styled " + std::string(layerKindName(p.kind)) + " layer in a " +
                 std::to_string(major) + ".x project");
        // a 2.x reader would drop a Glow's brightness here, so only 3.x has
        // one; a 2.x Glow without one (from before 3.0) still opens, its
        // counters now held at the inner ring's rung
        if (!p.text && major < kGlowCellsFormatMajor)
            for (const Effect& e : p.style->effects)  // switched off too
                if (const auto* g = std::get_if<GlowEffect>(&e.settings); g && g->brightness != g->width)
                    fail(what + ": a " + std::string(layerKindName(p.kind)) + " layer's Glow has a brightness (" +
                         std::to_string(g->brightness) + ") apart from its width (" + std::to_string(g->width) +
                         ") in a " + std::to_string(major) + ".x project");
    }
    // a reference layer's picture (1.5), its file under refs/
    if (r.has("reference")) {
        if (p.kind != LayerKind::Reference)
            fail(what + ": a " + std::string(layerKindName(p.kind)) + " layer has a reference image");
        p.reference = referenceFromJson(r.object("reference"), what, entries, refs);
    }
    const auto w = r.integer("width", 0, kMaxSide);
    const auto h = r.integer("height", 0, kMaxSide);
    // wide pairs and clusters (4.0); decode interns the clusters once every
    // layer and the project have passed
    if (cellsVersion(cells) == kWideCellsVersion && major < kWideFormatMajor)
        fail(layerPath(id, true) + ": wide glyphs or clusters in a " + std::to_string(major) + ".x project");
    try {
        // before 5.0 every attribute bit but blink is stray, and cleared
        l.cells = readCells(cells, clusters, major < kFormattingFormatMajor ? &notes.strayAttributes : nullptr);
    } catch (const ProjectError& e) {
        fail(layerPath(id, true) + ": " + e.what());
    }
    if (l.width() != w || l.height() != h)
        fail(what + " says " + std::to_string(w) + "x" + std::to_string(h) + ", " + layerPath(id, true) +
             " holds " + std::to_string(l.width()) + "x" + std::to_string(l.height()));
    // the gradient's dither marks (1.7, 2.3)
    if (r.has("dither"))
        readDitherMarks(l.cells, r, what);
    // a wide pair is one glyph: both halves marked or neither
    for (int y = 0; y < l.height(); ++y)
        for (int x = 1; x < l.width(); ++x)
            if (l.cells.at(x, y).ch.isContinuation() && l.cells.at(x, y).dithered != l.cells.at(x - 1, y).dithered)
                fail(what + ": the dither marks split the wide glyph at " + std::to_string(x - 1) + "," +
                     std::to_string(y));
    return l;
}

// "major.minor", each a number.
std::pair<int, int> parseVersion(const std::string& v) {
    const std::size_t dot = v.find('.');
    const auto number = [&](std::string_view s) -> int {
        if (s.empty() || s.size() > 4 || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }))
            fail("manifest: version \"" + v + "\" is not major.minor");
        return std::stoi(std::string(s));
    };
    if (dot == std::string::npos)
        fail("manifest: version \"" + v + "\" is not major.minor");
    return {number(std::string_view(v).substr(0, dot)), number(std::string_view(v).substr(dot + 1))};
}

// ---- files ----

// `path` as zip_open takes it: UTF-8 on Windows, the path's own bytes
// elsewhere.
std::string zipName(const fs::path& path) {
#ifdef _WIN32
    const std::u8string u = path.u8string();
    return std::string(u.begin(), u.end());
#else
    return path.native();
#endif
}

#if BW_PROJECT_POSIX
// A descriptor, closed when this goes unless it is let go. Every one the
// save and the read open is taken into one as the call returns it, before
// anything that can throw, so none is left open whatever fails.
class Descriptor {
public:
    explicit Descriptor(int fd) noexcept : fd_(fd) {}
    Descriptor(Descriptor&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Descriptor& operator=(Descriptor&&) = delete;
    ~Descriptor() {
        if (fd_ >= 0)
            ::close(fd_);
    }
    int get() const noexcept { return fd_; }
    int release() noexcept { return std::exchange(fd_, -1); }

private:
    int fd_;
};

// `path` opened to read, through a link but without waiting on a FIFO or
// taking a terminal; -1, with errno set, if it can't be.
int openUnblocked(const fs::path& path) {
    int fd;
    do
        fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    while (fd < 0 && errno == EINTR);
    return fd;
}

// What a file `fstat` doesn't call regular is, for an error.
const char* notFileKind(mode_t mode) {
    return S_ISDIR(mode)                    ? "a directory"
           : S_ISFIFO(mode)                 ? "a FIFO"
           : S_ISSOCK(mode)                 ? "a socket"
           : S_ISCHR(mode) || S_ISBLK(mode) ? "a device"
                                            : "not a regular file";
}

// The project zip at `path`, opened once and checked by its handle: refused
// unless fstat says it is a regular file, then made blocking, so what is
// read through it is the file that was checked, and a FIFO or device put at
// the path after any earlier check is refused rather than waited on.
Descriptor openZipFile(const fs::path& path) {
    Descriptor fd(openUnblocked(path));
    if (fd.get() < 0) {
        const int e = errno;
        if (e == ENOENT || e == ENOTDIR)
            fail("doesn't exist");
        // a socket can't be opened at all; say what it is (the read is
        // refused either way)
        struct stat st {};
        if (::stat(path.c_str(), &st) == 0 && !S_ISREG(st.st_mode))
            fail(std::string("it is ") + notFileKind(st.st_mode) + ", not a project zip");
        fail(std::string("can't read it: ") + std::strerror(e));
    }
    struct stat st {};
    if (::fstat(fd.get(), &st) != 0)
        fail(std::string("can't read it: ") + std::strerror(errno));
    if (!S_ISREG(st.st_mode))
        fail(std::string("it is ") + notFileKind(st.st_mode) + ", not a project zip");
    const int flags = ::fcntl(fd.get(), F_GETFL);
    if (flags < 0 || ::fcntl(fd.get(), F_SETFL, flags & ~O_NONBLOCK) < 0)
        fail(std::string("can't read it: ") + std::strerror(errno));
    return fd;
}

// Reads the `size` bytes of `p`, opened as `fd` without following a link or
// waiting on a FIFO, if it is a plain file of that size.
std::string readOpened(Descriptor fd, const fs::path& p, const std::string& label, std::size_t size) {
    struct stat st {};
    if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode))
        fail(label + " is not a file");
    if (std::uint64_t(st.st_size) != size)
        fail(label + " changed while it was read");
    std::string out(size, '\0');
    if (testing::directoryStep)
        testing::directoryStep("reading", p);
    std::size_t got = 0;
    while (got < size) {
        const ssize_t n = ::read(fd.get(), out.data() + got, size - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        got += std::size_t(n);
    }
    char extra;
    ssize_t more;
    do
        more = ::read(fd.get(), &extra, 1);
    while (more < 0 && errno == EINTR);
    if (got != size || more != 0)
        fail(label + " changed while it was read");
    return out;
}
#endif

#ifdef _WIN32
// A handle, closed when this goes.
class FileHandle {
public:
    explicit FileHandle(HANDLE h) noexcept : h_(h) {}
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    ~FileHandle() {
        if (h_ != INVALID_HANDLE_VALUE)
            ::CloseHandle(h_);
    }
    HANDLE get() const noexcept { return h_; }

private:
    HANDLE h_;
};

// What Windows says about the error `code`.
std::string windowsError(DWORD code) {
    wchar_t* text = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    const QString s = n ? QString::fromWCharArray(text, qsizetype(n)).trimmed() : QStringLiteral("error %1").arg(code);
    if (text)
        ::LocalFree(text);
    return s.toStdString();
}

// Opens `p` to read, sharing it as a POSIX open would; with `reparse`, the
// reparse point (a symbolic link, a junction) at `p` itself rather than
// what it leads to. A directory opens too (FILE_FLAG_BACKUP_SEMANTICS), as
// POSIX's open does, so a directory or junction put where a file was is
// refused for what it is rather than as a failed open.
HANDLE openToRead(const fs::path& p, bool reparse) {
    return ::CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_BACKUP_SEMANTICS |
                             (reparse ? FILE_FLAG_OPEN_REPARSE_POINT : 0),
                         nullptr);
}

// Reads the `size` bytes of `p`, opened as `h`, if it is a plain file of
// that size.
std::string readOpened(const FileHandle& h, const fs::path& p, const std::string& label, std::size_t size) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileType(h.get()) != FILE_TYPE_DISK || !::GetFileInformationByHandle(h.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)))
        fail(label + " is not a file");
    if ((std::uint64_t(info.nFileSizeHigh) << 32 | info.nFileSizeLow) != size)
        fail(label + " changed while it was read");
    std::string out(size, '\0');
    if (testing::directoryStep)
        testing::directoryStep("reading", p);
    std::size_t got = 0;
    while (got < size) {
        DWORD n = 0;
        const DWORD want = DWORD(std::min<std::size_t>(size - got, std::size_t(1) << 30));
        if (!::ReadFile(h.get(), out.data() + got, want, &n, nullptr) || n == 0)
            break;
        got += n;
    }
    char extra;
    DWORD more = 0;
    if (got != size || !::ReadFile(h.get(), &extra, 1, &more, nullptr) || more != 0)
        fail(label + " changed while it was read");
    return out;
}
#endif

#if !BW_PROJECT_POSIX && !defined(_WIN32)
// Refuses to `verb` the project directory on a system with no checked
// open (readWhole). A save can be a .bwp instead; a read can't, the user
// has to make the .bwp where the directory can be read. It leaves the
// project's path out; the caller adds it once (#658).
[[noreturn]] void noCheckedOpen(const char* verb) {
    const bool read = std::string_view(verb) == "read";
    fail(std::string("can't ") + verb + " it: a project directory needs a checked open, and this system has none (" +
         (read ? "save it as a .bwp on a system that has one" : "save a .bwp instead") + ")");
}
#endif

#if BW_PROJECT_POSIX
// Whether `err`, from an open with O_NOFOLLOW, means the name is a symbolic
// link: ELOOP on Linux, macOS and OpenBSD, EMLINK on FreeBSD, EFTYPE on
// NetBSD. For the opens here (no O_CREAT, no O_REGULAR) neither EMLINK nor
// EFTYPE means anything else.
bool linkRefused(int err) {
#ifdef EFTYPE
    if (err == EFTYPE)
        return true;
#endif
    return err == ELOOP || err == EMLINK;
}
#endif

// Reads the `size` bytes of the file a directory walk found at `p`. What is
// there now may not be what the walk saw, so it is opened without following
// a link or waiting on a FIFO, and read only if it is a plain file of that
// size.
std::string readWhole(const fs::path& p, const std::string& label, std::size_t size) {
#if BW_PROJECT_POSIX
    Descriptor fd(::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (fd.get() < 0)
        fail(linkRefused(errno) ? label + " is a symbolic link" : "can't read " + label + ": " + std::strerror(errno));
    return readOpened(std::move(fd), p, label, size);
#elif defined(_WIN32)
    // Windows: the reparse point itself is opened, never what it leads to. A
    // name surrogate (a symbolic link, a junction) is refused as a link; any
    // other reparse point is a file a filter driver stands in front of (a
    // cloud placeholder, a deduplicated file), opened again through the
    // driver and read only if that open reached the same file.
    const FileHandle at(openToRead(p, true));
    if (at.get() == INVALID_HANDLE_VALUE)
        fail("can't read " + label + ": " + windowsError(::GetLastError()));
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!::GetFileInformationByHandleEx(at.get(), FileAttributeTagInfo, &tag, sizeof tag))
        fail("can't read " + label + ": " + windowsError(::GetLastError()));
    if (!(tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return readOpened(at, p, label, size);
    if (IsReparseTagNameSurrogate(tag.ReparseTag))
        fail(label + " is a symbolic link");
    const FileHandle through(openToRead(p, false));
    BY_HANDLE_FILE_INFORMATION a{}, b{};
    if (through.get() == INVALID_HANDLE_VALUE)
        fail("can't read " + label + ": " + windowsError(::GetLastError()));
    if (!::GetFileInformationByHandle(at.get(), &a) || !::GetFileInformationByHandle(through.get(), &b) ||
        a.dwVolumeSerialNumber != b.dwVolumeSerialNumber || a.nFileIndexHigh != b.nFileIndexHigh ||
        a.nFileIndexLow != b.nFileIndexLow)
        fail(label + " changed while it was read");
    return readOpened(through, p, label, size);
#else
    // A system neither POSIX nor Windows has no open here that refuses a
    // link or checks what it opened, so nothing is read unchecked: the
    // directory format is refused there (readDirectory, writeDirectory),
    // and this is never reached.
    (void)size;
    noCheckedOpen("read");
#endif
}

void checkSize(const std::string& name, std::uint64_t size, std::uint64_t& total) {
    if (size > kMaxEntryBytes)
        fail(name + " is over " + std::to_string(kMaxEntryBytes >> 20) + " MiB");
    total += size;
    if (total > kMaxTotalBytes)
        fail("the project is over " + std::to_string(kMaxTotalBytes >> 20) + " MiB");
}

void checkCount(std::size_t entries) {
    if (entries > kMaxEntries)
        fail("the project holds over " + std::to_string(kMaxEntries) + " files");
}

// The sizes and number of a project's entries, against the limits.
void checkEntries(const Entries& entries) {
    checkCount(entries.size());
    std::uint64_t total = 0;
    for (const auto& [name, bytes] : entries)
        checkSize(name, bytes.size(), total);
}

// A font copy's size, and the number of them so far with this one, against
// kMaxTdfBytes and kMaxFontFiles: what decode checks, checked by a reader
// from the size the archive or the disk gives, before the entry is read.
void checkFontEntry(const std::string& name, std::uint64_t size, std::size_t& fonts) {
    if (!fontFile(name))
        return;
    if (++fonts > kMaxFontFiles)
        fail("the project holds over " + std::to_string(kMaxFontFiles) + " font files");
    if (size > kMaxTdfBytes)
        fail(name + " is over " + std::to_string(kMaxTdfBytes >> 20) + " MiB");
}

// Takes an entry from a zip or a directory: skipped if hidden, refused if
// unsafe, repeated or one too many.
bool takeEntry(Entries& out, const std::string& name) {
    if (hiddenPath(name))
        return false;
    if (!safeEntryPath(name))
        fail("the project holds an unsafe path \"" + name + "\"");
    if (out.count(name))
        fail("the project holds \"" + name + "\" twice");
    checkCount(out.size() + 1);
    return true;
}

// What a zip entry is by its UNIX mode, if it has one: a file or directory
// as its name says, or refused (a link, FIFO, device, socket).
void checkEntryType(zip_t* z, zip_uint64_t i, const std::string& name) {
    zip_uint8_t system = 0;
    zip_uint32_t attributes = 0;
    if (zip_file_get_external_attributes(z, i, 0, &system, &attributes) != 0)
        fail("can't read entry " + name + ": " + zip_strerror(z));
    if (system != ZIP_OPSYS_UNIX)
        return;
    const zip_uint32_t type = (attributes >> 16) & 0170000;
    const bool directory = name.ends_with('/');
    if (type == 0 || type == (directory ? 0040000u : 0100000u))
        return;
    fail("the project holds \"" + name + "\", which is " +
         (type == 0120000 ? "a symbolic link" : directory ? "not a directory" : "not a file"));
}

// What libzip's error `code` says; the record it is read from (which can
// hold text libzip allocated) freed whatever copying it out throws.
// A libzip message starts with a capital; inside parentheses it reads as a
// clause.
std::string lowerFirst(std::string s) {
    if (!s.empty() && s[0] >= 'A' && s[0] <= 'Z')
        s[0] = char(s[0] - 'A' + 'a');
    return s;
}

std::string zipErrorText(int code) {
    zip_error_t e;
    zip_error_init_with_code(&e, code);
    const struct Fini {
        zip_error_t* e;
        ~Fini() { zip_error_fini(e); }
    } fini{&e};
    return zip_error_strerror(&e);
}

Entries readZip(const fs::path& path) {
    int err = 0;
#if BW_PROJECT_POSIX
    // libzip reads the descriptor that was checked, itself rather than a
    // copy (zip_fdopen's dup would drop close-on-exec, and a generator
    // started meanwhile would keep the file open). The stream owns the
    // descriptor once it opens, the source the stream once it is made, and
    // the archive the source once it opens.
    if (testing::directoryStep)
        testing::directoryStep("zip", path);
    Descriptor fd = openZipFile(path);
    if (testing::directoryStep)
        testing::directoryStep("zip opened", path);
    std::FILE* stream = ::fdopen(fd.get(), "rb");
    if (!stream)
        fail(std::string("can't read it: ") + std::strerror(errno));
    fd.release();
    zip_t* z = nullptr;
    {
        zip_error_t error;
        zip_error_init(&error);
        if (zip_source_t* src = zip_source_filep_create(stream, 0, -1, &error); !src) {
            std::fclose(stream);
        } else if (z = zip_open_from_source(src, ZIP_RDONLY | ZIP_CHECKCONS, &error); !z) {
            zip_source_free(src);
        }
        err = zip_error_code_zip(&error);
        zip_error_fini(&error);
    }
#else
    zip_t* z = zip_open(zipName(path).c_str(), ZIP_RDONLY | ZIP_CHECKCONS, &err);
#endif
    if (!z)
        fail("not a project zip (" + lowerFirst(zipErrorText(err)) + ")");
    struct Closer {
        zip_t* z;
        ~Closer() { zip_discard(z); }
    } closer{z};
    if (testing::directoryStep)
        testing::directoryStep("zip reading", path);
    Entries out;
    std::uint64_t total = 0;
    std::size_t fonts = 0;
    const zip_int64_t n = zip_get_num_entries(z, 0);
    for (zip_int64_t i = 0; i < n; ++i) {
        zip_stat_t st;
        zip_stat_init(&st);
        if (zip_stat_index(z, zip_uint64_t(i), ZIP_FL_ENC_GUESS, &st) != 0 || !(st.valid & ZIP_STAT_NAME) ||
            !(st.valid & ZIP_STAT_SIZE))
            fail("can't read entry " + std::to_string(i) + ": " + zip_strerror(z));
        std::string name = st.name;
        checkEntryType(z, zip_uint64_t(i), name);
        if (name.ends_with('/')) {  // a directory: its files say what's in it
            name.pop_back();
            if (!name.empty() && !hiddenPath(name) && !safeEntryPath(name))
                fail("the project holds an unsafe path \"" + name + "/\"");
            continue;
        }
        if (!takeEntry(out, name))
            continue;
        if ((st.valid & ZIP_STAT_ENCRYPTION_METHOD) && st.encryption_method != ZIP_EM_NONE)
            fail(name + " is encrypted");
        checkSize(name, st.size, total);
        checkFontEntry(name, st.size, fonts);
        std::string bytes(std::size_t(st.size), '\0');
        zip_file_t* f = zip_fopen_index(z, zip_uint64_t(i), 0);
        if (!f)
            fail("can't open " + name + ": " + zip_strerror(z));
        const struct FileCloser {
            zip_file_t* f;
            ~FileCloser() { zip_fclose(f); }
        } fileCloser{f};
        const zip_int64_t got = st.size ? zip_fread(f, bytes.data(), st.size) : 0;
        char extra;
        const zip_int64_t more = zip_fread(f, &extra, 1);
        if (got != zip_int64_t(st.size) || more != 0)
            fail(name + " is damaged");
        out.emplace(std::move(name), std::move(bytes));
    }
    return out;
}

Entries readDirectory(const fs::path& root) {
#if !BW_PROJECT_POSIX && !defined(_WIN32)
    noCheckedOpen("read");
#endif
    Entries out;
    std::uint64_t total = 0;
    std::size_t fonts = 0;
    std::error_code ec;
    fs::recursive_directory_iterator it(root, ec), end;
    if (ec)
        fail("can't read it: " + ec.message());
    // The directory the next increment lists: the last entry when it is a
    // directory being descended into, else the one holding it. A failed
    // increment leaves `it` at end, so the loop ends without a test of `ec`.
    std::string listing;
    for (; it != end; it.increment(ec)) {
        if (ec)
            fail("can't read " + (listing.empty() ? std::string("it") : listing) + ": " + ec.message());
        const fs::directory_entry& e = *it;
        const std::string name = e.path().lexically_relative(root).generic_string();
        std::error_code dirEc;
        const bool descends = it.recursion_pending() && e.is_directory(dirEc) && !hiddenPath(name);
        listing = descends ? name : e.path().parent_path().lexically_relative(root).generic_string();
        if (listing == ".")
            listing.clear();
        // never part of the project, whatever it is: not opened, followed or
        // looked into
        if (hiddenPath(name)) {
            it.disable_recursion_pending();
            continue;
        }
        if (fs::is_symlink(linkStatus(e, ec)))  // a junction too (links.h)
            fail(name + " is a symbolic link");
        if (e.is_directory(ec))
            continue;
        if (!e.is_regular_file(ec))
            fail(name + " is not a file");
        takeEntry(out, name);
        const std::uint64_t size = e.file_size(ec);
        if (ec)
            fail("can't read " + name + ": " + ec.message());
        checkSize(name, size, total);
        checkFontEntry(name, size, fonts);
        if (testing::directoryStep)
            testing::directoryStep("read", e.path());
        out.emplace(name, readWhole(e.path(), name, std::size_t(size)));
    }
    if (ec)  // the last increment failed: `it` is at end, not at the entry
        fail("can't read " + (listing.empty() ? std::string("it") : listing) + ": " + ec.message());
    return out;
}

} // namespace

#ifdef _WIN32
// The longest path, in UTF-16 units with its terminator, this process
// opens: MAX_PATH, or about 32767 where long paths are on (the programs'
// manifest asks for them; the system's LongPathsEnabled setting decides).
std::size_t maxPathChars() {
    if (testing::pathLimit)
        return testing::pathLimit;
    using Query = BOOLEAN(WINAPI*)();
    static const std::size_t limit = [] {
        const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
        const auto query =
            ntdll ? reinterpret_cast<Query>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlAreLongPathsEnabled")))
                  : nullptr;
        return query && query() ? std::size_t(32767) : std::size_t(MAX_PATH);
    }();
    return limit;
}
#endif

std::string_view testing::noReplaceMove() {
#if BW_PROJECT_POSIX && (defined(RENAME_NOREPLACE) || defined(RENAME_EXCL))
    return "renameat2";
#elif BW_PROJECT_POSIX
    return "linkat";
#else
    return {};
#endif
}

namespace {

long processId() {
#if BW_PROJECT_POSIX
    return long(::getpid());
#elif defined(_WIN32)
    return long(::GetCurrentProcessId());
#else
    return 0;
#endif
}

// A file's identity, the same under every name it has: device and inode,
// or {0, 0} where the system has none.
using FileId = std::pair<std::uint64_t, std::uint64_t>;

// A directory a save works in. On POSIX systems it is held open, and every
// name in it is reached through that descriptor, so what the save does
// there, and what a failed save puts back, stays in this directory even if
// it is moved or a link is put where it was. Elsewhere it is reached by its
// path each time.
struct Folder {
    fs::path path;  // as the save spells it
#if BW_PROJECT_POSIX
    int fd = -1;
    Folder(fs::path p, Descriptor d) : path(std::move(p)), fd(d.release()) {}
    Folder(Folder&& o) noexcept : path(std::move(o.path)), fd(std::exchange(o.fd, -1)) {}
    Folder& operator=(Folder&&) = delete;
    ~Folder() {
        if (fd >= 0)
            ::close(fd);
    }
#else
    explicit Folder(fs::path p) : path(std::move(p)) {}
#endif
    fs::path operator/(const std::string& name) const { return path / fs::path(name); }
};

// The directory `path` itself, a link to one followed.
Folder openRoot(const fs::path& path) {
#if BW_PROJECT_POSIX
    Descriptor fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.get() < 0)
        fail("can't read " + path.string() + ": " + std::strerror(errno));
    return Folder(path, std::move(fd));
#else
    return Folder(path);
#endif
}

#if BW_PROJECT_POSIX
// The errno a test has the system call `call` on `name` in `in` fail with,
// or 0.
int injected(std::string_view call, const Folder& in, const std::string& name) {
    return testing::systemCall ? testing::systemCall(call, in / name) : 0;
}
#endif

enum class Kind { None, File, Directory, Link, Other };

// What is at `name` in `in`, a link not followed.
Kind kindAt(const Folder& in, const std::string& name) {
#if BW_PROJECT_POSIX
    struct stat st {};
    if (::fstatat(in.fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT)
            return Kind::None;
        fail("can't read " + (in / name).string() + ": " + std::strerror(errno));
    }
    return S_ISLNK(st.st_mode)   ? Kind::Link
           : S_ISDIR(st.st_mode) ? Kind::Directory
           : S_ISREG(st.st_mode) ? Kind::File
                                 : Kind::Other;
#else
    // a junction is a link here too (links.h)
    std::error_code ec;
    const fs::file_status st = linkStatus(in / name, ec);
    return !fs::exists(st)           ? Kind::None
           : fs::is_symlink(st)      ? Kind::Link
           : fs::is_directory(st)    ? Kind::Directory
           : fs::is_regular_file(st) ? Kind::File
                                     : Kind::Other;
#endif
}

// Makes the directory `name` in `in` if nothing is there; whether it did.
bool makeFolder(const Folder& in, const std::string& name) {
#if BW_PROJECT_POSIX
    int err = injected("mkdirat", in, name);
    if (!err && ::mkdirat(in.fd, name.c_str(), 0777) != 0)
        err = errno;
    if (err) {
        if (err != EEXIST)
            fail("can't create " + (in / name).string() + ": " + std::strerror(err));
        return false;
    }
    return true;
#else
    if (kindAt(in, name) != Kind::None)
        return false;
    std::error_code ec;
    const bool made = fs::create_directory(in / name, ec);
    if (ec)
        fail("can't create " + (in / name).string() + ": " + ec.message());
    return made;
#endif
}

// Sets `id` to the device and inode of the directory `name` in `in`, a
// link not followed ({0, 0} for anything but a directory, and on other
// systems than POSIX), so a directory the save made can be told from one
// put in its place later. Gives the errno looking failed with, or 0.
int folderId(const Folder& in, const std::string& name, FileId& id) {
    id = {};
#if BW_PROJECT_POSIX
    if (const int err = injected("fstatat", in, name))
        return err;
    struct stat st {};
    if (::fstatat(in.fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno;
    if (S_ISDIR(st.st_mode))
        id = {std::uint64_t(st.st_dev), std::uint64_t(st.st_ino)};
#else
    (void)in;
    (void)name;
#endif
    return 0;
}

// The directory `name` in `in`; a link there, or anything but a directory,
// is refused.
Folder openFolder(const Folder& in, const std::string& name) {
#if BW_PROJECT_POSIX
    Descriptor fd(::openat(in.fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (fd.get() >= 0)
        return Folder(in / name, std::move(fd));
    const int err = errno;
    const Kind kind = kindAt(in, name);
    if (kind == Kind::Link)
        fail((in / name).string() + " is a symbolic link");
    if (kind != Kind::Directory)
        fail((in / name).string() + " is not a directory");
    fail("can't read " + (in / name).string() + ": " + std::strerror(err));
#else
    const Kind kind = kindAt(in, name);
    if (kind == Kind::Link)
        fail((in / name).string() + " is a symbolic link");
    if (kind != Kind::Directory)
        fail((in / name).string() + " is not a directory");
    return Folder(in / name);
#endif
}

// The directory `name` in `in`, a link to one followed: one on the way to a
// project, which is its owner's to link.
Folder enterFolder(const Folder& in, const std::string& name) {
#if BW_PROJECT_POSIX
    Descriptor fd(::openat(in.fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.get() < 0)
        fail("can't read " + (in / name).string() + ": " + std::strerror(errno));
    return Folder(in / name, std::move(fd));
#else
    if (kindAt(in, name) == Kind::None || !fs::is_directory(in / name))
        fail((in / name).string() + " is not a directory");
    return Folder(in / name);
#endif
}

// The names in `in`, but `.` and `..`, listed through its descriptor
// (POSIX).
std::vector<std::string> namesIn(const Folder& in) {
    std::vector<std::string> out;
#if BW_PROJECT_POSIX
    Descriptor fd(::dup(in.fd));  // closedir closes it, and `in` keeps its own
    DIR* d = fd.get() < 0 ? nullptr : ::fdopendir(fd.get());
    if (!d) {
        const int err = errno;
        fail("can't read " + in.path.string() + ": " + std::strerror(err));
    }
    fd.release();
    const struct Closer {
        DIR* d;
        ~Closer() { ::closedir(d); }
    } closer{d};
    ::rewinddir(d);  // the offset is the one `in`'s descriptor has
    int err = 0;
    for (;;) {
        errno = 0;
        const dirent* e = ::readdir(d);
        if (!e) {
            err = errno;
            break;
        }
        const std::string_view name = e->d_name;
        if (name != "." && name != "..")
            out.emplace_back(name);
    }
    if (err)
        fail("can't read " + in.path.string() + ": " + std::strerror(err));
#else
    std::error_code ec;
    for (fs::directory_iterator it(in.path, ec), end; !ec && it != end; it.increment(ec))
        out.push_back(it->path().filename().string());
    if (ec)
        fail("can't read " + in.path.string() + ": " + ec.message());
#endif
    return out;
}

// The bytes of the plain file `name` in `in`, a link not followed and a
// FIFO not waited on.
std::string readIn(const Folder& in, const std::string& name) {
#if BW_PROJECT_POSIX
    int err = injected("open to read", in, name);
    Descriptor fd(err ? -1 : ::openat(in.fd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (fd.get() < 0) {
        if (!err)
            err = errno;
        fail(linkRefused(err) ? (in / name).string() + " is a symbolic link"
                              : "can't read " + (in / name).string() + ": " + std::strerror(err));
    }
    struct stat st {};
    if (::fstat(fd.get(), &st) != 0)
        fail("can't read " + (in / name).string() + ": " + std::strerror(errno));
    return readOpened(std::move(fd), in / name, (in / name).string(), std::size_t(st.st_size));
#else
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(in / name, ec);
    if (ec)
        fail("can't read " + (in / name).string() + ": " + ec.message());
    return readWhole(in / name, (in / name).string(), std::size_t(size));
#endif
}

// A hidden name no one is likely to have taken, `kind` saying what it holds
// ("tmp" or "old"). It never holds the name of the file it stands beside, so
// a name as long as the disk takes has one too.
std::string hiddenName(const char* kind) {
    static unsigned counter = 0;
    static const unsigned long salt = std::random_device{}();
    char name[kTmpNameBytes];
    std::snprintf(name, sizeof name, ".bw-%s-%lx-%lx-%x", kind, salt, processId(), counter++);
    return name;
}

// Renames `from` to `to` in `in`.
std::error_code renameIn(const Folder& in, const std::string& from, const std::string& to) {
#if BW_PROJECT_POSIX
    if (::renameat(in.fd, from.c_str(), in.fd, to.c_str()) != 0)
        return {errno, std::generic_category()};
    return {};
#else
    std::error_code ec;
    fs::rename(in / from, in / to, ec);
    return ec;
#endif
}

// Removes `name` from `in`: a file, or an empty directory if `folder`.
std::error_code removeIn(const Folder& in, const std::string& name, bool folder) {
#if BW_PROJECT_POSIX
    if (const int err = injected("unlinkat", in, name))
        return {err, std::generic_category()};
    if (::unlinkat(in.fd, name.c_str(), folder ? AT_REMOVEDIR : 0) != 0)
        return {errno, std::generic_category()};
    return {};
#else
    if (folder && kindAt(in, name) != Kind::Directory)
        return std::make_error_code(std::errc::not_a_directory);
    std::error_code ec;
    fs::remove(in / name, ec);
    return ec;
#endif
}

// How a rename that mustn't replace anything went: `error` if the file
// isn't at its new name alone, and `twice` if it is left under both names.
struct Renamed {
    std::error_code error;
    bool twice = false;
};

// Renames `from` to `to` in `in` unless something is at `to`
// (`file_exists` if so), never replacing what is there however it got
// there. On POSIX systems that takes renameat2's RENAME_NOREPLACE (on macOS
// renameatx_np's RENAME_EXCL) or a hard link; a disk with neither refuses
// the rename. Elsewhere `to` is looked at
// first. Not for a directory.
Renamed renameFresh(const Folder& in, const std::string& from, const std::string& to) {
#if BW_PROJECT_POSIX && (defined(RENAME_NOREPLACE) || defined(RENAME_EXCL))
    {
        // Linux's renameat2 with RENAME_NOREPLACE or macOS's renameatx_np
        // with RENAME_EXCL (a test's "renameat2" either way); a disk that
        // can't refuse says EINVAL, or ENOTSUP on macOS
        int err = injected("renameat2", in, to);
#if defined(RENAME_NOREPLACE)
        if (!err && ::renameat2(in.fd, from.c_str(), in.fd, to.c_str(), RENAME_NOREPLACE) != 0)
            err = errno;
#else
        if (!err && ::renameatx_np(in.fd, from.c_str(), in.fd, to.c_str(), RENAME_EXCL) != 0)
            err = errno;
#endif
        if (!err)
            return {};
        if (err != EINVAL && err != ENOSYS && err != ENOTSUP)
            return {{err, std::generic_category()}};
    }
#endif
#if BW_PROJECT_POSIX
    // where renameat2 can't refuse (or there is none): a second name for the
    // file, which link refuses where something is (and never follows a link
    // there), then the first name removed, or the second if that can't be
    if (const int e = injected("noreplace", in, to))
        return {{e, std::generic_category()}};
    int err = injected("linkat", in, to);
    if (!err && ::linkat(in.fd, from.c_str(), in.fd, to.c_str(), 0) != 0)
        err = errno;
    if (err)
        return {{err, std::generic_category()}};
    // the caller records the move only once this returns, so if anything
    // throws before the first name is gone (a test's fault hook, which
    // allocates) the second name is taken back first, leaving the file as
    // it was
    try {
        if (const std::error_code e = removeIn(in, from, false))
            return {e, bool(removeIn(in, to, false))};
    } catch (...) {
        ::unlinkat(in.fd, to.c_str(), 0);
        throw;
    }
    return {};
#elif defined(_WIN32)
    // MoveFileEx without MOVEFILE_REPLACE_EXISTING refuses, as one step,
    // where anything is at `to`
    if (::MoveFileExW((in / from).c_str(), (in / to).c_str(), 0))
        return {};
    const DWORD err = ::GetLastError();
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)
        return {std::make_error_code(std::errc::file_exists)};
    return {{int(err), std::system_category()}};
#else
    if (kindAt(in, to) != Kind::None)
        return {std::make_error_code(std::errc::file_exists)};
    return {renameIn(in, from, to)};
#endif
}

struct Temporary {
    std::string name;      // in the folder it was written in
    FileId id;             // taken from the descriptor it was written through
    bool created = false;  // whether the file at `name` is this one
};

// Writes `bytes` to a new hidden file in `in`, for renaming over `name`
// there, created exclusively under a name no one can have put there first
// (and never through a link). Fills in `tmp` (the caller's record of it,
// which nothing after the file is made can fail to fill): its name before
// the file is made, and once it is that it was, and its identity, which is
// that file's whatever is put at `name` afterwards. A name already in `tmp`
// is tried first, so one chosen beforehand lets a write that finds it free
// allocate nothing. On a failure nothing is left, or `tmp` still says it
// was made.
void writeTemporary(const Folder& in, const std::string& name, const std::string& bytes, Temporary& tmp) {
    tmp.id = {};
    tmp.created = false;
    const auto give_up = [&](const std::string& why) {
        std::string left;
        if (tmp.created) {
            if (const std::error_code e = removeIn(in, tmp.name, false))
                left = "; and its temporary " + (in / tmp.name).string() + " couldn't be removed: " + e.message();
            else
                tmp.created = false;
        }
        fail("can't write " + (in / name).string() + ": " + why + left);
    };
    for (int attempt = 0;; ++attempt) {
        if (attempt > 0 || tmp.name.empty())
            tmp.name = hiddenName("tmp");
#if BW_PROJECT_POSIX
        int fd = -1;
        int err = injected("openat", in, tmp.name);
        if (!err && (fd = ::openat(in.fd, tmp.name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666)) < 0)
            err = errno;
        if (fd < 0) {
            if (err == EEXIST && attempt < 100)
                continue;
            give_up(std::strerror(err));
        }
        tmp.created = true;
        const char* data = bytes.data();
        std::size_t left = bytes.size();
        while (left && !err) {
            const ssize_t n = ::write(fd, data, left);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                err = n < 0 ? errno : EIO;
                break;
            }
            data += n;
            left -= std::size_t(n);
        }
        struct stat st {};
        if (!err && ::fstat(fd, &st) != 0)
            err = errno;
        tmp.id = {std::uint64_t(st.st_dev), std::uint64_t(st.st_ino)};
        if (::close(fd) != 0 && !err)
            err = errno;
        if (err)
            give_up(std::strerror(err));
#elif defined(_WIN32)
        // CREATE_NEW: made here, or refused where anything is at the name (a
        // link too, which is never written through)
        const HANDLE h = ::CreateFileW((in / tmp.name).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                       nullptr, CREATE_NEW,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = ::GetLastError();
            if ((err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) && attempt < 100)
                continue;
            give_up(windowsError(err));
        }
        const FileHandle file(h);
        tmp.created = true;
        const char* data = bytes.data();
        std::size_t left = bytes.size();
        while (left) {
            DWORD n = 0;
            if (!::WriteFile(h, data, DWORD(std::min<std::size_t>(left, std::size_t(1) << 30)), &n, nullptr) || n == 0)
                give_up(windowsError(::GetLastError()));
            data += n;
            left -= n;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!::GetFileInformationByHandle(h, &info))
            give_up(windowsError(::GetLastError()));
        tmp.id = {std::uint64_t(info.dwVolumeSerialNumber),
                  std::uint64_t(info.nFileIndexHigh) << 32 | info.nFileIndexLow};
#else
        if (kindAt(in, tmp.name) != Kind::None) {
            if (attempt < 100)
                continue;
            give_up("no free temporary name");
        }
        const fs::path at = in / tmp.name;
        tmp.created = true;
        std::ofstream out(at, std::ios::binary);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        out.close();
        if (!out)
            give_up("write failed");
#endif
        break;
    }
}

} // namespace

// ---- .cells ----

namespace {

// What a cluster table of `bytes` bytes could hold at most, counted before
// it is decoded: every code point takes four bytes, so no more than a
// quarter of them (PLAN §16). A writer checks the same count, so whatever
// it writes a reader takes.
std::size_t tableBound(std::size_t bytes) { return bytes / 4; }

bool sameAsLead(const Cell& lead, const Cell& c) {
    return c.fg == lead.fg && c.bg == lead.bg && c.attrs == lead.attrs && c.transparent == lead.transparent;
}

std::string cellName(int x, int y) { return std::to_string(x) + "," + std::to_string(y); }

// `data` in a zstd frame of raw blocks (RFC 8878): the magic, a header
// descriptor saying a single segment and an 8-byte content size, that size,
// then the bytes in blocks of at most 128 KiB, each after its 3-byte header
// (bit 0 last, bits 1-2 type 0, raw, bits 3-23 size). No checksum. One empty
// last block for no bytes.
std::string rawZstdFrame(std::string_view data) {
    constexpr std::size_t kMaxBlock = std::size_t(128) * 1024;
    std::string out;
    out.reserve(4 + 1 + 8 + data.size() + 3 * (data.size() / kMaxBlock + 1));
    put32(out, 0xFD2FB528u);
    out += char(0xE0);  // FCS field 8 bytes (3 << 6), single segment (1 << 5)
    put32(out, std::uint32_t(data.size() & 0xFFFFFFFFu));
    put32(out, std::uint32_t(std::uint64_t(data.size()) >> 32));
    std::size_t at = 0;
    do {
        const std::size_t n = std::min(kMaxBlock, data.size() - at);
        const bool last = at + n == data.size();
        const std::uint32_t header = std::uint32_t(n) << 3 | (last ? 1u : 0u);
        out += char(header & 0xFF);
        out += char((header >> 8) & 0xFF);
        out += char((header >> 16) & 0xFF);
        out.append(data.substr(at, n));
        at += n;
    } while (at < data.size());
    return out;
}

} // namespace

std::string encodeCells(const Canvas& cells, CellsFrame frame) {
    const std::uint32_t w = std::uint32_t(cells.width()), h = std::uint32_t(cells.height());
    if (w > kMaxSide || h > kMaxSide || std::size_t(w) * h > kMaxLayerCells)
        fail("a layer of " + std::to_string(w) + "x" + std::to_string(h) + " cells is over the limits");
    std::string raw;
    raw.reserve(std::size_t(w) * h * kCellSize);
    bool wide = false;  // a continuation or a cluster: version 2
    std::unordered_map<std::uint32_t, std::uint32_t> index;  // a cluster's bits, its table entry
    std::string table;
    std::uint32_t entries = 0;
    for (int y = 0; y < cells.height(); ++y)
        for (int x = 0; x < cells.width(); ++x) {
            const Cell& c = cells.at(x, y);
            std::uint32_t field = 0;
            std::uint8_t flags = c.transparent ? kFlagTransparent : 0;
            if (const std::optional<char32_t> cp = c.ch.codePoint()) {
                field = std::uint32_t(*cp);
            } else if (c.ch.isContinuation()) {
                if (x == 0 || cells.at(x - 1, y).ch.isContinuation())
                    fail("cell " + cellName(x, y) + " is the right half of a wide glyph with no left half");
                const Cell& lead = cells.at(x - 1, y);
                if (!sameAsLead(lead, c) || c.dithered != lead.dithered)
                    fail("cell " + cellName(x, y) + ", the right half of a wide glyph, differs from its left half");
                flags |= kFlagContinuation;
                wide = true;
            } else {
                const GlyphCodePoints cps = codePoints(c.ch);
                if (cps.size < 2 || cps.size > kMaxClusterCodePoints)
                    fail("cell " + cellName(x, y) + " holds a cluster of " + std::to_string(cps.size) + " code points");
                const auto [it, added] = index.try_emplace(c.ch.bits(), entries);
                if (added) {
                    table += char(cps.size);
                    for (char32_t cp : cps)
                        put32(table, std::uint32_t(cp));
                    ++entries;
                }
                field = it->second;
                flags |= kFlagCluster;
                wide = true;
            }
            put32(raw, field);
            putColour(raw, c.fg);
            putColour(raw, c.bg);
            raw += char(c.attrs);
            raw += char(flags);
        }
    if (wide) {
        put32(raw, entries);
        if (tableBound(4 + table.size()) > kMaxTableCodePoints)
            fail("a layer's clusters are over " + std::to_string(kMaxTableCodePoints) + " code points");
        raw += table;
    }
    std::string out(kMagic, 4);
    put16(out, wide ? kWideCellsVersion : kCellsVersion);
    put16(out, 0);
    put32(out, w);
    put32(out, h);
    if (frame == CellsFrame::Raw)
        return out + rawZstdFrame(raw);
    std::string compressed(ZSTD_compressBound(raw.size()), '\0');
    const std::size_t n = ZSTD_compress(compressed.data(), compressed.size(), raw.data(), raw.size(), kZstdLevel);
    if (ZSTD_isError(n))
        fail(std::string("can't compress layer cells: ") + ZSTD_getErrorName(n));
    compressed.resize(n);
    return out + compressed;
}

namespace {

// The cells a .cells file says it holds, from its header; nothing for one
// decodeCells would refuse before it got that far.
std::optional<std::size_t> cellsCount(std::string_view data) {
    if (data.size() < kHeaderSize || data.substr(0, 4) != std::string_view(kMagic, 4))
        return std::nullopt;
    const auto* p = reinterpret_cast<const unsigned char*>(data.data());
    const std::uint32_t w = get32(p + 8), h = get32(p + 12);
    if (w > kMaxSide || h > kMaxSide || std::size_t(w) * h > kMaxLayerCells)
        return std::nullopt;
    return std::size_t(w) * h;
}

// The code points a version 2 .cells file's cluster table could hold, from
// its header and the size its frame declares (tableBound); 0 for any other
// file, or one decodeCells would refuse before it got that far.
std::size_t cellsTableCodePoints(std::string_view data) {
    const auto count = cellsCount(data);
    if (!count || cellsVersion(data) != kWideCellsVersion)
        return 0;
    const std::string_view frame = data.substr(kHeaderSize);
    const unsigned long long content = ZSTD_getFrameContentSize(frame.data(), frame.size());
    if (content == ZSTD_CONTENTSIZE_UNKNOWN || content == ZSTD_CONTENTSIZE_ERROR || content < *count * kCellSize)
        return 0;
    const unsigned long long rest = content - *count * kCellSize;
    return rest > kMaxEntryBytes ? tableBound(kMaxEntryBytes) : tableBound(std::size_t(rest));
}

void checkCells(std::size_t layers, std::size_t cells) {
    if (layers > kMaxLayers)
        fail("the project has over " + std::to_string(kMaxLayers) + " layers");
    if (cells > kMaxTotalCells)
        fail("the project's layers hold over " + std::to_string(kMaxTotalCells) + " cells");
}

void checkTableCodePoints(std::size_t codePoints) {
    if (codePoints > kMaxTableCodePoints)
        fail("the project's layers hold clusters of over " + std::to_string(kMaxTableCodePoints) + " code points");
}

Canvas readCells(std::string_view data, PendingClusters& pending, int* stray) {
    pending = {};
    if (data.size() < kHeaderSize || data.substr(0, 4) != std::string_view(kMagic, 4))
        fail("layer cells: not a .cells file");
    const auto* p = reinterpret_cast<const unsigned char*>(data.data());
    const std::uint16_t version = get16(p + 4);
    if (version != kCellsVersion && version != kWideCellsVersion)
        fail("layer cells: format version " + std::to_string(version) + ", this build reads " +
             std::to_string(kCellsVersion) + " and " + std::to_string(kWideCellsVersion));
    const bool wide = version == kWideCellsVersion;
    if (get16(p + 6) != 0)
        fail("layer cells: the reserved header field is set");
    const std::uint32_t w = get32(p + 8), h = get32(p + 12);
    if (w > kMaxSide || h > kMaxSide || std::size_t(w) * h > kMaxLayerCells)
        fail("layer cells: " + std::to_string(w) + "x" + std::to_string(h) + " is over the limits");
    const std::size_t count = std::size_t(w) * h, expected = count * kCellSize;
    const std::string_view frame = data.substr(kHeaderSize);
    const std::size_t frameSize = ZSTD_findFrameCompressedSize(frame.data(), frame.size());
    if (ZSTD_isError(frameSize))
        fail(std::string("layer cells: the cells are damaged or cut short (") + ZSTD_getErrorName(frameSize) + ")");
    if (frameSize != frame.size())
        fail("layer cells: bytes after the cells");
    const unsigned long long content = ZSTD_getFrameContentSize(frame.data(), frame.size());
    if (content == ZSTD_CONTENTSIZE_UNKNOWN || content == ZSTD_CONTENTSIZE_ERROR)
        fail("layer cells: the frame doesn't say its size");
    if (!wide && content != expected)
        fail("layer cells: the frame holds " + std::to_string(content / kCellSize) + " cells, the header says " +
             std::to_string(count));
    if (wide) {
        if (content < expected + 4)
            fail("layer cells: the frame holds " + std::to_string(content / kCellSize) +
                 " cells and no cluster table, the header says " + std::to_string(count));
        if (content - expected > kMaxEntryBytes || tableBound(std::size_t(content - expected)) > kMaxTableCodePoints)
            fail("layer cells: the cluster table could hold over " + std::to_string(kMaxTableCodePoints) +
                 " code points");
    }
    std::string raw(std::size_t(content), '\0');
    const std::size_t got = ZSTD_decompress(raw.data(), raw.size(), frame.data(), frame.size());
    if (ZSTD_isError(got))
        fail(std::string("layer cells: the cells are damaged or cut short (") + ZSTD_getErrorName(got) + ")");
    if (got != raw.size())
        fail("layer cells: the frame is short");

    // the cluster table, checked whole, held flat: an entry costs its code
    // points and one offset, not a vector of its own
    std::size_t tableSize = 0;
    if (wide) {
        const auto* t = reinterpret_cast<const unsigned char*>(raw.data()) + expected;
        const auto* end = reinterpret_cast<const unsigned char*>(raw.data()) + raw.size();
        const std::uint32_t entries = get32(t);
        t += 4;
        // an entry takes at least 9 bytes, so the table's own size bounds both
        const std::size_t bytes = std::size_t(end - t);
        pending.starts.reserve(std::min<std::size_t>(entries, bytes / 9) + 1);
        pending.cps.reserve(bytes / 4);
        pending.starts.push_back(0);
        for (std::uint32_t e = 0; e < entries; ++e) {
            if (t == end)
                fail("layer cells: the cluster table is short");
            const unsigned n = *t++;
            if (n < 2 || n > kMaxClusterCodePoints)
                fail("layer cells: cluster " + std::to_string(e) + " has " + std::to_string(n) +
                     " code points, not 2 to " + std::to_string(kMaxClusterCodePoints));
            if (std::size_t(end - t) < std::size_t(n) * 4)
                fail("layer cells: the cluster table is short");
            for (unsigned i = 0; i < n; ++i, t += 4) {
                const std::uint32_t cp = get32(t);
                if (cp > 0x10FFFF || !clusterMayHold(char32_t(cp)))
                    fail("layer cells: cluster " + std::to_string(e) + " holds a code point a cluster can't");
                pending.cps.push_back(char32_t(cp));
            }
            pending.starts.push_back(std::uint32_t(pending.cps.size()));
        }
        if (t != end)
            fail("layer cells: bytes after the cluster table");
        tableSize = entries;
        // no two alike: sorted by their code points, then by place, an entry
        // equal to the one before it repeats an earlier one; the first such
        // in the table is named
        const auto entry = [&](std::uint32_t e) {
            return std::u32string_view(pending.cps.data() + pending.starts[e],
                                       pending.starts[e + 1] - pending.starts[e]);
        };
        std::vector<std::uint32_t> order(tableSize);
        for (std::uint32_t e = 0; e < entries; ++e)
            order[e] = e;
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            const auto x = entry(a), y = entry(b);
            return x != y ? x < y : a < b;
        });
        std::optional<std::uint32_t> repeat;
        for (std::size_t k = 1; k < order.size(); ++k)
            if (entry(order[k]) == entry(order[k - 1]) && (!repeat || order[k] < *repeat))
                repeat = order[k];
        if (repeat)
            fail("layer cells: cluster " + std::to_string(*repeat) + " repeats an earlier one");
    }

    Canvas out(static_cast<int>(w), static_cast<int>(h));
    const auto* r = reinterpret_cast<const unsigned char*>(raw.data());
    const std::uint8_t known = wide ? kFlagTransparent | kFlagContinuation | kFlagCluster : kFlagTransparent;
    std::uint32_t nextEntry = 0;  // the entry a new cluster must use
    bool any = false;  // a continuation or a cluster
    for (std::size_t i = 0; i < count; ++i, r += kCellSize) {
        const std::uint32_t field = get32(r);
        const std::uint8_t flags = r[13];
        if (flags & ~known)
            fail("layer cells: cell " + std::to_string(i) + " has an unknown flag");
        const int x = int(i % w), y = int(i / w);
        Cell& c = out.at(x, y);
        c.fg = getColour(r + 4, i);
        c.bg = getColour(r + 8, i);
        c.attrs = r[12];
        if (stray) {
            // a project before 5.0: no build wrote a bit but blink, so any
            // other is stray (#360)
            if (c.attrs & ~attr::Blink) {
                c.attrs &= attr::Blink;
                ++*stray;
            }
        } else if (c.attrs & ~attr::Known) {
            fail("layer cells: cell " + std::to_string(i) + " has an unknown attribute");
        }
        c.transparent = (flags & kFlagTransparent) != 0;
        if ((flags & kFlagContinuation) && (flags & kFlagCluster))
            fail("layer cells: cell " + std::to_string(i) + " is both a continuation and a cluster");
        if (flags & kFlagContinuation) {
            if (field != 0)
                fail("layer cells: cell " + std::to_string(i) + ", a continuation, has a code point");
            if (x == 0 || out.at(x - 1, y).ch.isContinuation())
                fail("layer cells: cell " + std::to_string(i) + ", a continuation, has no lead to its left");
            if (!sameAsLead(out.at(x - 1, y), c))
                fail("layer cells: cell " + std::to_string(i) + ", a continuation, differs from its lead");
            c.ch = Glyph::continuation();
            any = true;
        } else if (flags & kFlagCluster) {
            if (field >= tableSize)
                fail("layer cells: cell " + std::to_string(i) + " uses cluster " + std::to_string(field) +
                     " of " + std::to_string(tableSize));
            if (field > nextEntry)
                fail("layer cells: cell " + std::to_string(i) + " uses cluster " + std::to_string(field) +
                     " before cluster " + std::to_string(nextEntry));
            if (field == nextEntry)
                ++nextEntry;
            c.ch = U'\uFFFD';  // until internClusters
            pending.uses.emplace_back(std::uint32_t(i), field);
            any = true;
        } else {
            if (field > 0x10FFFF || (field >= 0xD800 && field <= 0xDFFF))
                fail("layer cells: cell " + std::to_string(i) + " is not a Unicode character");
            c.ch = char32_t(field);
        }
    }
    if (wide && nextEntry != tableSize)
        fail("layer cells: cluster " + std::to_string(nextEntry) + " is never used");
    if (wide && !any)
        fail("layer cells: format version 2 with no wide glyph or cluster");
    return out;
}

void internClusters(const PendingClusters& pending, Canvas& cells) {
    if (pending.starts.empty())
        return;
    // never the pool's lossy cap, which a project's clusters don't count
    // against
    std::vector<Glyph> glyphs;
    glyphs.reserve(pending.starts.size() - 1);
    for (std::size_t e = 0; e + 1 < pending.starts.size(); ++e) {
        std::optional<Glyph> g;
        try {
            g = clusterPool().intern(std::span(pending.cps.data() + pending.starts[e],
                                               pending.starts[e + 1] - pending.starts[e]),
                                     PoolCap::Uncapped);
        } catch (const std::invalid_argument& err) {
            fail(std::string("layer cells: cluster ") + std::to_string(e) + ": " + err.what());
        }
        if (!g)
            fail("layer cells: no room for the layer's clusters");
        glyphs.push_back(*g);
    }
    const auto w = std::uint32_t(cells.width());
    for (const auto& [i, e] : pending.uses)
        cells.at(int(i % w), int(i / w)).ch = glyphs[e];
}

} // namespace

Canvas decodeCells(std::string_view data) {
    PendingClusters pending;
    Canvas out = readCells(data, pending);
    internClusters(pending, out);
    return out;
}

// ---- projects ----

namespace {

// The manifest's "palette" (Project::palette).
QJsonValue paletteJson(const std::optional<Palette>& palette) {
    if (!palette || *palette == kPalette)
        return QStringLiteral("cga");
    QJsonArray a;
    for (const Rgb& c : *palette)
        a.append(QString::asprintf("#%02x%02x%02x", c.r, c.g, c.b));
    return a;
}

std::optional<Palette> paletteFromJson(const QJsonValue& v) {
    if (v.isString()) {
        if (v.toString() != QLatin1String("cga"))
            fail("manifest.json: palette \"" + utf8(v.toString()) + "\": this build has only cga or a list of colours");
        return std::nullopt;
    }
    const QJsonArray a = v.toArray();
    if (!v.isArray() || a.size() != 16)
        fail("manifest.json: \"palette\" is not \"cga\" or a list of 16 colours");
    Palette p{};
    for (qsizetype i = 0; i < 16; ++i) {
        const QString s = a[i].toString();
        bool ok = s.size() == 7 && s[0] == QLatin1Char('#');
        const uint rgb = ok ? s.mid(1).toUInt(&ok, 16) : 0;
        for (qsizetype j = 1; ok && j < 7; ++j)  // toUInt takes a sign or spaces
            ok = s[j].unicode() < 0x80 && std::isxdigit(s[j].unicode());
        if (!ok)
            fail("manifest.json: palette colour " + std::to_string(i) + " is not \"#rrggbb\"");
        p[std::size_t(i)] = {std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8), std::uint8_t(rgb)};
    }
    if (p == kPalette)
        return std::nullopt;
    return p;
}

} // namespace

Project fromAnsi(const AnsiDocument& from, Opened* opened) {
    AnsiDocument doc = from;
    const Opened o = openAsEditor(doc);
    if (opened)
        *opened = o;
    Project p;
    p.layers = LayerStack::fromCanvas(doc.canvas);
    p.ice = doc.ice;
    p.ansEncoding = doc.encoding;
    if (customPalette(doc))
        p.palette = doc.palette;
    if (doc.sauce)
        p.sauce = normalSauce(*doc.sauce, doc.canvas.width(), doc.canvas.height(), doc.ice);
    return p;
}

AnsiDocument toAnsi(const Project& project) {
    CompositeOptions o;
    o.ice = project.ice;
    AnsiDocument doc;
    doc.canvas = flatten(project.layers, o);
    doc.ice = project.ice;
    doc.encoding = project.ansEncoding;
    doc.palette = project.palette;
    // as the editor saves a document (Document::encode)
    for (int y = 0; y < doc.canvas.height(); ++y)
        for (int x = 0; x < doc.canvas.width(); ++x)
            if (Cell& c = doc.canvas.at(x, y); !c.transparent)
                c = iceCell(c, project.ice);
    const int w = doc.canvas.width(), h = doc.canvas.height();
    doc.sauce = project.sauce ? normalSauce(*project.sauce, w, h, project.ice) : [&] {
        Sauce s = Sauce::fresh(w, h);
        s.setIce(project.ice);
        return s;
    }();
    return doc;
}

AnsiOutput takeSnapshot(Project& project, std::optional<TextEncoding> encoding) {
    int last = 0;
    for (const Snapshot& s : project.snapshots)
        last = std::max(last, s.round);
    if (last >= 999999999)
        fail("no rounds left after r" + std::to_string(last));
    AnsiOutput out = writeAnsi(toAnsi(project), encoding.value_or(project.ansEncoding));
    project.snapshots.push_back({last + 1, out.bytes});
    return out;
}

bool samePath(std::string_view a, std::string_view b) { return foldedPath(a) == foldedPath(b); }

bool safeEntryPath(std::string_view path) {
    if (path.empty() || path.size() > kMaxPathBytes)
        return false;
    for (char c : path)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '\\' || c == ':')
            return false;
    for (std::string_view p : parts(path))
        if (p.empty() || p == "." || p == ".." || p[0] == '.' || p.size() > kMaxNameBytes)
            return false;
    return true;
}

Entries encode(const Project& project, CellsFrame cellsFrame) {
    const LayerStack& stack = project.layers;
    if (stack.width() < 1 || stack.width() > kMaxColumns || stack.height() < 1 || stack.height() > kMaxRows)
        fail("a canvas of " + std::to_string(stack.width()) + "x" + std::to_string(stack.height()) +
             " is over the limits");
    if (project.ircBudget.profile.empty() || !irc::validBudget(project.ircBudget.bytes))
        fail("an IRC budget of " + std::to_string(project.ircBudget.bytes) + " bytes is out of range");
    std::size_t cells = 0;
    for (const Layer& l : stack.layers())
        cells += std::size_t(l.width()) * std::size_t(l.height());
    checkCells(stack.size(), cells);
    if (project.sauce)
        checkSauce(*project.sauce);
    checkCount(project.files.size());
    Entries out;
    std::size_t fonts = 0;  // distinct font files written
    for (const auto& [path, bytes] : project.files) {
        if (!safeEntryPath(path))
            fail("\"" + path + "\" is not a path a project can hold");
        if (ownedPath(path))
            fail("\"" + path + "\" is the project's own file");
        if (bytes.size() > kMaxEntryBytes)  // before it is copied
            fail(path + " is over " + std::to_string(kMaxEntryBytes >> 20) + " MiB");
        out.emplace(path, bytes);
    }

    QJsonArray order;
    bool styled = false;  // a layer whose style a 1.x reader would drop
    bool bigText = false;  // a live big text source (1.4)
    bool rainbow = false;  // a live Big rainbow source (1.6, 2.2)
    bool referenced = false;  // a reference layer with a picture (1.5, 2.1)
    bool dithered = false;  // a layer with dither marks (1.7, 2.3)
    bool glowLit = false;  // a live text layer's Glow whose brightness isn't its width (1.8, 2.4)
    bool glowCells = false;  // any Glow on a cells or pixels layer (3.0)
    bool wide = false;  // a layer with a wide pair or a cluster (4.0)
    bool formatted = false;  // a layer with bold, italic or underline (5.0)
    std::size_t tableCodePoints = 0;  // what a reader counts the layers' cluster tables at
    std::set<std::string> writtenReferences;
    for (const Layer& l : stack.layers()) {
        order.append(qint64(l.props.id));
        if (l.props.text) {
            bigText = bigText || l.props.text->bigStyle != BigTextStyle::None;
            rainbow = rainbow || l.props.text->bigStyle == BigTextStyle::Rainbow;
            const std::string what = layerPath(l.props.id, false);
            if (l.props.kind != LayerKind::Text)
                fail(what + ": a " + std::string(layerKindName(l.props.kind)) + " layer has a text source");
            if (const auto problem = textSourceProblem(*l.props.text, {&project.fonts, nullptr}))
                fail(what + " " + sourceKey(*l.props.text) + ": " + *problem);
            // each font file the layers use, once
            if (l.props.text->face.kind == FaceRef::Kind::Tdf) {
                const FontFilePtr font = project.fonts.file(l.props.text->face.file);
                if (font->bytes.size() > kMaxTdfBytes)  // before it is copied
                    fail(fontPath(font->sha256) + " is over " + std::to_string(kMaxTdfBytes >> 20) + " MiB");
                if (out.emplace(fontPath(font->sha256), font->bytes).second && ++fonts > kMaxFontFiles)
                    fail("the project's text layers use over " + std::to_string(kMaxFontFiles) + " font files");
            }
        }
        if (const auto problem = layerStyleProblem(l.props, {&project.fonts, nullptr}))
            fail(layerPath(l.props.id, false) + ": " + *problem);
        styled = styled || (l.props.style && !l.props.text);
        dithered = dithered || ditherMarks(l.cells).has_value();
        // the compositor draws a cells or pixels layer's Glow, and draws a
        // counter differently from a 2.x reader whatever the brightness;
        // live text's saved cells already show it
        if (l.props.style)
            for (const Effect& e : l.props.style->effects)  // switched off too
                if (const auto* g = std::get_if<GlowEffect>(&e.settings)) {
                    glowCells = glowCells || !l.props.text;
                    glowLit = glowLit || g->brightness != g->width;
                }
        if (const auto problem = referenceProblem(l.props))
            fail(layerPath(l.props.id, false) + ": " + *problem);
        if (l.props.reference) {
            referenced = true;
            const std::string path = referencePath(*l.props.reference);
            // Reference layers own their paths, including a path previously
            // kept as an opaque file. Copy each picture only once per save.
            if (writtenReferences.insert(path).second)
                out.insert_or_assign(path, *l.props.reference->bytes);
        }
        const std::string json = toJson(layerJson(l));
        checkJsonSize(layerPath(l.props.id, false), json.size());
        out[layerPath(l.props.id, false)] = json;
        std::string& cellsEntry = out[layerPath(l.props.id, true)] = encodeCells(l.cells, cellsFrame);
        formatted = formatted || hasFormatting(l.cells);
        if (cellsVersion(cellsEntry) == kWideCellsVersion) {
            wide = true;
            tableCodePoints += cellsTableCodePoints(cellsEntry);
        }
    }
    checkTableCodePoints(tableCodePoints);
    QJsonObject manifest{
        {"format", "blockwright"},
        {"version", qstr(formatted ? std::to_string(kFormattingFormatMajor) + "." + std::to_string(kFormattingFormatMinor)
                         : wide        ? std::to_string(kWideFormatMajor) + "." + std::to_string(kWideFormatMinor)
                         : glowCells ? std::to_string(kGlowCellsFormatMajor) + "." + std::to_string(kGlowCellsFormatMinor)
                         : styled  ? std::to_string(kStyledFormatMajor) + "." +
                                      std::to_string(glowLit      ? kGlowStyledFormatMinor
                                                     : dithered   ? kDitherStyledFormatMinor
                                                     : rainbow    ? kRainbowStyledFormatMinor
                                                     : referenced ? kReferenceStyledFormatMinor
                                                                  : kStyledFormatMinor)
                                : std::to_string(kFormatMajor) + "." +
                                      std::to_string(glowLit      ? kGlowFormatMinor
                                                     : dithered   ? kDitherFormatMinor
                                                     : rainbow    ? kRainbowFormatMinor
                                                     : referenced ? kReferenceFormatMinor
                                                     : bigText  ? kBigTextFormatMinor
                                                                : kFormatMinor))},
        {"width", stack.width()},
        {"height", stack.height()},
        {"palette", paletteJson(project.palette)},
        {"ice", project.ice},
        {"ircBudget", QJsonObject{{"profile", qstr(project.ircBudget.profile)},
                                  {"bytes", qint64(project.ircBudget.bytes)}}},
        {"sauce", project.sauce ? QJsonValue(sauceJson(*project.sauce)) : QJsonValue(QJsonValue::Null)},
        {"layers", order},
        {"nextLayerId", qint64(stack.nextId())},
    };
    // Only when it isn't CP437, so a CP437 project's manifest is what it
    // was before the key.
    if (project.ansEncoding == TextEncoding::Utf8)
        manifest.insert("ansEncoding", "utf-8");
    // Likewise only for IRC or Micron, so an ANSI project's manifest is
    // what it was.
    if (project.target != Target::Ansi)
        manifest.insert("target", QString::fromLatin1(targetName(project.target).data()));
    // Likewise only for 16, so a 99-colour project's manifest is what it was.
    if (project.ircColours == IrcColours::Mirc16)
        manifest.insert("ircColours", 16);
    // Likewise only away from the default light, so a project lit from the
    // north-west has the manifest it had before the key (#545).
    if (project.light != kDefaultLight)
        manifest.insert("light", QString::fromLatin1(compassPointName(project.light).data()));
    out["manifest.json"] = toJson(manifest);
    checkJsonSize("manifest.json", out["manifest.json"].size());
    if (!project.notes.empty())
        out["notes.md"] = project.notes;
    std::set<int> rounds;
    for (const Snapshot& s : project.snapshots) {
        if (s.round < 1 || s.round > 999999999 || !rounds.insert(s.round).second)
            fail("snapshot round " + std::to_string(s.round) + " is out of range or repeated");
        out[snapshotPath(s.round)] = s.ans;
    }
    // what decode refuses, refused before anything is written
    checkEntries(out);
    checkPaths(out);
    return out;
}

Project decode(const Entries& entries, ReadNotes* notes) {
    ReadNotes local;
    ReadNotes& n = notes ? *notes : local;
    n = {};
    checkEntries(entries);
    checkPaths(entries);
    const auto manifestIt = entries.find("manifest.json");
    if (manifestIt == entries.end())
        fail("not a project: no manifest.json");
    const Reader m(parseObject(manifestIt->second, "manifest.json"), "manifest.json");
    if (m.string("format") != "blockwright")
        fail("manifest.json: not a blockwright project");
    const std::string version = m.string("version");
    const int major = parseVersion(version).first;
    if (major != kFormatMajor && major != kStyledFormatMajor && major != kGlowCellsFormatMajor &&
        major != kWideFormatMajor && major != kFormattingFormatMajor)
        fail("a project in format " + version + ": this build reads " + std::to_string(kFormatMajor) + ".x, " +
             std::to_string(kStyledFormatMajor) + ".x, " + std::to_string(kGlowCellsFormatMajor) + ".x, " +
             std::to_string(kWideFormatMajor) + ".x and " + std::to_string(kFormattingFormatMajor) + ".x");

    Project p;
    const int w = int(m.integer("width", 1, kMaxColumns));
    const int h = int(m.integer("height", 1, kMaxRows));
    p.palette = paletteFromJson(m.value("palette"));
    p.ice = m.boolean("ice");
    {
        const Reader b(m.object("ircBudget"), "manifest.json ircBudget");
        p.ircBudget.profile = b.string("profile");
        if (p.ircBudget.profile.empty())
            fail("manifest.json: the IRC budget has no profile");
        p.ircBudget.bytes = std::size_t(b.integer("bytes", std::int64_t(irc::kMinBudget), std::int64_t(irc::kMaxBudget)));
    }
    // A save preference, not art: a value this build doesn't know (a later
    // one's) is CP437, as a project with no key is, not a refusal (PLAN §6).
    if (m.has("ansEncoding") && m.string("ansEncoding") == "utf-8")
        p.ansEncoding = TextEncoding::Utf8;
    // The same for the target (#350): "irc" or "micron" (PLAN §17), else
    // ANSI ("ansi", or a later build's value); a value that isn't a string is
    // refused.
    if (m.has("target")) {
        const std::string t = m.string("target");
        if (t == "irc")
            p.target = Target::Irc;
        else if (t == "micron")
            p.target = Target::Micron;
    }
    // And for the IRC colours (#496): 16, else 99 (99, or a later build's
    // number); a value that isn't a number is refused.
    if (m.has("ircColours")) {
        const QJsonValue v = m.value("ircColours");
        if (!v.isDouble())
            fail("manifest.json: \"ircColours\" is not a number");
        if (v.toDouble() == 16)
            p.ircColours = IrcColours::Mirc16;
    }
    // And for the light (#545): a compass point name, else the default (a
    // later build's name); a value that isn't a string is refused.
    if (m.has("light")) {
        if (const auto c = compassPointFromName(m.string("light")))
            p.light = *c;
    }
    if (const QJsonValue s = m.value("sauce"); !s.isNull()) {
        if (!s.isObject())
            fail("manifest.json: \"sauce\" is not an object or null");
        Sauce sauce = sauceFromJson(Reader(s.toObject(), "manifest.json sauce"));
        p.sauce = normalSauce(sauce, w, h, p.ice);
    }

    // the font copies, counted, then each checked against its name, before
    // the layers that use them
    if (std::size_t(std::count_if(entries.begin(), entries.end(),
                                  [](const auto& e) { return fontFile(e.first).has_value(); })) > kMaxFontFiles)
        fail("the project holds over " + std::to_string(kMaxFontFiles) + " font files");
    for (const auto& [path, bytes] : entries) {
        const auto sha = fontFile(path);
        if (!sha)
            continue;
        if (bytes.size() > kMaxTdfBytes)
            fail(path + " is over " + std::to_string(kMaxTdfBytes >> 20) + " MiB");
        if (sha256Hex(bytes) != *sha)
            fail(path + ": its bytes hash to " + sha256Hex(bytes) + ", not its name");
        try {
            p.fonts.add(loadFontFile(bytes));
        } catch (const TdfError& e) {
            fail(path + ": " + e.what());
        }
    }

    p.layers = LayerStack(w, h);
    // the cells every layer will hold, from the .cells headers, before any
    // is decoded
    const QJsonArray layers = m.array("layers");
    checkCells(std::size_t(layers.size()), 0);
    std::size_t cells = 0, tableCodePoints = 0;
    for (const QJsonValue& v : layers) {
        const auto c = entries.find(layerPath(LayerId(m.integerOf(v, "layers", 1, UINT32_MAX)), true));
        if (c != entries.end()) {
            cells += cellsCount(c->second).value_or(0);
            tableCodePoints += cellsTableCodePoints(c->second);
        }
    }
    checkCells(std::size_t(layers.size()), cells);
    // and the code points their cluster tables could hold (PLAN §16)
    checkTableCodePoints(tableCodePoints);
    std::set<LayerId> listed;
    ReadRefs refs;  // the refs/ files reference layers hold
    std::vector<std::pair<LayerId, PendingClusters>> clusters;  // interned once everything has passed
    for (const QJsonValue& v : layers) {
        const LayerId id = LayerId(m.integerOf(v, "layers", 1, UINT32_MAX));
        if (!listed.insert(id).second)
            fail("manifest.json lists layer " + std::to_string(id) + " twice");
        const auto json = entries.find(layerPath(id, false));
        const auto cells = entries.find(layerPath(id, true));
        if (json == entries.end() || cells == entries.end())
            fail("layer " + std::to_string(id) + " has no " + layerPath(id, json != entries.end()));
        PendingClusters pending;
        p.layers.add(layerFromEntries(id, json->second, cells->second, major, p.fonts, entries, refs, pending, n));
        if (!pending.empty())
            clusters.emplace_back(id, std::move(pending));
    }
    const LayerId next = LayerId(m.integer("nextLayerId", 0, UINT32_MAX));
    if (next != 0 && !listed.empty() && next <= *listed.rbegin())
        fail("manifest.json: nextLayerId " + std::to_string(next) + " is not past every layer id");
    p.layers.reserveIds(next);

    for (const auto& [path, bytes] : entries) {
        if (path == "manifest.json")
            continue;
        if (path == "notes.md") {
            p.notes = bytes;
        } else if (const auto lf = layerFile(path)) {
            if (!listed.count(lf->first))
                fail(path + " is a layer manifest.json doesn't list");
        } else if (const auto round = snapshotFile(path)) {
            p.snapshots.push_back({*round, bytes});
        } else if (fontFile(path) || refs.count(path)) {
            // read above
        } else {
            p.files.emplace(path, bytes);
        }
    }
    std::sort(p.snapshots.begin(), p.snapshots.end(),
              [](const Snapshot& a, const Snapshot& b) { return a.round < b.round; });
    // every check passed: only now the clusters into the process-wide pool,
    // which never frees, so a refused project leaves nothing there (PLAN §16)
    for (auto& [id, pending] : clusters) {
        try {
            internClusters(pending, p.layers.find(id)->cells);
        } catch (const ProjectError& e) {
            fail(layerPath(id, true) + ": " + e.what());
        }
        pending = {};
    }
    return p;
}

bool isProjectInput(const fs::path& path) {
    if (isProject(path))
        return true;
    std::error_code ec;
    if (fs::is_directory(path, ec))
        return false;
    std::string ext = path.extension().string();
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".bwp";
}

bool isProject(const fs::path& path) {
    std::error_code ec;
    if (fs::is_directory(path, ec))
        return fs::is_regular_file(path / "manifest.json", ec);
    char sig[4] = {};
#if BW_PROJECT_POSIX
    // The first bytes of the file the handle is checked to be: a FIFO or
    // device put at the path is no project, and is never waited on.
    if (testing::directoryStep)
        testing::directoryStep("sniff", path);
    const Descriptor fd(openUnblocked(path));
    struct stat st {};
    if (fd.get() < 0 || ::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    std::size_t got = 0;
    while (got < sizeof sig) {
        const ssize_t n = ::read(fd.get(), sig + got, sizeof sig - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        got += std::size_t(n);
    }
    return got == sizeof sig && std::memcmp(sig, "PK\x03\x04", 4) == 0;
#else
    if (!fs::is_regular_file(path, ec))
        return false;
    std::ifstream in(path, std::ios::binary);
    in.read(sig, 4);
    return in.gcount() == 4 && std::memcmp(sig, "PK\x03\x04", 4) == 0;
#endif
}

Project read(const fs::path& path, ReadNotes* notes) {
    std::error_code ec;
    if (fs::is_directory(path, ec))
        return decode(readDirectory(path), notes);
#if !BW_PROJECT_POSIX
    if (!fs::exists(path, ec))
        fail("doesn't exist");
#endif
    return decode(readZip(path), notes);
}

namespace {

// Discards an archive however a writer leaves, unless it was closed.
struct Discard {
    zip_t* z;
    ~Discard() {
        if (z)
            zip_discard(z);
    }
};

// The entries added to `z` as both zip writers store them: at a fixed time,
// .cells and .png stored, the rest deflated. `abandon` is told the entry it
// failed on, and throws. The entries' bytes must outlive the archive.
template <typename Abandon>
void addEntries(zip_t* z, const Entries& entries, const Abandon& abandon) {
    for (const auto& [name, bytes] : entries) {
        zip_source_t* src = zip_source_buffer(z, bytes.data(), bytes.size(), 0);
        if (!src)
            abandon(name);
        const zip_int64_t i = zip_file_add(z, name.c_str(), src, ZIP_FL_ENC_UTF_8);
        if (i < 0) {
            zip_source_free(src);
            abandon(name);
        }
        const bool stored = name.ends_with(".cells") || name.ends_with(".png");
        if (zip_set_file_compression(z, zip_uint64_t(i), stored ? ZIP_CM_STORE : ZIP_CM_DEFLATE, 0) != 0 ||
            zip_file_set_dostime(z, zip_uint64_t(i), kDosTime, kDosDate, 0) != 0)
            abandon(name);
    }
}

} // namespace

std::optional<std::string> fontCountProblem(const LayerStack& stack, const FaceRef& face, const Layer* replaced) {
    if (face.kind != FaceRef::Kind::Tdf)
        return std::nullopt;
    std::set<std::string> used{face.file};
    for (const Layer& l : stack.layers())
        if (&l != replaced && l.props.text && l.props.text->face.kind == FaceRef::Kind::Tdf)
            used.insert(l.props.text->face.file);
    if (used.size() > kMaxFontFiles)
        return "the text layers would use over " + std::to_string(kMaxFontFiles) +
               " TheDraw font files, more than a project holds";
    return std::nullopt;
}

void writeZip(const Project& project, const fs::path& path) {
    const Entries entries = encode(project);
    std::error_code ec;
    if (fs::is_directory(path, ec))
        fail(path.string() + " is a directory");
    int err = 0;
    zip_t* z = zip_open(zipName(path).c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!z)
        fail("can't write " + path.string() + ": " + zipErrorText(err));
    Discard discard{z};
    const auto abandon = [&](const std::string& what) {
        fail("can't write " + path.string() + ": " + what + ": " + zip_strerror(z));
    };
    addEntries(z, entries, abandon);
    if (zip_close(z) != 0)
        abandon("closing");
    discard.z = nullptr;
}

std::string zipBytes(const Project& project) {
    const Entries entries = encode(project);
    zip_error_t error;
    zip_error_init(&error);
    zip_source_t* mem = zip_source_buffer_create(nullptr, 0, 0, &error);
    if (!mem) {
        const std::string why = zip_error_strerror(&error);
        zip_error_fini(&error);
        fail("can't make a zip in memory: " + why);
    }
    struct Release {
        zip_source_t* s;
        ~Release() { zip_source_free(s); }
    } release{mem};
    zip_t* z = zip_open_from_source(mem, ZIP_CREATE | ZIP_TRUNCATE, &error);
    if (!z) {
        const std::string why = zip_error_strerror(&error);
        zip_error_fini(&error);
        fail("can't make a zip in memory: " + why);
    }
    zip_error_fini(&error);
    // the archive owns the source now; kept past zip_close to read it back
    zip_source_keep(mem);
    Discard discard{z};
    const auto abandon = [&](const std::string& what) {
        fail("can't make a zip in memory: " + what + ": " + zip_strerror(z));
    };
    addEntries(z, entries, abandon);
    if (zip_close(z) != 0)
        abandon("closing");
    discard.z = nullptr;
    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_source_stat(mem, &st) != 0 || !(st.valid & ZIP_STAT_SIZE) || zip_source_open(mem) != 0)
        fail("can't read back a zip made in memory: " + std::string(zip_error_strerror(zip_source_error(mem))));
    std::string bytes(std::size_t(st.size), '\0');
    const zip_int64_t n = zip_source_read(mem, bytes.data(), st.size);
    zip_source_close(mem);
    if (n < 0 || zip_uint64_t(n) != st.size)
        fail("can't read back a zip made in memory");
    return bytes;
}

void writeDirectory(const Project& project, const fs::path& path, CellsFrame cells) {
    const Entries entries = encode(project, cells);
    // an empty path is no directory; `path / name` would write into the
    // working one, past the check that it holds a project
    if (path.empty())
        fail("can't write a project to an empty path");
    // the failure a rollback that left something, and ran out of memory
    // saying what, ends in: made before anything is changed, and thrown as a
    // copy, which allocates nothing
    const ProjectError unnameable("can't write " + path.string() +
                                  ": the save failed, and some of what it changed couldn't be put back as it was "
                                  "and couldn't be named (it ran out of memory)");
    // each file, and the temporary one beside it, as long a path as the
    // system opens
#ifdef _WIN32
    {
        std::error_code ec;
        const fs::path full = fs::absolute(path, ec);
        const std::size_t limit = maxPathChars();
        for (const auto& [name, bytes] : entries)
            if ((full / fs::path(name)).native().size() + kTmpNameBytes >= limit)
                fail("can't write " + (path / fs::path(name)).string() + ": the path is too long");
    }
#elif BW_PROJECT_POSIX
    for (const auto& [name, bytes] : entries)
        if ((path / fs::path(name)).native().size() + kTmpNameBytes >= kMaxSystemPath)
            fail("can't write " + (path / fs::path(name)).string() + ": the path is too long");
#else
    noCheckedOpen("write");
#endif
    std::error_code ec;
    const bool existed = fs::exists(path, ec) || fs::is_symlink(path, ec);
    // the directory there, opened once and looked at through that, so the
    // one found to hold a project is the one the save works in
    std::optional<Folder> found;
    if (existed) {
        if (!fs::is_directory(path, ec))
            fail(path.string() + " is not a directory");
        found.emplace(openRoot(path));
        if (kindAt(*found, "manifest.json") != Kind::File)
            for (const std::string& name : namesIn(*found))
                if (!hiddenPart(name))
                    fail(path.string() + " is not empty and holds no project");
    }
    // Every entry is written to a temporary beside it first, each directory
    // on the way made or found, never a link, and only once all of them are
    // written are they renamed into place, the manifest last. Then each file
    // the project no longer holds is renamed aside to a hidden name, and
    // only once all of them are aside is the save done and are they removed.
    // A failure at any point before that puts the directory back as it found
    // it: the files set aside renamed back, each file a rename replaced given
    // its old bytes again, each one it added removed, the temporaries
    // removed, then every directory the save made, the project's own and its
    // parents included (last made first, so each is empty once what the save
    // put in it is gone; one that isn't, someone else's file in it, stays,
    // and one that was there before, or was put where the save's was, is
    // never the save's). So a failed save
    // over a project leaves the project that was there, and a failed first
    // save isn't refused next time as "not a project". Each directory in the
    // project is held open as the save first reaches it (POSIX), so all of
    // this happens in the directories the save found or made, wherever they
    // are moved and whatever link is put in their place meanwhile.
    std::map<std::string, Folder> folders;  // by path in the project; "" is the project's
    // how a rollback's step on a record failed, kept in the record, so
    // taking the step allocates nothing and every step is taken before any
    // failure is named
    struct Undo {
        std::error_code error;
        std::exception_ptr failure;  // what it threw, if it threw
        bool twice = false;          // a file left under both names
        explicit operator bool() const { return error || failure; }
    };
    struct Made {
        const Folder* in;
        std::string name;
        // as made, so one put in its place later is never taken for it;
        // nothing if looking at it failed, when it is removed only if empty
        std::optional<FileId> id;
        bool made = false;  // whether the save made it (else it is never removed)
        Undo undo = {};
    };
    // makes the directory `name` in `in` if nothing is there, recorded in
    // `into` before it is made, so it is the save's from the moment it is,
    // with nothing that can fail between, then known by its identity;
    // whether it made it
    const auto make = [](std::vector<Made>& into, const Folder& in, const std::string& name) {
        into.push_back({&in, name, std::nullopt});
        Made& d = into.back();
        if (!makeFolder(in, name)) {
            into.pop_back();
            return false;
        }
        d.made = true;
        FileId id;
        if (const int err = folderId(in, name, id))
            fail("can't read " + (in / name).string() + ": " + std::strerror(err));
        d.id = id;
        return true;
    };
    std::deque<Folder> above;  // the directories on the way to the project's, as the save opened them
    std::vector<Made> madeDirs;  // the project's own and its parents, each in the one above it
    std::vector<Made> madeIn;    // inside the project
    // the folder `rel` in the project, opened through the ones on its way
    // (made where `create` says, and nothing is there)
    const auto folder = [&](const std::string& rel, bool create) -> const Folder& {
        const Folder* in = &folders.at("");
        std::string at;
        for (const std::string_view part : parts(rel)) {
            at += (at.empty() ? "" : "/") + std::string(part);
            auto it = folders.find(at);
            if (it == folders.end()) {
                const std::string name(part);
                if (create)
                    make(madeIn, *in, name);
                it = folders.emplace(at, openFolder(*in, name)).first;
            }
            in = &it->second;
        }
        return *in;
    };
    // `name` in the project as the folder holding it and its name there
    const auto split = [](const std::string& name) {
        const std::size_t slash = name.rfind('/');
        return slash == std::string::npos ? std::pair<std::string, std::string>{"", name}
                                          : std::pair{name.substr(0, slash), name.substr(slash + 1)};
    };

    struct Staged {
        const Folder* in = nullptr;
        std::string name;                // in `in`
        Temporary tmp;                   // in `in`
        std::optional<std::string> old;  // the bytes of the file at `name`, if one was there
        Temporary back;                  // the old bytes, written by a rollback; named beforehand
        bool renamed = false;
        Undo undo;
    };
    std::vector<Staged> staged;
    struct Aside {
        const Folder* in;
        std::string name, aside;  // in `in`
        // left under both names by a move aside that couldn't remove the
        // first: only `aside` is the save's
        bool both = false;
        Undo undo = {};
    };
    std::vector<Aside> asides;
    // what the save writes, so the stale scan never takes it for another file
#if BW_PROJECT_POSIX
    std::set<FileId> written;
#endif
    const auto stage = [&](const std::string& name, const std::string& bytes) {
        const auto [dir, file] = split(name);
        Staged s;
        s.in = &folder(dir, true);
        s.name = file;
        // a file is replaced only once its bytes are read, so a failure can
        // give them back; one that can't be read refuses the save. A
        // directory there makes the rename fail, so it is never replaced.
        const Kind kind = kindAt(*s.in, file);
        if (kind == Kind::Link)
            fail((*s.in / file).string() + " is a symbolic link");
        if (kind == Kind::Other)
            fail((*s.in / file).string() + " is not a file");
        if (kind == Kind::File) {
            s.old = readIn(*s.in, file);
            s.back.name = hiddenName("tmp");
        }
        // recorded before its temporary is made, which then can't go
        // unrecorded
        staged.push_back(std::move(s));
        Staged& t = staged.back();
        writeTemporary(*t.in, file, bytes, t.tmp);
#if BW_PROJECT_POSIX
        written.insert(t.tmp.id);
#endif
    };
#if BW_PROJECT_POSIX
    // a descriptor held from before the first file is replaced, which a
    // rollback lets go of first: putting a file back takes one, one at a
    // time, so a save that runs out of them (the scan holds open every
    // directory it looks in) can still put back what it replaced
    std::optional<Folder> spare;
#endif
    // the directory `d` the save made, removed if it is still that one
    // (POSIX: by identity) and empty; why it couldn't be, if it is there
    const auto unmake = [](const Made& d) -> std::error_code {
        if (!d.made)
            return {};
        if (d.id) {
            FileId id;
            if (const int err = folderId(*d.in, d.name, id))
                return err == ENOENT ? std::error_code{} : std::error_code{err, std::generic_category()};
            if (id != *d.id)  // not the one it made
                return {};
        }
        const std::error_code e = removeIn(*d.in, d.name, true);
        return e == std::errc::no_such_file_or_directory ? std::error_code{} : e;
    };
    // what couldn't be put back: named, and how many more couldn't be
    struct Unrestored {
        std::string named;
        std::size_t unnamed = 0;
        bool any() const { return !named.empty() || unnamed; }
    };
    // Every step is taken, whatever the others did, and how one failed is
    // kept in its record; a rollback with nothing failing allocates
    // nothing. Only then is each failure named, a second time if the first
    // runs out of memory, and one that still can't be is counted instead.
    const auto rollBack = [&]() noexcept {
#if BW_PROJECT_POSIX
        spare.reset();
#endif
        const auto take = [](Undo& undo, const auto& step) {
            try {
                step();
            } catch (...) {
                undo.failure = std::current_exception();
            }
        };
        const auto gone = [](std::error_code e) {
            return e == std::errc::no_such_file_or_directory ? std::error_code{} : e;
        };
        for (auto a = asides.rbegin(); a != asides.rend(); ++a)
            take(a->undo, [&] {
                if (a->both) {
                    a->undo.error = gone(removeIn(*a->in, a->aside, false));
                    return;
                }
                const Renamed r = renameFresh(*a->in, a->aside, a->name);
                a->undo.error = r.error;
                a->undo.twice = r.twice;
            });
        for (auto s = staged.rbegin(); s != staged.rend(); ++s)
            take(s->undo, [&] {
                if (!s->renamed) {
                    if (s->tmp.created)
                        s->undo.error = gone(removeIn(*s->in, s->tmp.name, false));
                } else if (s->old) {
                    writeTemporary(*s->in, s->name, *s->old, s->back);
                    s->undo.error = renameIn(*s->in, s->back.name, s->name);
                } else {
                    s->undo.error = gone(removeIn(*s->in, s->name, false));
                }
            });
        for (std::vector<Made>* list : {&madeIn, &madeDirs})
            for (auto d = list->rbegin(); d != list->rend(); ++d)
                take(d->undo, [&] { d->undo.error = unmake(*d); });

        Unrestored out;
        const auto why = [](const Undo& undo) -> std::string {
            if (undo.error)
                return undo.error.message();
            try {
                std::rethrow_exception(undo.failure);
            } catch (const std::exception& e) {
                return e.what();
            } catch (...) {
                return "an unknown error";
            }
        };
        const auto report = [&](const Undo& undo, const auto& line) {
            if (!undo)
                return;
            for (int attempt = 0; attempt < 2; ++attempt)
                try {
                    out.named += (out.named.empty() ? "" : "; ") + line();
                    return;
                } catch (...) {
                }
            ++out.unnamed;
        };
        for (auto a = asides.rbegin(); a != asides.rend(); ++a)
            report(a->undo, [&] {
                if (a->both)
                    return (*a->in / a->aside).string() + ": " + why(a->undo) + " (a second name for " + a->name +
                           " beside it)";
                return (*a->in / a->name).string() + ": " + why(a->undo) + " (it is " + a->aside + " beside it" +
                       (a->undo.twice ? ", and under its own name" : "") + ")";
            });
        for (auto s = staged.rbegin(); s != staged.rend(); ++s)
            report(s->undo, [&] {
                if (!s->renamed)
                    return (*s->in / s->tmp.name).string() + ": " + why(s->undo);
                if (s->old && s->undo.error)  // written beside it, not renamed over it
                    return (*s->in / s->name).string() + ": " + why(s->undo) + " (its old bytes are " + s->back.name +
                           " beside it)";
                if (s->old && s->back.created)  // the write failed, its temporary not removed
                    return (*s->in / s->name).string() + ": " + why(s->undo) + " (some of its old bytes are " +
                           s->back.name + " beside it)";
                return (*s->in / s->name).string() + ": " + why(s->undo);
            });
        for (const std::vector<Made>* list : {&madeIn, &madeDirs})
            for (auto d = list->rbegin(); d != list->rend(); ++d)
                report(d->undo, [&] { return (*d->in / d->name).string() + ": " + why(d->undo) + " (a directory the save made)"; });
        return out;
    };

    // what the project no longer holds, looked for in each directory
    // through the descriptor the save holds on it (POSIX), as what is found
    // is then set aside through it. On a case-insensitive disk an entry may
    // be listed under another spelling, and is the file just written. A disk
    // that folds some other way than foldedPath may list one under a name no
    // entry folds to, so a file that is one the save wrote is kept too: a
    // gap in the folding can only keep a file, never remove one. A link is
    // never a file the save wrote, whatever it points at or its name is (an
    // entry's own, or one that folds to it), so that is asked first.
    std::map<QString, std::string> folded;
    for (const auto& [name, bytes] : entries)
        folded.emplace(foldedPath(name), name);
    // whether `file` in `in`, `name` in the project, is a file the save wrote
    const auto wrote = [&](const Folder& in, const std::string& file, const std::string& name) {
        const auto it = folded.find(foldedPath(name));
#if BW_PROJECT_POSIX
        struct stat st {};
        if (::fstatat(in.fd, file.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode))
            return false;
        if (written.count({std::uint64_t(st.st_dev), std::uint64_t(st.st_ino)}))
            return true;
        if (it == folded.end())
            return false;
        // the file at the entry it folds to, a link there followed
        const auto [dir, entry] = split(it->second);
        struct stat at {};
        return ::fstatat(folder(dir, false).fd, entry.c_str(), &at, 0) == 0 && at.st_dev == st.st_dev &&
               at.st_ino == st.st_ino;
#else
        std::error_code t;
        if (kindAt(in, file) == Kind::Link)
            return false;
        if (it != folded.end() && fs::equivalent(in / file, path / fs::path(it->second), t))
            return true;
        return std::any_of(staged.begin(), staged.end(),
                           [&](const Staged& s) { return fs::equivalent(in / file, *s.in / s.name, t); });
#endif
    };
    struct Found {
        const Folder* in;
        std::string name;  // in `in`
    };
    std::vector<std::string> dirs;  // in the project
    try {
        // `path` and the directories on the way to it, one at a time as
        // spelled, so the save knows which it made: one already there (before
        // the save, or made by someone else meanwhile, or reached through a
        // `..`) is not the save's, and a failure leaves it. Each is made in
        // the one above it as the save holds that open, one the save made is
        // opened without following a link, and the rollback removes each
        // through the one above it, so it removes them from wherever they
        // went and only ever an empty directory.
        if (found) {
            folders.emplace("", std::move(*found));
        } else {
            std::vector<std::string> names;
            for (const fs::path& part : path.relative_path())
                if (!part.empty())
                    names.push_back(part.string());
            above.push_back(openRoot(path.has_root_directory() ? path.root_path() : fs::path(".")));
            above.back().path = path.root_path();
            for (std::size_t i = 0; i < names.size(); ++i) {
                const Folder& in = above.back();
                const bool fresh = make(madeDirs, in, names[i]);
                Folder next = fresh ? openFolder(in, names[i]) : enterFolder(in, names[i]);
                if (i + 1 < names.size())
                    above.push_back(std::move(next));
                else
                    folders.emplace("", std::move(next));
            }
        }
        for (const auto& [name, bytes] : entries)
            if (name != "manifest.json")
                stage(name, bytes);
        stage("manifest.json", entries.at("manifest.json"));
#if BW_PROJECT_POSIX
        Descriptor fd(::dup(folders.at("").fd));
        if (fd.get() < 0)
            fail("can't write " + path.string() + ": " + std::strerror(errno));
        spare.emplace(path, std::move(fd));
#endif
        for (Staged& s : staged) {
            if (const std::error_code e = renameIn(*s.in, s.tmp.name, s.name))
                fail("can't write " + (*s.in / s.name).string() + ": " + e.message());
            s.renamed = true;
            if (testing::directoryStep)
                testing::directoryStep("wrote", *s.in / s.name);
        }

        if (testing::directoryStep)
            testing::directoryStep("scan", path);
        std::vector<Found> stale;
        // `rel` in the project and every directory in it but hidden ones,
        // each listed and looked at through the save's descriptor on it; a
        // hidden name is never the project's, and is left alone
        const std::function<void(const std::string&)> scan = [&](const std::string& rel) {
            const Folder& in = folder(rel, false);
            for (const std::string& file : namesIn(in)) {
                if (hiddenPart(file))
                    continue;
                const std::string name = rel.empty() ? file : rel + "/" + file;
                const Kind kind = kindAt(in, file);
                if (kind == Kind::Directory) {
                    dirs.push_back(name);
                    scan(name);
                } else if (kind == Kind::Link ||
                           (kind != Kind::None && !entries.count(name) && !wrote(in, file, name))) {
                    stale.push_back({&in, file});
                }
            }
        };
        scan("");
        // aside under a hidden name, which a read skips, so that until the
        // save is done each can go back, and once it is none is left under
        // its own name (a layer file the manifest doesn't list would make
        // the project unreadable). Each is recorded in full before it is
        // renamed, the room for the record taken first, so once the rename
        // is done nothing can fail before the rollback knows of it; one left
        // under both names too, whose second name the rollback then removes
        // (or names).
        asides.reserve(stale.size());
        for (const auto& [at, file] : stale) {
            const Folder& in = *at;
            for (int attempt = 0;; ++attempt) {
                Aside next{&in, file, hiddenName("old")};
                const Renamed r = renameFresh(in, file, next.aside);
                if (!r.error || r.twice) {
                    next.both = r.twice;
                    asides.push_back(std::move(next));  // moved into the room reserved: nothing to fail
                }
                if (!r.error)
                    break;
                if (r.twice || r.error != std::errc::file_exists || attempt >= 100)
                    fail("can't remove " + (in / file).string() + ": " + r.error.message());
            }
        }
    } catch (...) {
        // whatever failed, the save is rolled back; a rollback that left
        // anything turns the failure into a ProjectError that names what it
        // was and everything left, and otherwise it goes on as it was
        // (std::bad_alloc stays std::bad_alloc)
        const Unrestored left = rollBack();
        if (!left.any())
            throw;
        try {
            std::string what;
            try {
                throw;
            } catch (const ProjectError& e) {
                what = e.what();
            } catch (const std::exception& e) {
                what = "can't write " + path.string() + ": " + e.what();
            } catch (...) {
                what = "can't write " + path.string() + ": an unknown error";
            }
            if (!left.named.empty())
                what += "; and these couldn't be put back as they were: " + left.named;
            if (left.unnamed)
                what += "; and " + std::to_string(left.unnamed) + (left.named.empty() ? "" : " more") +
                        (left.unnamed == 1 ? " change" : " changes") +
                        " the save made couldn't be put back, and couldn't be named (it ran out of memory)";
            fail(what);
        } catch (const ProjectError&) {
            throw;
        } catch (...) {
            throw unnameable;
        }
    }

    // done: what was set aside goes, then the directories that leaves
    // empty, deepest first so a parent is empty once its children are gone.
    // One that can't go stays, hidden, where a read doesn't look; the save
    // is done whatever fails here, running out of memory included.
    try {
        for (const Aside& a : asides)
            removeIn(*a.in, a.aside, false);
        std::sort(dirs.begin(), dirs.end(), std::greater<>());
        for (const std::string& name : dirs) {
            const auto [dir, file] = split(name);
            try {
                removeIn(folder(dir, false), file, true);
            } catch (const ProjectError&) {
            }
        }
    } catch (...) {
    }
}

std::optional<std::string> layerReferenceProblem(const LayerProperties& props) { return referenceProblem(props); }

} // namespace bw::project
