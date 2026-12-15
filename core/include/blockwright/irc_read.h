#pragma once
// Opening IRC text (PLAN §8, IRC text): a .txt of mIRC colour codes, as
// Export IRC Text and `export --irc` write it or an IRC log holds it, read
// into cells, so art pasted from IRC can be edited and written again.
#include "blockwright/ansi.h"
#include "blockwright/glyph.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace bw::irc {

// The cells the half-block search (readIrcText) may encode in a whole
// document: a few lines of art cost tens of thousands, and a file made to
// miss on every line stops after a few dozen of them.
inline constexpr std::size_t kSettleBudget = std::size_t(1) << 19;

struct TextReadOptions {
    // The cluster pool's cap (ClusterPool::kLossyCap), which tests set low.
    std::size_t poolCap = ClusterPool::kLossyCap;
    // The half-block search's cells (kSettleBudget), which tests set.
    std::size_t settleBudget = kSettleBudget;
    // When set, the cells the search encoded, for tests.
    std::size_t* settleUsed = nullptr;
};

// IRC text read into a document, one canvas row a line, each line through
// decodeLine as a client reads it, with no wrap. A line ends at LF; a CR
// before it and a UTF-8 byte order mark at the start are dropped, and a
// last line with nothing after its LF is not a row. The canvas is as wide
// as the longest line's cells, at most kMaxColumns (a longer line is cut,
// a wide pair cut in two leaving its lead a space), and kMaxRows high (the
// lines after are left out); a text with no cells (empty, or only blank
// lines) is kDefaultWidth wide, one row high when empty. The cells past a
// line's end are blank, grey on black, as IRC shows nothing there. A
// line is decoded only up to the cell past the cap, so a long one costs
// what its kept cells do. A TAB is spaces in its colours up to the next
// column of eight, as a terminal lays it out; the other C0 bytes that
// aren't codes, and DEL, are dropped, as clients don't draw them.
//
// Colours: mIRC 0-15 are the palette colours of the same name and shade
// (paletteOfMirc), 16-98 their exact RGB (kMircRgb), and the client's own
// (99, or none set yet, or after ^C alone or ^O) grey for a foreground and
// black for a background. ^B ^] ^_ are the cells' bold, italic and
// underline. ^V swaps the colours as a client shows them (the client's own
// taken as grey and black first), and ^^ (strikethrough), ^Q (monospace)
// and ^D with its RRGGBB[,RRGGBB] are dropped; each is counted in
// readLoss.irc, with the lines cut, the lines left out, the control bytes
// dropped and the bytes that aren't UTF-8 (each one U+FFFD), and the marks
// and clusters decodeLine
// couldn't keep in readLoss's own fields.
// A half block reads the way an .ans draws it (a bright colour in the
// foreground where only one way allows that), and where both ways would do,
// on a line read whole, the way that writes the line again as it was read
// (the encoder keeps to the way it is given between codes of the same
// length), within opts.settleBudget for the whole text (each try costs the
// row's cells); once that is spent, the rest keep the .ans way. The
// document is UTF-8 with iCE on.
AnsiDocument readIrcText(std::string_view text, const TextReadOptions& opts = {});

// The losses of `loss.irc`, one English sentence each, as the CLI warns
// and the app's status bar shows them.
std::vector<std::string> readNotes(const ReadLoss& loss);

// Whether `bytes` look like IRC text: they hold a mIRC code (^B ^C ^D ^O ^Q
// ^V ^] ^^ ^_), no ANSI escape (ESC [) and nothing that isn't UTF-8 (in
// CP437 those code bytes are ☻ ♥ ♦ ☼ ◄ ▬ ↔ ▲ ▼, and DOS text using them
// almost always has a byte past 0x7F that isn't UTF-8 too). The app opens
// a .txt that does with readIrcText and any other as an .ans (PLAN §8,
// Reading IRC text). Bytes from the first EOF (0x1A) on, a SAUCE record,
// are not looked at.
bool looksLikeIrcText(std::string_view bytes);

// Whether `bytes` hold nothing but newlines, CRs and an optional BOM (an
// empty file too): a blank IRC document, with no code to sniff.
bool isBlankIrcText(std::string_view bytes);

// Whether `path` ends in .irc, in any case: a file that is IRC text and
// nothing else, so the app opens it untitled and never saves ANSI to it.
bool isDotIrcName(std::string_view path);

// Whether `path` names IRC text: it ends in .txt or .irc, in any case. The
// app opens such a file with readIrcText when looksLikeIrcText or
// isBlankIrcText; the CLI never takes a name for IRC, only --from irc (and
// an empty .txt or .irc, which it reads blank).
bool isIrcTextName(std::string_view path);

} // namespace bw::irc
