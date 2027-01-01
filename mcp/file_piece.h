#pragma once
// A project or .ans file opened for an agent without a window
// (`blockwright-cli mcp --file`). Edits stay in memory until save().

#include "tools.h"

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace bwmcp {

class FilePiece : public Piece {
public:
    // Throws bwcli::Failure. What reading the file changed goes in `notes`.
    explicit FilePiece(std::filesystem::path path, std::vector<std::string>* notes = nullptr);

    State state() const override;
    void apply(bw::project::Project after, bw::LayerId active, bw::Selection selection,
               const std::string& label) override;
    void undo() override;
    std::string save() override;
    bool modified() const { return modified_; }

private:
    struct Held {
        bw::project::Project project;
        bw::LayerId active = 0;
        bw::Selection selection;
        bool modified = false;
    };
    // Name, time and size of the file, or of every file in a project
    // directory, since a save writes them all.
    using Stamp = std::map<std::string, std::pair<std::filesystem::file_time_type, std::uintmax_t>>;
    Stamp stamp() const;

    std::filesystem::path path_;
    bool isProject_ = false;
    Stamp stamp_;
    bw::project::Project project_;
    bw::LayerId active_ = 0;
    bw::Selection selection_;
    bool modified_ = false;
    std::vector<Held> undo_;  // oldest first
    std::string session_;     // tells this run's revisions from another's
    unsigned long long revision_ = 1;
};

} // namespace bwmcp
