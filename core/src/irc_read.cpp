#include "blockwright/irc_read.h"

#include "blockwright/cp437.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/width.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <utility>

namespace bw::irc {

namespace {

bool hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// Six hex digits at `i`.
bool hexColour(std::string_view s, std::size_t i) {
    if (i + 6 > s.size())
        return false;
    for (std::size_t k = i; k < i + 6; ++k)
        if (!hex(s[k]))
            return false;
    return true;
}

// A byte decodeLine reads as a code: ^B ^C ^D ^O ^Q ^V ^] ^^ ^_.
bool ircCode(char c) {
    switch (c) {
    case '\x02': case '\x03': case '\x04': case '\x0f': case '\x11':
    case '\x16': case '\x1d': case '\x1e': case '\x1f':
        return true;
    default:
        return false;
    }
}

// `line` without the ^D codes decodeLine doesn't read and without the
// control bytes a client doesn't draw (C0 other than the codes and TAB, and
// DEL); each code a cell can't keep counted in `loss` (on line `n`), each
// control byte, and each byte that isn't UTF-8. It stops once it has written
// `limit` bytes, at the end of a code or a code point, and sets `used` to the
// bytes of `line` read.
std::string scan(std::string_view line, int n, IrcReadLoss& loss, std::size_t limit, std::size_t& used) {
    std::string out;
    out.reserve(std::min(line.size(), limit));
    std::size_t i = 0;
    for (; i < line.size() && out.size() < limit;) {
        const char c = line[i];
        if ((static_cast<unsigned char>(c) < 0x20 && c != '\t' && !ircCode(c)) || c == '\x7f') {
            loss.control.add(n);
            ++i;
            continue;
        }
        if (c == '\x04') {
            // ^D RRGGBB[,RRGGBB], or ^D alone
            ++i;
            if (hexColour(line, i)) {
                i += 6;
                if (i < line.size() && line[i] == ',' && hexColour(line, i + 1))
                    i += 7;
            }
            loss.hexColour.add(n);
            continue;
        }
        if (c == '\x16')
            loss.reverse.add(n);
        else if (c == '\x1e')
            loss.strike.add(n);
        else if (c == '\x11')
            loss.monospace.add(n);
        if (static_cast<unsigned char>(c) < 0x80) {
            out += c;
            ++i;
            continue;
        }
        const std::size_t start = i;
        const std::optional<char32_t> cp = nextUtf8(line, i);
        if (!cp)
            loss.badUtf8.add(n);
        out.append(line.substr(start, i - start));
    }
    used = i;
    return out;
}

Color colourOf(std::uint8_t mirc, bool background) {
    if (mirc == kClientColour)
        return Color::indexed(background ? Black : Grey);
    if (mirc < 16)
        return Color::indexed(paletteOfMirc(mirc));
    const std::uint32_t rgb = kMircRgb[mirc];
    return Color::fromRgb(Rgb{std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8), std::uint8_t(rgb)});
}

// A half block: either way round (the top half's colour as its foreground,
// or the bottom's) it shows the same, and so does the line.
std::optional<char32_t> otherHalf(Glyph g) {
    switch (g.codePointOr(kNoCodePoint)) {
    case U'▀': return U'▄';
    case U'▄': return U'▀';
    case U'▌': return U'▐';
    case U'▐': return U'▌';
    default: return std::nullopt;
    }
}

int losses(const IrcReadLoss& l) {
    return l.reverse.count + l.strike.count + l.monospace.count + l.hexColour.count + l.clipped.count + l.badUtf8.count +
           l.control.count;
}

// One of the eight colours an .ans without iCE can give a background.
bool low(const Color& c) { return c.isIndexed() && c.index < 8; }

void turn(Cell& c) {
    c.ch = Glyph(*otherHalf(c.ch));
    std::swap(c.fg, c.bg);
}

std::size_t common(std::string_view a, std::string_view b) {
    std::size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i])
        ++i;
    return i;
}

// How many lines' encodings a row may try in settle(): a line the encoder
// wrote is found in a few, and one it didn't stops at its first.
constexpr int kSettleTries = 64;

// The bytes of a line scan() first reads: far more than kMaxColumns cells
// need, so a longer line is read again only when its codes and marks fill
// it without reaching the cap.
constexpr std::size_t kScanFirst = 64 * 1024;

// The row's half blocks turned the way an .ans draws them, and then, where
// both ways would do, the way that writes `line` back as it was read.
// Text IRC shows the same either way doesn't say which way a cell was, and
// the encoder, choosing between codes of the same length, keeps to the way
// it was given; a line it wrote reads back to cells that write it again.
// A line that lost something can't be written again (`whole` false): only
// its half blocks are turned. Each encoding takes the row's cells from
// `budget`, the document's; once it can't, the half blocks stay as turned.
void settle(std::vector<Cell>& row, std::string_view line, const std::vector<ShownCell>& shown, bool whole,
            std::size_t& budget) {
    std::vector<std::size_t> either;
    for (std::size_t x = 0; x < row.size(); ++x) {
        Cell& c = row[x];
        if (!otherHalf(c.ch) || (c.attrs & attr::Formatting))
            continue;
        if (!low(c.bg) && low(c.fg))
            turn(c);
        else if (low(c.bg) == low(c.fg))
            either.push_back(x);
    }
    if (!whole || either.empty())
        return;
    const auto encode = [&row, &budget]() -> std::optional<std::string> {
        if (budget < row.size()) {
            budget = 0;
            return std::nullopt;
        }
        budget -= row.size();
        return encodeMircLine(mircRow(row)).text;
    };
    const std::optional<std::string> out = encode();
    // the encoder writes no line of another length for the same cells
    if (!out || out->size() != line.size())
        return;
    std::size_t match = common(*out, line);
    int tries = kSettleTries;
    while (match < line.size() && tries > 0) {
        // the cell the first wrong byte belongs to, and the half blocks
        // nearest it first: a code looks at the cells after it
        std::size_t at = 0;
        while (at + 1 < shown.size() && shown[at].end <= match)
            ++at;
        std::vector<std::size_t> order = either;
        std::stable_sort(order.begin(), order.end(), [at](std::size_t a, std::size_t b) {
            const auto d = [at](std::size_t x) { return x > at ? x - at : at - x; };
            return d(a) < d(b);
        });
        bool better = false;
        for (const std::size_t x : order) {
            if (tries-- <= 0)
                break;
            turn(row[x]);
            const std::optional<std::string> next = encode();
            if (!next) {
                turn(row[x]);
                return;
            }
            const std::size_t m = next->size() == line.size() ? common(*next, line) : 0;
            if (m > match) {
                match = m;
                better = true;
                break;
            }
            turn(row[x]);
        }
        if (!better)
            break;
    }
}

} // namespace

AnsiDocument readIrcText(std::string_view text, const TextReadOptions& opts) {
    AnsiDocument doc;
    doc.encoding = TextEncoding::Utf8;
    doc.ice = true;
    ReadLoss& loss = doc.readLoss;
    IrcReadLoss& irc = loss.irc;

    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);

    std::vector<std::vector<Cell>> rows;
    DecodeOptions decode;
    decode.poolCap = opts.poolCap;
    // one cell past the cap says the line was cut
    decode.maxCells = std::size_t(kMaxColumns) + 1;
    std::size_t budget = opts.settleBudget;
    int n = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        std::string_view line = text.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
        pos = end == std::string_view::npos ? text.size() : end + 1;
        ++n;
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        if (int(rows.size()) >= kMaxRows) {
            irc.rows.add(n);
            continue;
        }
        const int lostBefore = losses(irc);
        const IrcReadLoss before = irc;
        DecodeLoss dl;
        std::vector<ShownCell> shown;
        // Only as much of the line as the cells kept need: a line that
        // reaches the cap within what was scanned is decoded up to it, and
        // the bytes after it (cut) are never copied.
        for (std::size_t limit = kScanFirst;; limit *= 8) {
            irc = before;
            std::size_t used = 0;
            const std::string clean = scan(line, n, irc, limit, used);
            dl = {};
            shown = decodeLine(clean, decode, &dl);
            if (used == line.size() || shown.size() > std::size_t(kMaxColumns))
                break;
        }
        const int y = int(rows.size());
        if (dl.marksDropped) {
            if (!loss.marksDropped) {
                loss.markX = dl.firstDropped;
                loss.markY = y;
            }
            loss.marksDropped += dl.marksDropped;
            loss.markClusters += dl.markClusters;
        }
        loss.poolRefused += dl.poolRefused;

        std::vector<Cell> row;
        row.reserve(std::min<std::size_t>(shown.size(), kMaxColumns));
        bool tab = false;  // a TAB read as spaces: the line won't write again as it was
        for (const ShownCell& s : shown) {
            if (int(row.size()) == kMaxColumns) {
                irc.clipped.add(n);
                // a pair cut in two keeps its lead as a space
                if (s.cell.ch.isContinuation())
                    row.back().ch = U' ';
                break;
            }
            Cell c;
            c.ch = s.cell.ch;
            // decodeLine swapped a reversed cell's codes' colours: the
            // client's own are taken as what they stand for first, so a
            // reversed cell in them shows reversed too
            std::uint8_t fg = s.cell.fg, bg = s.cell.bg;
            if (s.reversed)
                std::swap(fg, bg);
            c.fg = colourOf(fg, false);
            c.bg = colourOf(bg, true);
            c.attrs = s.cell.attrs & attr::Formatting;
            if (s.reversed)
                std::swap(c.fg, c.bg);
            if (c.ch == Glyph(U'\t')) {
                // spaces in its colours up to the next stop of eight, as a
                // terminal and the .ans reader lay a TAB out (kMaxColumns
                // is a stop)
                tab = true;
                c.ch = Glyph(U' ');
                do
                    row.push_back(c);
                while (row.size() % 8);
                continue;
            }
            row.push_back(c);
        }
        settle(row, line, shown, !tab && losses(irc) == lostBefore && !dl.marksDropped && !dl.poolRefused, budget);
        rows.push_back(std::move(row));
    }
    if (opts.settleUsed)
        *opts.settleUsed = opts.settleBudget - budget;
    // a mark past the cap on a lead or a cut line: markX is a cell of the row
    if (loss.marksDropped && loss.markX >= kMaxColumns)
        loss.markX = kMaxColumns - 1;

    std::size_t width = 0;
    for (const auto& r : rows)
        width = std::max(width, r.size());
    const int w = width == 0 ? Canvas::kDefaultWidth : int(width);
    doc.canvas = Canvas(w, std::max<int>(1, int(rows.size())));
    for (std::size_t y = 0; y < rows.size(); ++y)
        for (std::size_t x = 0; x < rows[y].size(); ++x)
            doc.canvas.at(int(x), int(y)) = rows[y][x];
    return doc;
}

std::vector<std::string> readNotes(const ReadLoss& loss) {
    std::vector<std::string> out;
    const auto add = [&](const MicronLoss& l, const std::string& one, const std::string& many) {
        if (!l.count)
            return;
        out.push_back(std::to_string(l.count) + (l.count == 1 ? one : many) +
                      (l.count == 1 ? ", on line " : ", the first on line ") + std::to_string(l.line));
    };
    const IrcReadLoss& r = loss.irc;
    add(r.reverse, " reverse code (^V) read as its colours swapped", " reverse codes (^V) read as their colours swapped");
    add(r.strike, " strikethrough code (^^) dropped", " strikethrough codes (^^) dropped");
    add(r.monospace, " monospace code (^Q) dropped", " monospace codes (^Q) dropped");
    add(r.hexColour, " hex colour code (^D) dropped", " hex colour codes (^D) dropped");
    const std::string cols = std::to_string(kMaxColumns), last = std::to_string(kMaxRows);
    add(r.clipped, " line cut at " + cols + " columns", " lines cut at " + cols + " columns");
    add(r.rows, " line past row " + last + " left out", " lines past row " + last + " left out");
    add(r.badUtf8, " byte that isn't UTF-8 read as U+FFFD", " bytes that aren't UTF-8 read as U+FFFD");
    add(r.control, " control byte dropped", " control bytes dropped");
    return out;
}

bool looksLikeIrcText(std::string_view bytes) {
    if (!std::any_of(bytes.begin(), bytes.end(), ircCode) || bytes.find("\x1b[") != std::string_view::npos)
        return false;
    // UTF-8, as IRC text is: a CP437 .txt whose ♥ or ▲ is a code byte has
    // a byte past 0x7F that isn't
    for (std::size_t i = 0; i < bytes.size();)
        if (static_cast<unsigned char>(bytes[i]) < 0x80)
            ++i;
        else if (!nextUtf8(bytes, i))
            return false;
    return true;
}

bool isIrcTextName(std::string_view path) {
    if (path.size() < 4)
        return false;
    std::string ext(path.substr(path.size() - 4));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == ".txt";
}

} // namespace bw::irc
