// A project holds at most kMaxFontFiles TheDraw font files; the editor refuses
// the text layer change that would put a 17th in use (issue 702).
#include "document.h"
#include "font_scanner.h"
#include "main_window.h"
#include "blockwright/library.h"
#include "preferences.h"
#include "text_tool.h"
#include "tool.h"
#include "util.h"
#include <catch2/catch_test_macros.hpp>
#include <QApplication>
#include <QFile>
#include <QStatusBar>
#include <QTemporaryDir>
#include <vector>

using namespace bw;

namespace {
// Counts a Document's fontLimitRefused and keeps the last message.
struct Spy {
    int n = 0;
    QString last;
    Spy(Document* d) {
        QObject::connect(d, &Document::fontLimitRefused, d, [this](const QString& why) {
            ++n;
            last = why;
        });
    }
    int count() const { return n; }
};
struct Fixture {
    QTemporaryDir tmp;
    std::shared_ptr<const FontCatalogue> cat;
    std::vector<FaceRef> faces;  // Font0000.., 17 distinct files
    Document d;
    Fixture() {
        REQUIRE(tmp.isValid());
        const auto source = bwtest::readFile(bwtest::dataDir() / "tdf/bw-all.tdf");
        const auto at = source.find("BW Outline");
        REQUIRE(at != std::string::npos);
        for (int i = 0; i < 17; ++i) {
            std::string bytes = source;
            const auto name = QStringLiteral("Font%1").arg(i, 4, 10, QLatin1Char('0')).toStdString();
            bytes.replace(at, name.size(), name);
            QFile f(tmp.filePath(QStringLiteral("f%1.tdf").arg(i)));
            REQUIRE(f.open(QIODevice::WriteOnly));
            f.write(bytes.data(), qint64(bytes.size()));
        }
        cat = loadFontsFolder(tmp.path());
        REQUIRE(cat);
        for (const auto& f : cat->fonts)
            if (f.ref.name.starts_with("Font"))
                faces.push_back(f.ref);
        REQUIRE(faces.size() == 17);
        d.clear(80, 40, true);
        d.setFontsFolder(cat);
    }
    TextSource src(int i) const {
        TextSource s;
        s.text = U"A";
        s.face = faces[std::size_t(i)];
        return s;
    }
    void fill(int n) {
        for (int i = 0; i < n; ++i)
            REQUIRE(d.addTextLayer(src(i), 0, i * 3) != 0);
    }
};
}

TEST_CASE("a new text layer with a 17th TheDraw font is refused", "[fonts][limit]") {
    Fixture f;
    Spy spy(&f.d);
    f.fill(16);
    const auto layers = f.d.layers().layers().size();
    CHECK(f.d.addTextLayer(f.src(16), 0, 0) == 0);
    CHECK(f.d.layers().layers().size() == layers);
    REQUIRE(spy.count() == 1);
    CHECK(spy.last.contains(QStringLiteral("16")));
    // a font already in use is fine
    CHECK(f.d.addTextLayer(f.src(3), 0, 0) != 0);
    QString err;
    CHECK(f.d.saveProject(f.tmp.filePath(QStringLiteral("p.bwp")), FileForm::ProjectZip, &err));
}

TEST_CASE("changing a text layer's font to a 17th is refused", "[fonts][limit]") {
    Fixture f;
    Spy spy(&f.d);
    f.fill(16);
    // a second layer shares Font0000, so changing one of the two keeps it in use
    REQUIRE(f.d.addTextLayer(f.src(0), 0, 40 - 3) != 0);
    const auto layerWith = [&](int face) {
        LayerId found = 0;
        for (const Layer& l : f.d.layers().layers())
            if (l.props.text && l.props.text->face == f.faces[std::size_t(face)])
                found = l.props.id;
        REQUIRE(found != 0);
        return found;
    };
    const LayerId id = layerWith(0);
    SECTION("setTextSource") {
        CHECK_FALSE(f.d.setTextSource(id, f.src(16), QStringLiteral("Font")));
        CHECK(spy.count() == 1);
        CHECK(f.d.layers().find(id)->props.text->face == f.faces[0]);
    }
    SECTION("setLayerProperties") {
        LayerProperties props = f.d.layers().find(id)->props;
        props.text = f.src(16);
        CHECK_FALSE(f.d.setLayerProperties(id, props, QStringLiteral("Font")));
        CHECK(spy.count() == 1);
        CHECK(f.d.layers().find(id)->props.text->face == f.faces[0]);
    }
    SECTION("the layer's own font, freed by the change, doesn't count twice") {
        // Font0001 is used by this layer only: swapping it for Font0016 keeps 16.
        CHECK(f.d.setTextSource(layerWith(1), f.src(16), QStringLiteral("Font")));
        CHECK(spy.count() == 0);
    }
}

TEST_CASE("the window shows the refusal in the status bar", "[fonts][limit]") {
    Fixture f;
    MainWindow w;
    Document* d = w.document();
    d->clear(80, 40, true);
    d->setFontsFolder(f.cat);
    for (int i = 0; i < 16; ++i)
        REQUIRE(d->addTextLayer(f.src(i), 0, i * 3) != 0);
    CHECK(d->addTextLayer(f.src(16), 0, 0) == 0);
    CHECK(w.statusBar()->currentMessage().contains(QStringLiteral("16 TheDraw font files")));
}

TEST_CASE("a Library text style dropped with a 17th font names the limit", "[fonts][limit]") {
    Fixture f;
    MainWindow w;
    Document* d = w.document();
    d->clear(80, 40, true);
    d->setFontsFolder(f.cat);
    for (int i = 0; i < 16; ++i)
        REQUIRE(d->addTextLayer(f.src(i), 0, i * 3) != 0);
    auto* text = qobject_cast<TextTool*>(w.tools()->find(QStringLiteral("text")));
    REQUIRE(text);
    text->setSettings(f.src(16), QStringLiteral("Font"), nullptr);
    REQUIRE(text->defaults().face == f.faces[16]);
    const auto entry =
        library::readTextStyleEntry(std::filesystem::path(BW_BUNDLED_LIBRARY) / "text-styles" / "outline.style.json");
    QString error;
    CHECK(w.newStyledText(entry, {2, 2}, &error) == 0);
    INFO("error: " << error.toStdString());
    CHECK(error.contains(QStringLiteral("16 TheDraw font files")));
}
