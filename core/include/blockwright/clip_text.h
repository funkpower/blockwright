#pragma once
// The selection as text on the system clipboard, and clipboard text read back
// into cells (PLAN §4, System clipboard). The app's Copy and Cut put all three
// texts there with the internal cells; its Paste reads text another program
// put there with readText.
#include "blockwright/edit.h"
#include "blockwright/selection.h"
#include "blockwright/target.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bw::clip {

// The system clipboard's formats beside text/plain: ircText, ansiText, and
// the app's mark naming its own copy.
inline constexpr char kIrcMime[] = "text/x-irc";
inline constexpr char kAnsiMime[] = "text/x-ansi";
inline constexpr char kCopyMime[] = "application/x-blockwright-copy";

// The block as a canvas of the cells it shows: a hole is a blank (a grey
// space on black), and a pixel layer's block (CellBlock::pixelLayer) shows as
// it would pasted onto a cells layer with iCE colours `ice`: an opaque cell as
// pixelCellOnCells writes it, a half pixel over black.
Canvas shownCanvas(const CellBlock& block, bool ice);

// text/plain: the glyphs, UTF-8, one line a row joined by '\n' (no '\n' after
// the last), each row's trailing spaces dropped. A blank (a hole, NUL) is a
// space, a cluster its code points, the continuation of a pair nothing. A
// C0 control or DEL is its CP437 glyph, as IRC text writes it; any other
// control, U+2028 or U+2029 is '?'.
std::string plainText(const CellBlock& block, bool ice);

// text/x-irc: the cells as Export IRC Text sends them (irc::sentCanvas with
// the document's `ice`, `target` and `colours`), one line a row as
// irc::encodeCanvas writes them, each followed by '\n'.
std::string ircText(const CellBlock& block, bool ice, Target target, IrcColours colours);

// text/x-ansi: the cells as a UTF-8 .ans (writeAnsi) with iCE `ice`, SAUCE
// and all, so a reader gets the width back.
std::string ansiText(const CellBlock& block, bool ice);

// How readText reads a text.
enum class TextKind {
    Plain,  // glyphs, in the pen's colours
    Irc,    // mIRC colour codes (irc::readIrcText)
    Ansi,   // ANSI escapes (parseAnsi)
};

// What `utf8` holds: Ansi when it has an ESC [, Irc when it has a mIRC code
// (irc::looksLikeIrcText), Plain otherwise.
TextKind textKind(std::string_view utf8);

// Clipboard text as a block to paste, read as `kind` (textKind's when not
// given): Ansi with parseAnsi as UTF-8 (SAUCE's width, or kMaxColumns: another program's text has no SAUCE, and a line that wrapped at 80 would shift every row below it), Irc
// and Plain with irc::readIrcText; a Plain text's cells then take the pen's
// colours and formatting. Each row's trailing blank cells (isBlank, as
// they were read, before the pen's colours) are holes, so the paste leaves
// the canvas under them alone; the block is as wide as its widest row and
// ends at its last row with a cell that isn't a hole. Empty when nothing is
// left. `cuts`, when given, gets one sentence for each cap that cut the text
// (lines past kMaxColumns, lines past kMaxRows; ANSI past kMaxRows pastes
// nothing), as irc::readNotes words them.
CellBlock readText(std::string_view utf8, const Pen& pen, std::optional<TextKind> kind = std::nullopt,
                   std::vector<std::string>* cuts = nullptr);

} // namespace bw::clip
