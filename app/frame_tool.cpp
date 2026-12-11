#include "frame_tool.h"
#include "canvas_view.h"
#include "document.h"
#include "settings.h"
#include "blockwright/brushes/drawing.h"
#include "blockwright/brushes/frame.h"
#include "blockwright/layer.h"

#include <algorithm>

namespace bw {

namespace {

const QString kFrameStyleKey = QStringLiteral("frame/style");
const QString kFramePenColoursKey = QStringLiteral("frame/penColours");

} // namespace

FrameTool::FrameTool(QObject* parent) : DragTool(QStringLiteral("frame"), tr("Fra&me"), parent) {
    const auto s = appSettings();
    saved_ = s->value(kFrameStyleKey).toString();
    styleId_ = findStyle(saved_) ? saved_ : QString::fromStdString(bundledFrameStyles().front().id);
    penColours_ = s->value(kFramePenColoursKey, false).toBool();
}

const FrameStyle* FrameTool::findStyle(const QString& id) const {
    if (const FrameStyle* s = findFrameStyle(id.toStdString()))
        return s;
    for (const FrameStyle& s : library_)
        if (QString::fromStdString(s.id) == id)
            return &s;
    return nullptr;
}

const FrameStyle& FrameTool::style() const {
    const FrameStyle* s = findStyle(styleId_);
    return s ? *s : bundledFrameStyles().front();
}

void FrameTool::setStyle(const QString& id) {
    if (!findStyle(id) || (id == styleId_ && id == saved_))
        return;
    // Picking the style shown already (the fallback for one that went away)
    // still makes it the choice kept.
    if (id != saved_) {
        saved_ = id;
        appSettings()->setValue(kFrameStyleKey, id);
    }
    if (id == styleId_)
        return;
    styleId_ = id;
    // a drag under way is redone with it, or ends if the layer refuses it
    settingsChanged();
    emit changed();
}

void FrameTool::setLibraryStyles(std::vector<FrameStyle> styles) {
    library_ = std::move(styles);
    const QString was = styleId_;
    if (findStyle(saved_))
        styleId_ = saved_;
    else if (!findStyle(styleId_))
        styleId_ = QString::fromStdString(bundledFrameStyles().front().id);
    emit stylesChanged();
    // the style a drag under way draws may have changed, or gone
    settingsChanged();
    if (styleId_ != was)
        emit changed();
}

void FrameTool::setPenColours(bool on) {
    if (on == penColours_)
        return;
    penColours_ = on;
    appSettings()->setValue(kFramePenColoursKey, on);
    settingsChanged();
    emit changed();
}

QString FrameTool::status() const { return refusesLayer() ? pixelRefusal() : QString(); }

QRect FrameTool::frameRect(const FrameStyle& style, QPoint from, QPoint to) {
    const CellRect r = bw::frameRect(style, from.x(), from.y(), to.x(), to.y());
    return QRect(r.x, r.y, r.width, r.height);
}

bool FrameTool::begin(const ToolEvent& e) {
    from_ = to_ = e.cell;
    button_ = e.button;
    pen_ = view()->pen();
    return true;
}

bool FrameTool::extend(const ToolEvent& e) {
    if (e.cell == to_)
        return false;
    to_ = e.cell;
    return true;
}

CellEdit FrameTool::edit() const {
    const Document* doc = view()->document();
    return frameEdit(canvas(), options(), style(), penColours_, pen_, from_.x(), from_.y(), to_.x(), to_.y(),
                     button_ == Qt::RightButton, doc->blankCell(),
                     [doc](int x, int y) { return doc->shownBelow(x, y); });
}

QString FrameTool::unheldGlyphs(Qt::MouseButton button) const {
    if (button == Qt::RightButton || !view())
        return {};  // it erases, to a blank every layer holds
    const auto unheld = frameUnheldGlyph(style(), view()->symmetry(), canvas().width(), canvas().height());
    if (!unheld)
        return {};
    const QString g = CanvasView::quotedGlyph(unheld->first);
    if (unheld->second.front() == unheld->first)
        return g;
    return tr("%1 turned on its side, which radial symmetry writes").arg(g);
}

} // namespace bw
