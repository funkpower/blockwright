// Cell oracles: ascii.py 1.32.1 render_pixel, run headlessly from a scratch
// copy with grid_to_irc replaced by a cell capture (after strip_rows), width
// 78. Each hex digit is the reference background's mIRC colour; dot is CLEAR.
// The bundled cases use the thinned colours listed in PLAN §15; Rainbow keeps
// the reference colours and is thinned by thinRainbow below. The glyph
// oracle is that copy's PIXEL_FONT; mini-reference uses render_mini/parse_irc.
#include "blockwright/big_text.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/lint.h"
#include "blockwright/lint_rules.h"
#include "blockwright/ramp.h"
#include "blockwright/project.h"
#include "util.h"

#include <catch2/catch_test_macros.hpp>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <filesystem>
#include <set>

using namespace bw;
namespace {
TextSource source(const QJsonObject& o) {
    TextSource s;
    s.text = o.value("text").toString().toStdU32String();
    const auto style = bigTextStyleFromName(o.value("style").toString().toStdString());
    REQUIRE(style);
    s.bigStyle = *style;
    for (const auto c : o.value("colours").toArray())
        s.bigColours.push_back(std::uint8_t(c.toInt()));
    if (s.text.find(U' ') != s.text.npos)
        s.wrapWidth = 80;
    return s;
}
} // namespace

TEST_CASE("big sources use the compatible project key and reject malformed settings", "[big-text][project]") {
    project::Project p;
    p.layers = LayerStack(80, 25);
    TextSource s;
    s.text = U"BLAZE";
    s.bigStyle = BigTextStyle::Outline;
    const auto id = p.layers.add(makeTextLayer(s, "Title"));
    const auto entries = project::encode(p);
    const auto key = "layers/" + std::to_string(id) + ".json";
    auto object = QJsonDocument::fromJson(QByteArray::fromStdString(entries.at(key))).object();
    const auto original = object;
    CHECK(QJsonDocument::fromJson(QByteArray::fromStdString(entries.at("manifest.json")))
              .object()
              .value("version")
              .toString() == "1.4");
    CHECK(object.contains("bigSource"));
    CHECK_FALSE(object.contains("source"));
    CHECK_FALSE(object.contains("tdfSource"));
    const auto sourceObject = object.value("bigSource").toObject();
    const auto refused = [&](const QJsonObject& o) {
        auto e = entries;
        e[key] = QJsonDocument(o).toJson().toStdString();
        CHECK_THROWS_AS(project::decode(e), project::ProjectError);
    };
    for (const auto bad : {QJsonValue("rainbow"), QJsonValue("unknown"), QJsonValue(1), QJsonValue()}) {
        auto source = sourceObject;
        source["bigStyle"] = bad;
        object["bigSource"] = source;
        refused(object);
    }
    for (const auto bad : {QJsonValue("7,0"), QJsonValue(QJsonArray{16}), QJsonValue(QJsonArray{-1}),
                           QJsonValue(QJsonArray{1.5}), QJsonValue(QJsonArray{true})}) {
        auto source = sourceObject;
        source["bigColours"] = bad;
        object["bigSource"] = source;
        refused(object);
    }
    auto source = sourceObject;
    QJsonArray tooMany;
    for (int i = 0; i < 17; ++i)
        tooMany.append(4);
    source["bigColours"] = tooMany;
    object["bigSource"] = source;
    refused(object);
    source = sourceObject;
    source["face"] = QJsonObject{{"kind", "pixel"}, {"name", "mini"}};
    object["bigSource"] = source;
    refused(object);
    object = original;
    object["source"] = sourceObject;
    refused(object);
    object = original;
    object["tdfSource"] = sourceObject;
    refused(object);
    object = original;
    object.remove("bigSource");
    object["source"] = sourceObject;
    refused(object);
    // An older reader ignores bigSource and shows the saved cells. Emulate
    // that key being dropped, rather than changing the normal face's size.
    object = original;
    object.remove("bigSource");
    auto old = entries;
    old[key] = QJsonDocument(object).toJson().toStdString();
    const auto dropped = project::decode(old);
    CHECK_FALSE(dropped.layers[0].props.text);
    CHECK(dropped.layers[0].cells == p.layers[0].cells);
}

TEST_CASE("Big rainbow saves under its own key so a 1.4 reader shows the cells", "[big-text][project][rainbow]") {
    project::Project p;
    p.layers = LayerStack(80, 25);
    TextSource s;
    s.text = U"BLAZE";
    s.bigStyle = BigTextStyle::Rainbow;
    const auto id = p.layers.add(makeTextLayer(s, "Title"));
    const auto entries = project::encode(p);
    CHECK(project::decode(entries) == p);
    const auto key = "layers/" + std::to_string(id) + ".json";
    const auto original = QJsonDocument::fromJson(QByteArray::fromStdString(entries.at(key))).object();
    CHECK(QJsonDocument::fromJson(QByteArray::fromStdString(entries.at("manifest.json")))
              .object()
              .value("version")
              .toString() == "1.6");
    REQUIRE(original.contains("bigRainbowSource"));
    for (const auto other : {"source", "tdfSource", "bigSource"})
        CHECK_FALSE(original.contains(other));
    const auto sourceObject = original.value("bigRainbowSource").toObject();
    CHECK(sourceObject.value("bigStyle").toString() == "rainbow");
    const auto decoded = [&](const QJsonObject& o) {
        auto e = entries;
        e[key] = QJsonDocument(o).toJson().toStdString();
        return project::decode(e);
    };
    // under any other key, or beside another source, it is refused
    for (const auto other : {"source", "tdfSource", "bigSource"}) {
        INFO(other);
        auto moved = original;
        moved.remove("bigRainbowSource");
        moved[other] = sourceObject;
        CHECK_THROWS_AS(decoded(moved), project::ProjectError);
        auto both = original;
        both[other] = sourceObject;
        CHECK_THROWS_AS(decoded(both), project::ProjectError);
    }
    // a non-rainbow big style under bigRainbowSource is refused too
    auto outline = sourceObject;
    outline["bigStyle"] = "outline";
    auto wrong = original;
    wrong["bigRainbowSource"] = outline;
    CHECK_THROWS_AS(decoded(wrong), project::ProjectError);
    // a 1.4 reader skips the key it doesn't know and shows the saved cells
    auto older = original;
    older.remove("bigRainbowSource");
    const auto dropped = decoded(older);
    CHECK_FALSE(dropped.layers[0].props.text);
    CHECK(dropped.layers[0].cells == p.layers[0].cells);
}
