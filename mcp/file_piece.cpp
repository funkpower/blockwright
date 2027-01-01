#include "file_piece.h"

#include "blockwright/xbin.h"
#include "loss.h"
#include "read_file.h"
#include "save_all.h"

#include <QDate>
#include <QUuid>

#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace bwmcp {

namespace fs = std::filesystem;
using namespace bw;

namespace {

constexpr std::size_t kUndoSteps = 20;
// in all the steps kept; the newest is kept whatever its size
constexpr std::size_t kUndoCells = project::kMaxTotalCells;

std::size_t cellsOf(const project::Project& p) {
    std::size_t n = 0;
    for (const Layer& l : p.layers.layers())
        n += std::size_t(l.width()) * std::size_t(l.height());
    return n;
}

} // namespace

FilePiece::FilePiece(fs::path path, std::vector<std::string>* notes) : path_(std::move(path)) {
    std::error_code ec;
    isProject_ = project::isProjectInput(path_);
    std::string ext = path_.extension().string();
    for (char& c : ext)
        c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    // a .bwp that holds something else would be read as art
    if (fs::exists(path_, ec) && !project::isProject(path_) && ext != ".ans")
        throw bwcli::Failure{path_.string() + ": mcp --file takes a project or an .ans; convert another format first"};
    stamp_ = stamp();
    project_ = bwcli::replay::readPiece(path_, notes);
    if (!isProject_) {
        char magic[5] = {};
        std::ifstream(path_, std::ios::binary).read(magic, sizeof magic);
        if (std::string_view(magic, sizeof magic) == "XBIN\x1a")
            throw bwcli::Failure{path_.string() + ": an XBIN, not ANSI; convert it first"};
    }
    active_ = project_.layers[0].props.id;
    session_ = QUuid::createUuid().toString(QUuid::Id128).left(8).toStdString();
}

FilePiece::Stamp FilePiece::stamp() const {
    std::error_code ec;
    Stamp s;
    const auto add = [&](const fs::path& file) {
        std::error_code bad;
        const fs::file_time_type time = fs::last_write_time(file, bad);
        const std::uintmax_t size = bad || fs::is_directory(file, bad) ? 0 : fs::file_size(file, bad);
        s[file.string()] = {bad ? fs::file_time_type{} : time, size};
    };
    if (fs::is_directory(path_, ec)) {
        for (fs::recursive_directory_iterator it(path_, ec), end; !ec && it != end; it.increment(ec)) {
            // a project leaves hidden entries alone (writeDirectory)
            if (it->path().filename().string().starts_with('.'))
                it.disable_recursion_pending();
            else if (!it->is_directory(ec))
                add(it->path());
        }
    } else if (fs::exists(path_, ec)) {
        add(path_);
    }
    return s;
}

State FilePiece::state() const {
    return {project_, active_, selection_, path_.filename().string(), session_ + "-" + std::to_string(revision_), modified_};
}

void FilePiece::apply(project::Project after, LayerId active, Selection selection, const std::string&) {
    undo_.push_back({std::move(project_), active_, selection_, modified_});
    std::size_t cells = 0;
    for (const Held& h : undo_)
        cells += cellsOf(h.project);
    while (undo_.size() > 1 && (undo_.size() > kUndoSteps || cells > kUndoCells)) {
        cells -= cellsOf(undo_.front().project);
        undo_.erase(undo_.begin());
    }
    project_ = std::move(after);
    active_ = active;
    selection_ = selection;
    modified_ = true;
    ++revision_;
}

void FilePiece::undo() {
    if (undo_.empty())
        throw Refused("there is no change of yours to undo");
    Held h = std::move(undo_.back());
    undo_.pop_back();
    project_ = std::move(h.project);
    active_ = h.active;
    selection_ = h.selection;
    // the file may have been saved since
    modified_ = true;
    ++revision_;
}

std::string FilePiece::save() {
    if (!modified_)
        return "nothing to save: the file is as the piece is";
    if (stamp() != stamp_)
        throw Refused("not saved: the file was changed, moved or deleted by something else since it was read");
    std::string said = "saved";
    try {
        if (isProject_) {
            std::error_code ec;
            if (fs::is_directory(path_, ec))
                project::writeDirectory(project_, path_);
            else
                project::writeZip(project_, path_);
        } else {
            const AnsiDocument doc =
                bwcli::replay::document(project_, QDate::currentDate().toString(QStringLiteral("yyyyMMdd")).toStdString());
            const AnsiOutput res = writeArt(doc, ArtFormat::Ansi, project_.ansEncoding);
            if (res.lossy()) {
                std::string why;
                for (const std::string& w : bwcli::unwritableWarnings(res))
                    why += "; " + w;
                throw Refused("not saved: an .ans can't hold all of the piece" + why);
            }
            bwcli::saveAll({{path_.string(), res.bytes}});
            if (project_.layers.size() > 1)
                said += "; an .ans holds no layers, so the file is the piece flattened";
        }
    } catch (const project::ProjectError& e) {
        throw Refused(std::string("not saved: ") + e.what());
    } catch (const bwcli::Failure& f) {
        throw Refused("not saved: " + f.message);
    }
    stamp_ = stamp();
    modified_ = false;
    return said;
}

} // namespace bwmcp
