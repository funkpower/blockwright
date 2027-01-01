#pragma once
// The tools an AI agent sees and edits a piece with over MCP (PLAN §9,
// #763), on whatever holds the piece: a file (file_piece.h) or the editor's
// open document. An edit is a replay of steps (bwcli::replay::run) on a copy
// of the piece, handed over whole when every step applied, so a call that
// fails changes nothing.
//
// What a call may not do is checked here, for both:
// - no step that reads or writes a file, and no stamp or style of the
//   Library: the only file is the piece's own, and only save() writes it;
// - no generator layer made, and none is ever run;
// - a layer locked before the call, or a generator's, is as it was after it;
// - limits on the steps, their work, the region read and the image drawn.

#include "replay.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <stdexcept>
#include <string>

namespace bwmcp {

inline constexpr std::size_t kMaxMessageBytes = std::size_t{1} << 20;  // one request
inline constexpr int kMaxSteps = 200;                // in one apply_steps
inline constexpr int kMaxReadCells = 10'000;         // get_cells
inline constexpr long long kMaxImagePixels = 4'000'000;  // render
inline constexpr int kMaxFindings = 200;             // check
inline constexpr std::size_t kMaxEditCells = 400'000;  // the canvas of an edit or a check: 80 columns by 5000 rows
inline constexpr std::size_t kMaxNameLength = 100;   // a layer name an edit gives
inline constexpr int kMaxSeconds = 5;                // an edit's steps

// Why a call was refused, for the agent to read.
class Refused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A piece as a call finds it.
struct State {
    bw::project::Project project;
    bw::LayerId active = 0;
    bw::Selection selection;
    std::string file;      // its file's name, without the directory; empty if it has none
    std::string revision;  // changes with every change to the piece
    bool modified = false;
};

// What holds the piece. Everything throws Refused, having changed nothing.
class Piece {
public:
    virtual ~Piece() = default;
    virtual State state() const = 0;
    // Refuses while the piece can't take an edit.
    virtual void requireEditable() const {}
    // The piece replaced by `after`, one undo step called `label`.
    virtual void apply(bw::project::Project after, bw::LayerId active, bw::Selection selection,
                       const std::string& label) = 0;
    // Takes back the agent's last change, while it is the newest.
    virtual void undo() = 0;
    // Writes the piece to its own file; returns what to tell the agent.
    virtual std::string save() = 0;
};

// What tools/list answers: each tool's name, description and input schema.
QJsonArray toolList();
// What tools/call answers: {"content": [...], "isError": bool}.
QJsonObject callTool(Piece& piece, const QString& name, const QJsonObject& arguments);
QJsonObject toolError(const std::string& why);

} // namespace bwmcp
