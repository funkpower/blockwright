#include "agent_link.h"

#include "blockwright/canvas_renderer.h"
#include "blockwright/canvas_size.h"
#include "canvas_view.h"
#include "document.h"
#include "tools.h"

#include <QFileInfo>
#include <QUuid>

#include <utility>

namespace bw {

// The editor's document as a call's piece.
class AgentLink::OpenDocument : public bwmcp::Piece {
public:
    OpenDocument(AgentLink* link, int connection) : link_(link), connection_(connection) {}

    bwmcp::State state() const override {
        const Document& d = *link_->doc_;
        bwmcp::State s;
        s.project = d.project();
        s.active = d.activeLayer();
        s.selection = link_->view_->selection();
        s.file = QFileInfo(d.path()).fileName().toStdString();
        s.revision = link_->revision().toStdString();
        s.modified = d.isModified();
        return s;
    }

    void requireEditable() const override {
        if (const QString why = link_->window_.busy(); !why.isEmpty())
            throw bwmcp::Refused(why.toStdString());
    }

    void apply(project::Project after, LayerId active, Selection selection, const std::string& label) override {
        // one too large to display is refused before the window has it
        try {
            const Canvas size(after.layers.width(), after.layers.height());
            AtlasRenderer probe;
            probe.setCanvas(&size, canvasCellWidth(after.sauce));
        } catch (const std::exception&) {
            throw bwmcp::Refused("the canvas would be too large to display");
        }
        const std::uint64_t step = ++link_->lastStep_;
        link_->doc_->replaceContent(std::move(after), active, link_->view_->selection(), selection,
                                    link_->view_->cellCursor(), QString::fromStdString(label), step);
        link_->steps_[connection_].insert(step);
    }

    void undo() override {
        const std::uint64_t step = link_->doc_->contentStep();
        if (!step || !link_->steps_[connection_].count(step))
            throw bwmcp::Refused("the newest change isn't yours, so there is nothing of yours to undo");
        link_->doc_->undoStack()->undo();
    }

    std::string save() override {
        if (const QString why = link_->window_.save(); !why.isEmpty())
            throw bwmcp::Refused("not saved: " + why.toStdString());
        return "saved";
    }

private:
    AgentLink* link_;
    int connection_;
};

AgentLink::AgentLink(Document* doc, CanvasView* view, Window window, QObject* parent)
    : QObject(parent), doc_(doc), view_(view), window_(std::move(window)),
      server_([this](int connection, const QString& tool, const QJsonObject& arguments) {
          OpenDocument piece(this, connection);
          return bwmcp::callTool(piece, tool, arguments);
      }),
      session_(QUuid::createUuid().toString(QUuid::Id128).left(8)) {
    connect(&server_, &bwmcp::LinkServer::clientsChanged, this, &AgentLink::agentsChanged);
    const auto changed = [this] { ++changes_; };
    connect(doc_->undoStack(), &UndoStack::indexChanged, this, changed);
    for (auto signal : {&Document::reset, &Document::formatChanged, &Document::layersChanged, &Document::targetChanged,
                        &Document::paletteChanged, &Document::ircBudgetChanged, &Document::encodingChanged,
                        &Document::canvasResized, &Document::activeCellsReplaced})
        connect(doc_, signal, this, changed);
    // an edit starts from these too
    connect(doc_, &Document::activeLayerChanged, this, changed);
    connect(view_, &CanvasView::selectionChanged, this, changed);
    connect(doc_, &Document::cellsChanged, this, changed);
    connect(doc_, &Document::layerCellsChanged, this, changed);
}

QString AgentLink::revision() const { return session_ + '-' + QString::number(changes_); }

bool AgentLink::setOn(bool on, QString* error) {
    if (on)
        return server_.listen(error);
    server_.close();
    steps_.clear();
    return true;
}

} // namespace bw
