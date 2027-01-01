// The sample projects (PLAN §12, samples.h): their notes' format, the
// variants a sample's notes describe, the list of samples in a folder, and
// the bundled samples themselves, held to the bar the Library's stamps are.

#include "blockwright/brush.h"
#include "blockwright/brushes/form.h"
#include "blockwright/composite.h"
#include "blockwright/generator.h"
#include "blockwright/halfblock.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/library.h"
#include "blockwright/micron.h"
#include "blockwright/palette.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/samples.h"
#include "blockwright/text_source.h"
#include "blockwright/text_style.h"

#include "../cli/lint.h"
#include "util.h"

#include <QByteArray>
#include <QtGlobal>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#ifndef _WIN32
#include <csignal>
#endif
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace bw;
using namespace bw::samples;
namespace fs = std::filesystem;

namespace {

const fs::path kSamples = BW_SAMPLES_SOURCE;

std::string locks(const LayerProperties& p) {
    std::string out;
    if (p.locked)
        out = "locked";
    if (p.alphaLocked)
        out += out.empty() ? "alpha" : ", alpha";
    return out.empty() ? "-" : out;
}

// A stack's layers bottom first, each with whether it shows: what a variant
// leaves, its order and its visibility both.
using StackState = std::vector<std::pair<std::string, bool>>;

StackState stackState(const LayerStack& s) {
    StackState out;
    for (const Layer& l : s.layers())
        out.emplace_back(l.props.name, l.props.visible);
    return out;
}

// The layers in `order`, bottom first, all shown but the `hidden` ones.
StackState stackState(const std::vector<std::string>& order, const std::set<std::string>& hidden) {
    StackState out;
    for (const std::string& name : order)
        out.emplace_back(name, hidden.count(name) == 0);
    return out;
}

} // namespace

TEST_CASE("every bundled sample reads, and its notes describe its layers top first") {
    const std::vector<Sample> all = list(kSamples);
    REQUIRE(all.size() >= 1);
    const std::regex defaultName("Layer [0-9]+");
    for (const Sample& s : all) {
        INFO(s.path.filename().string());
        REQUIRE(s.problem.empty());
        // "NN-": the order they're listed in
        CHECK(std::regex_search(s.path.filename().string(), std::regex("^[0-9][0-9]-")));
        const project::Project p = project::read(s.path);
        const Notes n = parseNotes(p.notes);
        CHECK_FALSE(n.title.empty());
        CHECK_FALSE(n.summary.empty());
        CHECK(s.title == n.title);
        REQUIRE(p.sauce.has_value());
        CHECK(p.sauce->author == "funkpower");
        CHECK(p.sauce->title == n.title);
        CHECK_FALSE(p.snapshots.empty());

        const auto& layers = p.layers.layers();
        REQUIRE(n.layers.size() == layers.size());
        std::set<std::string> seen;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const LayerProperties& lp = layers[layers.size() - 1 - i].props;
            const LayerRow& row = n.layers[i];
            INFO(lp.name);
            CHECK_FALSE(std::regex_match(lp.name, defaultName));
            CHECK(seen.insert(lp.name).second);
            CHECK(row.name == lp.name);
            CHECK(row.kind == layerKindName(lp.kind));
            CHECK(row.mode == layerModeName(lp.mode));
            CHECK(row.locks == locks(lp));
            CHECK_FALSE(row.does.empty());
        }
    }
}
