// The width table (width.h, PLAN §16 Width): the widths §16 names, and every
// CP437 glyph narrow.

#include "blockwright/cp437.h"
#include "blockwright/width.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <initializer_list>

using namespace bw;

namespace {

void checkAll(std::initializer_list<char32_t> cps, int want) {
    for (const char32_t cp : cps) {
        INFO("U+" << std::hex << std::uppercase << unsigned(cp));
        CHECK(codePointWidth(cp) == want);
    }
}

} // namespace

TEST_CASE("every CP437 glyph is one column") {
    for (int b = 0; b < 256; ++b) {
        const char32_t cp = cp437ToUnicode(static_cast<std::uint8_t>(b));
        INFO("byte " << b << " U+" << std::hex << std::uppercase << unsigned(cp));
        CHECK(codePointWidth(cp) == 1);
    }
    checkAll({U'░', U'▒', U'▓', U'█', U'▀', U'▄', U'▌', U'▐', U'■', U'·', U'☺', U'♥', U'⌂'}, 1);
}

TEST_CASE("East Asian wide and fullwidth code points and emoji are two columns") {
    checkAll({U'中', U'한', U'ｗ', char32_t(0x1F600), char32_t(0x1F44D), char32_t(0x1F3FD), char32_t(0x115F),
              char32_t(0x3000), char32_t(0x3FFFD)},
             2);
}

TEST_CASE("marks, joiners, selectors and conjoining jamo are zero columns") {
    checkAll({char32_t(0x0301), char32_t(0x20DD), char32_t(0x200B), char32_t(0x200D), char32_t(0xFE0F),
              char32_t(0xE0100), char32_t(0x202E), char32_t(0xE0041), char32_t(0x1160), char32_t(0x11A8),
              char32_t(0xD7B0), char32_t(0xD7CB), char32_t(0x3164), char32_t(0xFFA0)},
             0);
}
