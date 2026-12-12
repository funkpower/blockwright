#include "blockwright/clip_text.h"

#include "blockwright/ansi.h"
#include "blockwright/cp437.h"
#include "blockwright/irc.h"
#include "blockwright/irc_read.h"
#include "blockwright/layer.h"

#include <algorithm>

namespace bw::clip {

Canvas shownCanvas(const CellBlock& block, bool ice) {
    Canvas out(std::max(block.width, 0), std::max(block.height, 0));
    for (int y = 0; y < block.height; ++y)
        for (int x = 0; x < block.width; ++x) {
            const Cell& c = block.at(x, y);
            Cell& shown = out.at(x, y);
            if (block.pixelLayer) {
                const LayerPixels px = layerPixels(c);
                if (!c.transparent)
                    shown = pixelCellOnCells(c, ice);
                else if (px.top || px.bottom)
                    shown = halfPixelOver(c, Cell{}, false, ice);
                else
                    shown = Cell{};
            } else
                shown = c.transparent ? Cell{} : c;
        }
    return out;
}

namespace {

void appendGlyph(std::string& out, Glyph g) {
    if (g.isContinuation())
        return;
    const GlyphCodePoints cps = codePoints(g);
    if (cps.empty())
        return;
    const char32_t base = cps[0];
    if (base == 0)
        out += ' ';
    else if (base < 0x20 || base == 0x7F)
        appendUtf8(out, cp437ToUnicode(static_cast<std::uint8_t>(base)));
    else if ((base >= 0x80 && base < 0xA0) || base == 0x2028 || base == 0x2029 || (base >= 0xD800 && base < 0xE000) ||
             base > 0x10FFFF)
        out += '?';
    else
        for (const char32_t cp : cps)
            appendUtf8(out, cp);
}

} // namespace

std::string plainText(const CellBlock& block, bool ice) {
    const Canvas shown = shownCanvas(block, ice);
    std::string out;
    for (int y = 0; y < shown.height(); ++y) {
        if (y)
            out += '\n';
        std::string row;
        for (int x = 0; x < shown.width(); ++x)
            appendGlyph(row, shown.at(x, y).ch);
        row.erase(row.find_last_not_of(' ') + 1);
        out += row;
    }
    return out;
}

std::string ircText(const CellBlock& block, bool ice, Target target, IrcColours colours) {
    return irc::joinLines(irc::encodeCanvas(irc::sentCanvas(shownCanvas(block, ice), ice, target, colours)));
}

std::string ansiText(const CellBlock& block, bool ice) {
    AnsiDocument doc;
    doc.canvas = shownCanvas(block, ice);
    doc.ice = ice;
    return writeAnsi(doc, TextEncoding::Utf8).bytes;
}

TextKind textKind(std::string_view utf8) {
    if (utf8.find("\x1b[") != std::string_view::npos)
        return TextKind::Ansi;
    return irc::looksLikeIrcText(utf8) ? TextKind::Irc : TextKind::Plain;
}

// True when a line of ANSI text, without its escape sequences, holds more than
// kMaxColumns characters: the parser wraps such a line onto the next row.
static bool ansiLineTooWide(std::string_view t) {
    size_t n = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(t[i]);
        if (c == 0x1a) {
            break;  // end of the art: the SAUCE record and its comments follow
        } else if (c == '\n') {
            n = 0;
        } else if (c == 0x1b && i + 1 < t.size() && t[i + 1] == '[') {
            i += 2;
            while (i < t.size() && !(t[i] >= 0x40 && t[i] <= 0x7e))
                ++i;
        } else if (c >= 0x20 && (c & 0xC0) != 0x80 && ++n > static_cast<size_t>(kMaxColumns)) {
            return true;
        }
    }
    return false;
}

CellBlock readText(std::string_view utf8, const Pen& pen, std::optional<TextKind> kind, std::vector<std::string>* cuts) {
    const TextKind k = kind.value_or(textKind(utf8));
    Canvas read{0, 0};
    if (k == TextKind::Ansi) {
        ParseOptions opts;
        opts.encoding = TextEncoding::Utf8;
        // another program's ANSI has no SAUCE to give its width: read it as wide
        // as a canvas goes, so a long line isn't wrapped (trailing blanks are
        // trimmed below)
        opts.defaultWidth = kMaxColumns;
        try {
            read = parseAnsi(utf8, opts).canvas;
        } catch (const AnsiError& e) {
            // parseAnsi refuses three things: drawing below the row cap, a
            // SAUCE width outside 1-400, and text that draws nothing (blank)
            const std::string_view why = e.what();
            if (cuts && why.starts_with("draws below"))
                cuts->push_back("the text draws below row " + std::to_string(kMaxRows) + ", so none of it was pasted");
            else if (cuts && why.starts_with("width"))
                cuts->push_back("its SAUCE " + std::string(why) + ", so none of it was pasted");
            return {};
        }
        if (cuts && ansiLineTooWide(utf8))
            cuts->push_back("a line cut at " + std::to_string(kMaxColumns) + " columns (the rest wrapped onto the next row)");
    } else {
        const AnsiDocument doc = irc::readIrcText(utf8);
        read = doc.canvas;
        if (cuts) {
            ReadLoss cut;
            cut.irc.clipped = doc.readLoss.irc.clipped;
            cut.irc.rows = doc.readLoss.irc.rows;
            *cuts = irc::readNotes(cut);
        }
    }

    // each row's trailing blanks become holes; the block is cut to what's left
    CellBlock block(read.width(), read.height());
    int width = 0, height = 0;
    for (int y = 0; y < read.height(); ++y) {
        int end = read.width();
        while (end > 0 && isBlank(read.at(end - 1, y)))
            --end;
        for (int x = 0; x < read.width(); ++x) {
            Cell c = read.at(x, y);
            if (x >= end)
                c = transparentCell();
            else if (k == TextKind::Plain) {
                c.fg = pen.fg;
                c.bg = pen.bg;
                c.attrs = pen.attrs;
            }
            block.at(x, y) = c;
        }
        if (end > 0) {
            width = std::max(width, end);
            height = y + 1;
        }
    }
    if (width == 0)
        return {};
    CellBlock out(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            out.at(x, y) = block.at(x, y);
    return out;
}

} // namespace bw::clip
