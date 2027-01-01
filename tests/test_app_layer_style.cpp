// Layer styles in the app (PLAN §15): the Layer Style dialog's rows and the
// style they give, its preview, IRC bytes, lint and confusables, OK as one
// undo step and Cancel as none, Save as Preset, Bake of text, cells and
// pixels layers, and the Layers dock's Style column.

#include "canvas_view.h"
#include "document.h"
#include "irc_meter.h"
#include "layer_style_dialog.h"
#include "layers_dock.h"
#include "main_window.h"
#include "select_tool.h"

#include "blockwright/composite.h"
#include "blockwright/face.h"
#include "blockwright/irc.h"
#include "blockwright/irc_view.h"
#include "blockwright/layer.h"
#include "blockwright/library.h"
#include "blockwright/project.h"
#include "blockwright/ramp.h"
#include "blockwright/style_draw.h"
#include "blockwright/target.h"
#include "blockwright/text.h"
#include "blockwright/text_style.h"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include "undo_stack.h"

#include <algorithm>

using namespace bw;

namespace {

constexpr int kW = 20, kH = 8;

QAction* act(MainWindow& w, const QString& name) {
    auto* a = w.findChild<QAction*>(name);
    REQUIRE(a);
    return a;
}

const Cell kBlock{kFullBlock, Color::indexed(Grey), Color::indexed(Black), 0, false};

// A cells or pixels layer the canvas's size, transparent but for one cell
// (a grey block, or a red top pixel) at (5, 3).
Layer artLayer(LayerKind kind) {
    Layer l;
    l.props.kind = kind;
    l.props.name = kind == LayerKind::Pixels ? "pixels" : "cells";
    l.cells = Canvas(kW, kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            l.cells.at(x, y) = transparentCell();
    l.cells.at(5, 3) = kind == LayerKind::Pixels ? pixelLayerCell(LayerPixels{Red, std::nullopt}) : kBlock;
    return l;
}

// Opens a project of `layer` in the window, iCE `ice`; the layer's id.
LayerId open(MainWindow& w, Layer layer, bool ice = true) {
    project::Project p;
    p.ice = ice;
    p.layers = LayerStack(kW, kH);
    const LayerId id = p.layers.add(std::move(layer));
    w.document()->replace(p, QStringLiteral("style.bwp"), FileForm::ProjectZip);
    w.document()->setActiveLayer(id);
    REQUIRE(w.document()->activeLayer() == id);
    return id;
}

const Layer& layerOf(Document* d, LayerId id) {
    const Layer* l = d->layers().find(id);
    REQUIRE(l);
    return *l;
}

} // namespace

TEST_CASE("Bake Layer bakes a styled cells or pixels layer's styled cells, one step undone whole", "[style]") {
    for (const LayerKind kind : {LayerKind::Cells, LayerKind::Pixels}) {
        for (const bool ice : {true, false}) {
            INFO((kind == LayerKind::Pixels ? "pixels" : "cells") << (ice ? " iCE" : " no iCE"));
            MainWindow w;
            Document* doc = w.document();
            const LayerId id = open(w, artLayer(kind), ice);
            QAction* bake = act(w, QStringLiteral("bakeLayer"));
            CHECK_FALSE(bake->isEnabled());  // nothing to bake without a style
            CHECK_FALSE(doc->bakeLayer(id));

            // a glow differs with iCE on and off: the document's setting is used
            LayerProperties p = layerOf(doc, id).props;
            p.style = TextStyle{{Effect{true, GlowEffect{"fire", 12, 12}}}};
            REQUIRE(doc->setLayerProperties(id, p, QStringLiteral("Style")));
            REQUIRE(bake->isEnabled());
            const Layer styled = layerOf(doc, id);
            const Canvas canvas = doc->canvas();
            const Canvas want = styledCells(styled, ice);
            REQUIRE_FALSE(want == styledCells(styled, !ice));
            const int steps = doc->undoStack()->count();

            bake->trigger();
            CHECK(doc->undoStack()->count() == steps + 1);
            CHECK(doc->undoStack()->undoText() == QStringLiteral("Bake Layer Style"));
            const Layer& baked = layerOf(doc, id);
            CHECK(baked.props.kind == LayerKind::Cells);
            CHECK_FALSE(baked.props.style);
            CHECK(baked.cells == want);
            CHECK(doc->canvas() == canvas);  // it shows as it did
            CHECK_FALSE(bake->isEnabled());

            doc->undoStack()->undo();
            CHECK(layerOf(doc, id) == styled);
            CHECK(doc->canvas() == canvas);
            doc->undoStack()->redo();
            CHECK(layerOf(doc, id).cells == want);
        }
    }
}
