// Frame styles (frame.h): the nine-slice drawn to a size, its JSON form, and
// the bundled styles, held to the bar the Library's stamps are.

#include "blockwright/frame.h"
#include "blockwright/ansi.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/library.h"

#include "../cli/lint.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>

using namespace bw;

TEST_CASE("a frame style's JSON reads back as the same style") {
    for (const FrameStyle& s : bundledFrameStyles()) {
        INFO(s.id);
        std::string error;
        const auto back = frameStyleFromJson(frameStyleJson(s), &error);
        INFO(error);
        REQUIRE(back);
        CHECK(back->id == s.id);
        CHECK(back->name == s.name);
        CHECK(back->left == s.left);
        CHECK(back->right == s.right);
        CHECK(back->top == s.top);
        CHECK(back->bottom == s.bottom);
        CHECK(back->fill == s.fill);
        CHECK(back->minWidth == s.minWidth);
        CHECK(back->minHeight == s.minHeight);
        CHECK(back->keepBg == s.keepBg);
        REQUIRE(back->source.width() == s.source.width());
        REQUIRE(back->source.height() == s.source.height());
        for (int y = 0; y < s.source.height(); ++y)
            for (int x = 0; x < s.source.width(); ++x)
                CHECK(back->source.at(x, y) == s.source.at(x, y));
    }
}
