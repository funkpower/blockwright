#include "layers_dock.h"

#include "document.h"
#include "generator_form.h"
#include "help_text.h"
#include "item_check_style.h"
#include "row_tree.h"

#include <QAction>
#include <QActionGroup>
#include <QContextMenuEvent>
#include <QCursor>
#include <QMenu>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QScopedValueRollback>
#include <QStyledItemDelegate>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace bw {

namespace {

constexpr int kIdRole = Qt::UserRole;

QString kindLabel(LayerKind kind) {
    switch (kind) {
    case LayerKind::Cells: return LayersDock::tr("Cells");
    case LayerKind::Pixels: return LayersDock::tr("Pixels");
    case LayerKind::Text: return LayersDock::tr("Text");
    case LayerKind::Generator: return LayersDock::tr("Generator");
    case LayerKind::Reference: return LayersDock::tr("Reference");
    }
    return {};
}

// What the kind holds, which tools paint it, how it composites and exports.
QString kindToolTip(LayerKind kind) { return help::plainText(help::layerText(kind)); }

Qt::CheckState checkState(bool on) { return on ? Qt::Checked : Qt::Unchecked; }

// The Style column has nothing to edit in place: a double-click there opens
// the Layer Style dialog instead.
class NoEditor : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget*, const QStyleOptionViewItem&, const QModelIndex&) const override { return nullptr; }
};

bool canHoldStyle(const Layer& layer) {
    const LayerKind k = layer.props.kind;
    return k == LayerKind::Cells || k == LayerKind::Pixels || (k == LayerKind::Text && layer.props.text);
}

QString effectsLabel(const TextStyle& style) {
    QStringList on;
    for (const Effect& e : style.effects)
        if (e.enabled)
            on << QString::fromLatin1(effectKindName(e.kind()));
    return on.isEmpty() ? LayersDock::tr("every effect off") : on.join(QStringLiteral(", "));
}

// A tree whose rows can be dragged, but whose drop is not performed by Qt:
// the dock asks the document to move the layer and the rows follow.
class DragTree : public RowTree {
public:
    DragTree(int rows, std::function<void(int, int)> drop, std::function<void(QTreeWidgetItem*, const QPoint&)> menu)
        : RowTree(rows), drop_(std::move(drop)), menu_(std::move(menu)) {}

protected:
    // The row menu. A right-click arrives from the viewport in its
    // coordinates; the Menu key arrives at the tree itself with a position in
    // the tree's coordinates (QWidgetWindow takes it from the focus widget's
    // ImCursorRectangle), so for the keyboard the row is the current one.
    void contextMenuEvent(QContextMenuEvent* e) override {
        QTreeWidgetItem* item = e->reason() == QContextMenuEvent::Keyboard ? currentItem() : itemAt(e->pos());
        if (!item) {
            e->ignore();
            return;
        }
        e->accept();
        menu_(item, e->globalPos());
    }

    void dropEvent(QDropEvent* e) override {
        const QList<QTreeWidgetItem*> held = selectedItems();
        if (held.isEmpty() || e->source() != this) {
            e->ignore();
            return;
        }
        const int from = indexOfTopLevelItem(held.first());
        const QModelIndex at = indexAt(e->position().toPoint());
        int before = topLevelItemCount();
        if (at.isValid())
            before = at.row() + (dropIndicatorPosition() == BelowItem ? 1 : 0);
        // Never the base dropEvent: drop_ moves the layer and the dock rebuilds
        // every row from the document inside this call, so Qt must not touch
        // the rows afterwards. IgnoreAction keeps QDrag from removing the source.
        e->setDropAction(Qt::IgnoreAction);
        e->accept();
        stopAutoScroll();
        viewport()->update();
        drop_(from, before);
    }

private:
    std::function<void(int, int)> drop_;
    std::function<void(QTreeWidgetItem*, const QPoint&)> menu_;
};

QString modeLabel(LayerMode mode) {
    switch (mode) {
    case LayerMode::Normal: return LayersDock::tr("Normal");
    case LayerMode::CharsOnly: return LayersDock::tr("Chars only");
    case LayerMode::ColoursOnly: return LayersDock::tr("Colours only");
    }
    return {};
}

// The Mode cell's text, short so the name keeps its room.
QString modeCell(LayerMode mode) {
    switch (mode) {
    case LayerMode::Normal: return LayersDock::tr("Norm");
    case LayerMode::CharsOnly: return LayersDock::tr("Chars");
    case LayerMode::ColoursOnly: return LayersDock::tr("Colour");
    }
    return {};
}

// A screen reader's description of each column of a row or of the header is
// what its tooltip says.
void describeByToolTips(QTreeWidgetItem* item) {
    for (int c = 0; c < item->columnCount(); ++c)
        item->setData(c, Qt::AccessibleDescriptionRole, item->toolTip(c));
}

constexpr LayerMode kModes[] = {LayerMode::Normal, LayerMode::CharsOnly, LayerMode::ColoursOnly};

} // namespace

LayersDock::LayersDock(Document* doc, QWidget* parent)
    : QWidget(parent), doc_(doc), tree_(new DragTree(
          6, [this](int from, int before) { moveRow(from, before); },
          [this](QTreeWidgetItem* item, const QPoint& global) {
              if (QMenu* m = rowMenu(layerOf(item)))
                  m->popup(global);
          })) {
    tree_->setObjectName(QStringLiteral("layerList"));
    tree_->setColumnCount(6);
    tree_->setHeaderLabels({tr("Layer"), tr("L"), tr("A"), tr("M"), tr("Kind"), tr("fx")});
    tree_->header()->setMinimumSectionSize(20);
    // What a screen reader says for each header: the short labels are for the eye.
    const std::pair<int, QString> spoken[] = {{LockColumn, tr("Lock")},
                                              {AlphaLockColumn, tr("Alpha Lock")},
                                              {ModeColumn, tr("Mode")},
                                              {StyleColumn, tr("Style")}};
    for (const auto& [column, name] : spoken)
        tree_->headerItem()->setData(column, Qt::AccessibleTextRole, name);
    tree_->headerItem()->setToolTip(NameColumn, tr("Layer: its box shows or hides it; double-click its name to rename it"));
    tree_->headerItem()->setToolTip(KindColumn, tr("Kind of layer"));
    tree_->headerItem()->setToolTip(StyleColumn, tr("Layer style: double-click a cell to edit it"));
    tree_->headerItem()->setToolTip(LockColumn, tr("Lock: no tool edits the layer"));
    tree_->headerItem()->setToolTip(AlphaLockColumn, tr("Alpha lock: the tools paint only the layer's opaque cells or pixels"));
    tree_->headerItem()->setToolTip(ModeColumn, tr("Mode: Normal, Chars only or Colours only; right-click a row, or double-click a cell here, to change it"));
    describeByToolTips(tree_->headerItem());
    tree_->setDragEnabled(true);
    tree_->setAcceptDrops(true);
    tree_->setDragDropMode(QAbstractItemView::InternalMove);
    tree_->setDropIndicatorShown(true);
    // Only the name is edited in place; every other cell is a check box, a label or opens its own dialog.
    for (int column : {int(LockColumn), int(AlphaLockColumn), int(ModeColumn), int(KindColumn)})
        tree_->setItemDelegateForColumn(column, new NoEditor(tree_));
    tree_->setItemDelegateForColumn(StyleColumn, new NoEditor(tree_));
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    fixItemChecks(tree_);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(LockColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(AlphaLockColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(ModeColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(KindColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(StyleColumn, QHeaderView::ResizeToContents);
    tree_->setToolTip(tr("The layers, top first. The current row is the layer the tools edit; "
                         "its box shows or hides it, double-click its name to rename it"));

    const auto action = [this](const QString& text, const char* name, const QString& tip, auto slot) {
        auto* a = new QAction(text, this);
        a->setObjectName(QString::fromLatin1(name));
        a->setToolTip(tip);
        a->setStatusTip(tip);  // New Cells and New Pixels get one line of theirs below
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    newCells_ = action(tr("New &Cells Layer"), "newCellsLayer",
                       tr("Add a Cells layer above the active layer.\n%1").arg(kindToolTip(LayerKind::Cells)),
                       [this] { doc_->addLayer(LayerKind::Cells); });
    newPixels_ = action(tr("New &Pixels Layer"), "newPixelLayer",
                        tr("Add a Pixels layer above the active layer.\n%1").arg(kindToolTip(LayerKind::Pixels)),
                        [this] { doc_->addLayer(LayerKind::Pixels); });
    delete_ = action(tr("&Delete Layer"), "deleteLayer", tr("Delete the active layer"),
                     [this] { doc_->removeLayer(doc_->activeLayer()); });
    raise_ = action(tr("&Raise Layer"), "raiseLayer", tr("Move the active layer up one"), [this] {
        if (const auto i = doc_->layers().indexOf(doc_->activeLayer()))
            doc_->moveLayer(doc_->activeLayer(), *i + 1);
    });
    lower_ = action(tr("&Lower Layer"), "lowerLayer", tr("Move the active layer down one"), [this] {
        if (const auto i = doc_->layers().indexOf(doc_->activeLayer()); i && *i > 0)
            doc_->moveLayer(doc_->activeLayer(), *i - 1);
    });

    // The hint's half for each kind, in the status bar while the item is
    // under the pointer in the Layer menu.
    newCells_->setStatusTip(tr("Add a Cells layer above the active layer: glyphs and shades"));
    newPixels_->setStatusTip(tr("Add a Pixels layer above the active layer: half-block drawing"));

    // Short labels and arrows, so the dock stays narrow.
    newCells_->setIconText(tr("+ Cells"));
    newPixels_->setIconText(tr("+ Pixels"));
    delete_->setIconText(tr("Delete"));
    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    for (QAction* a : {newCells_, newPixels_, delete_, raise_, lower_}) {
        auto* b = new QToolButton;
        b->setDefaultAction(a);
        b->setObjectName(a->objectName() + QStringLiteral("Button"));
        if (a == raise_)
            b->setArrowType(Qt::UpArrow);
        else if (a == lower_)
            b->setArrowType(Qt::DownArrow);
        buttons->addWidget(b);
    }
    buttons->addStretch();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(tree_);
    auto* hint = new QLabel(tr("Cells: glyphs and shades. Pixels: half-block drawing."));
    hint->setObjectName(QStringLiteral("layerKindHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addLayout(buttons);
    form_ = new GeneratorForm(doc_);
    layout->addWidget(form_);

    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        const QScopedValueRollback<int> guard(handling_, handling_ + 1);
        if (const LayerId id = layerOf(item); id && id != doc_->activeLayer())
            doc_->setActiveLayer(id);
    });
    connect(tree_, &QTreeWidget::itemChanged, this, &LayersDock::itemChanged);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
        const LayerId id = layerOf(item);
        if (column == ModeColumn) {
            if (QMenu* m = rowMenu(id))
                m->popup(QCursor::pos());
            return;
        }
        if (column != StyleColumn)
            return;
        if (const Layer* l = doc_->layers().find(id); l && canHoldStyle(*l))
            emit styleRequested(id);
    });
    connect(doc_, &Document::layersChanged, this, &LayersDock::sync);
    connect(doc_, &Document::activeLayerChanged, this, &LayersDock::sync);
    sync();
}

LayerId LayersDock::layerOf(const QTreeWidgetItem* item) {
    return item ? item->data(NameColumn, kIdRole).value<LayerId>() : 0;
}

void LayersDock::sync() {
    const QSignalBlocker block(tree_);
    const LayerStack& stack = doc_->layers();
    const auto n = stack.size();
    bool same = tree_->topLevelItemCount() == int(n);
    for (std::size_t row = 0; same && row < n; ++row)
        same = layerOf(tree_->topLevelItem(int(row))) == stack[n - 1 - row].props.id;
    if (!same && handling_) {
        // a change from one of the tree's own signals took a layer away or
        // added one (the Text tool's empty layer, taken back before the
        // change): the rows are rebuilt once the signal's handler is done
        // with its row
        if (!syncQueued_) {
            syncQueued_ = true;
            QMetaObject::invokeMethod(
                this,
                [this] {
                    syncQueued_ = false;
                    sync();
                },
                Qt::QueuedConnection);
        }
        return;
    }
    if (!same) {
        tree_->clear();
        for (std::size_t row = 0; row < n; ++row) {
            auto* item = new QTreeWidgetItem(tree_);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsUserCheckable |
                           Qt::ItemIsDragEnabled);
        }
    }
    for (std::size_t row = 0; row < n; ++row) {
        QTreeWidgetItem* item = tree_->topLevelItem(int(row));
        fill(item, stack[n - 1 - row]);
        if (layerOf(item) == doc_->activeLayer())
            tree_->setCurrentItem(item);
    }
    updateActions();
}

void LayersDock::fill(QTreeWidgetItem* item, const Layer& layer) {
    const LayerProperties& p = layer.props;
    item->setData(NameColumn, kIdRole, QVariant::fromValue<LayerId>(p.id));
    item->setText(NameColumn, QString::fromStdString(p.name));
    item->setCheckState(NameColumn, checkState(p.visible));
    item->setCheckState(LockColumn, checkState(p.locked));
    item->setText(LockColumn, QString());
    item->setText(AlphaLockColumn, QString());
    item->setCheckState(AlphaLockColumn, checkState(p.alphaLocked));
    item->setText(ModeColumn, p.kind == LayerKind::Pixels ? QString() : modeCell(p.mode));
    item->setData(ModeColumn, Qt::AccessibleTextRole,
                  p.kind == LayerKind::Pixels ? tr("No mode") : tr("Mode: %1").arg(modeLabel(p.mode)));
    // The boxes' state is their check state; the name says which box it is.
    item->setData(LockColumn, Qt::AccessibleTextRole, tr("Lock"));
    item->setData(AlphaLockColumn, Qt::AccessibleTextRole, tr("Alpha lock"));
    item->setToolTip(ModeColumn, p.kind == LayerKind::Pixels
                                     ? tr("A Pixels layer has no mode")
                                     : tr("Mode: Normal draws the layer's cells; Chars only takes its glyphs and keeps "
                                          "the colours below; Colours only takes its colours and keeps the glyphs "
                                          "below. Right-click the row or double-click here to change it"));
    item->setToolTip(LockColumn, tr("Lock: no tool edits the layer"));
    item->setText(KindColumn, kindLabel(p.kind));
    item->setToolTip(KindColumn, kindToolTip(p.kind));
    item->setText(StyleColumn, p.style ? QStringLiteral("fx") : QString());
    item->setToolTip(StyleColumn, p.style ? tr("Layer style: %1; double-click to edit it").arg(effectsLabel(*p.style))
                                  : canHoldStyle(layer) ? tr("No layer style; double-click to add one")
                                                        : tr("This layer can't have a layer style"));
    item->setToolTip(NameColumn, tr("Shown or hidden; double-click to rename"));
    item->setToolTip(AlphaLockColumn, p.kind == LayerKind::Pixels
                                          ? tr("Alpha lock: the tools paint only the layer's opaque pixels")
                                          : tr("Alpha lock: the tools paint only the layer's opaque cells"));
    describeByToolTips(item);
}

void LayersDock::moveRow(int from, int before) {
    const LayerStack& stack = doc_->layers();
    const int n = int(stack.size());
    if (from < 0 || from >= n)
        return;
    before = std::clamp(before, 0, n);
    const int to = before > from ? before - 1 : before;  // the row the layer ends on
    const LayerId id = stack[std::size_t(n - 1 - from)].props.id;
    if (id != doc_->activeLayer())
        doc_->setActiveLayer(id);
    doc_->moveLayer(id, std::size_t(n - 1 - to));
}

QMenu* LayersDock::rowMenu(LayerId id) {
    const Layer* layer = doc_->layers().find(id);
    if (!layer)
        return nullptr;
    auto* menu = new QMenu(tree_);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* lock = menu->addAction(tr("&Lock"));
    lock->setObjectName(QStringLiteral("layerLock"));
    lock->setCheckable(true);
    lock->setChecked(layer->props.locked);
    connect(lock, &QAction::triggered, this, [this, id](bool on) { doc_->setLayerLocked(id, on); });
    menu->addSeparator();
    auto* group = new QActionGroup(menu);
    for (const LayerMode m : kModes) {
        auto* a = menu->addAction(tr("Mode: %1").arg(modeLabel(m)));
        a->setObjectName(QStringLiteral("layerMode%1").arg(int(m)));
        a->setCheckable(true);
        a->setChecked(layer->props.mode == m);
        a->setEnabled(layer->props.kind != LayerKind::Pixels);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, id, m] { doc_->setLayerMode(id, m); });
    }
    return menu;
}

void LayersDock::updateActions() {
    const LayerStack& stack = doc_->layers();
    const auto i = stack.indexOf(doc_->activeLayer());
    delete_->setEnabled(i && stack.size() > 1);
    raise_->setEnabled(i && *i + 1 < stack.size());
    lower_->setEnabled(i && *i > 0);
}

void LayersDock::itemChanged(QTreeWidgetItem* item, int column) {
    const QScopedValueRollback<int> guard(handling_, handling_ + 1);
    const LayerId id = layerOf(item);
    const Layer* layer = doc_->layers().find(id);
    if (!layer)
        return;
    if (column == NameColumn) {
        const bool visible = item->checkState(NameColumn) == Qt::Checked;
        if (visible != layer->props.visible)
            doc_->setLayerVisible(id, visible);
        else if (item->text(NameColumn) != QString::fromStdString(layer->props.name))
            doc_->renameLayer(id, item->text(NameColumn));
    } else if (column == LockColumn) {
        doc_->setLayerLocked(id, item->checkState(LockColumn) == Qt::Checked);
    } else if (column == AlphaLockColumn) {
        doc_->setLayerAlphaLocked(id, item->checkState(AlphaLockColumn) == Qt::Checked);
    }
    // A refused change (an empty name) puts the row back.
    if (const Layer* now = doc_->layers().find(id)) {
        const QSignalBlocker block(tree_);
        fill(item, *now);
    }
}

} // namespace bw
