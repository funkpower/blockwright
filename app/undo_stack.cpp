#include "undo_stack.h"

#include <QAction>

#include <algorithm>

namespace bw {

namespace {

// QUndoStack's action names: "<prefix> <step>", or the prefix alone.
void setPrefixedText(QAction* action, const QString& prefix, const QString& text) {
    QString s = prefix;
    if (!prefix.isEmpty() && !text.isEmpty())
        s.append(u' ');
    s.append(text);
    action->setText(s);
}

} // namespace

UndoStack::UndoStack(QObject* parent) : QObject(parent) {}

UndoStack::~UndoStack() {
    for (QUndoCommand* c : commands_)
        delete c;
}

std::int64_t UndoStack::measure(const QUndoCommand* cmd) {
    const auto* step = dynamic_cast<const UndoStep*>(cmd);
    return kStepOverhead + (step ? std::max<std::int64_t>(0, step->bytes()) : 0);
}

const QUndoCommand* UndoStack::command(int index) const {
    if (index < 0 || index >= count())
        return nullptr;
    return commands_[std::size_t(index)];
}

QString UndoStack::undoText() const {
    return index_ > 0 ? commands_[std::size_t(index_ - 1)]->actionText() : QString();
}

QString UndoStack::redoText() const {
    return index_ < count() ? commands_[std::size_t(index_)]->actionText() : QString();
}

QString UndoStack::text(int idx) const {
    return idx >= 0 && idx < count() ? commands_[std::size_t(idx)]->text() : QString();
}

void UndoStack::emitIndexSignals() {
    emit indexChanged(index_);
    emit canUndoChanged(canUndo());
    emit undoTextChanged(undoText());
    emit canRedoChanged(canRedo());
    emit redoTextChanged(redoText());
}

void UndoStack::setIndexPrivate(int idx, bool clean) {
    const bool wasClean = index_ == clean_;
    if (idx != index_) {
        index_ = idx;
        emitIndexSignals();
    }
    if (clean)
        clean_ = index_;
    const bool isNowClean = index_ == clean_;
    if (isNowClean != wasClean)
        emit cleanChanged(isNowClean);
}

void UndoStack::resetClean() {
    const bool wasClean = isClean();
    clean_ = -1;
    if (wasClean)
        emit cleanChanged(false);
}

void UndoStack::takeAt(int i) {
    total_ -= sizes_[std::size_t(i)];
    delete commands_[std::size_t(i)];
    commands_.erase(commands_.begin() + i);
    sizes_.erase(sizes_.begin() + i);
    if (clean_ > i)
        resetClean();
}

void UndoStack::push(QUndoCommand* cmd) {
    if (!cmd->isObsolete())
        cmd->redo();

    QUndoCommand* cur = index_ > 0 ? commands_[std::size_t(index_ - 1)] : nullptr;
    while (index_ < count()) {
        total_ -= sizes_.back();
        delete commands_.back();
        commands_.pop_back();
        sizes_.pop_back();
    }
    if (clean_ > index_)
        clean_ = -1;  // the clean state was a step undone and now gone

    const bool tryMerge = cur && cur->id() != -1 && cur->id() == cmd->id() && index_ != clean_;
    if (tryMerge && cur->mergeWith(cmd)) {
        delete cmd;
        if (cur->isObsolete()) {
            total_ -= sizes_.back();
            delete commands_.back();
            commands_.pop_back();
            sizes_.pop_back();
            setIndexPrivate(index_ - 1, false);
        } else {
            const std::int64_t size = measure(cur);
            total_ += size - sizes_.back();
            sizes_.back() = size;
            emitIndexSignals();
            fitBudget();
        }
    } else if (cmd->isObsolete()) {
        delete cmd;
    } else {
        const std::int64_t size = measure(cmd);
        commands_.push_back(cmd);
        sizes_.push_back(size);
        total_ += size;
        setIndexPrivate(index_ + 1, false);
        fitBudget();
    }
}

void UndoStack::undo() {
    if (index_ == 0)
        return;
    const int idx = index_ - 1;
    QUndoCommand* cmd = commands_[std::size_t(idx)];
    if (!cmd->isObsolete())
        cmd->undo();
    if (cmd->isObsolete())
        takeAt(idx);
    setIndexPrivate(idx, false);
}

void UndoStack::redo() {
    if (index_ == count())
        return;
    const int idx = index_;
    QUndoCommand* cmd = commands_[std::size_t(idx)];
    if (!cmd->isObsolete())
        cmd->redo();
    if (cmd->isObsolete()) {
        takeAt(idx);
        emit canRedoChanged(canRedo());
        emit redoTextChanged(redoText());
    } else {
        setIndexPrivate(index_ + 1, false);
    }
}

void UndoStack::setIndex(int idx) {
    idx = std::clamp(idx, 0, count());
    int i = index_;
    while (i < idx) {
        QUndoCommand* cmd = commands_[std::size_t(i)];
        if (!cmd->isObsolete())
            cmd->redo();
        if (cmd->isObsolete()) {
            takeAt(i);
            --idx;
        } else {
            ++i;
        }
    }
    while (i > idx) {
        QUndoCommand* cmd = commands_[std::size_t(--i)];
        cmd->undo();
        if (cmd->isObsolete())
            takeAt(i);
    }
    setIndexPrivate(idx, false);
}

void UndoStack::clear() {
    if (commands_.empty())
        return;
    const bool wasClean = isClean();
    for (QUndoCommand* c : commands_)
        delete c;
    commands_.clear();
    sizes_.clear();
    total_ = 0;
    index_ = 0;
    clean_ = 0;
    emit indexChanged(0);
    emit canUndoChanged(false);
    emit undoTextChanged(QString());
    emit canRedoChanged(false);
    emit redoTextChanged(QString());
    if (!wasClean)
        emit cleanChanged(true);
}

void UndoStack::setBudget(std::int64_t bytes) {
    budget_ = bytes;
    fitBudget();
}

void UndoStack::stepChanged(const QUndoCommand* cmd) {
    const auto it = std::find(commands_.begin(), commands_.end(), cmd);
    if (it == commands_.end())
        return;
    std::int64_t& size = sizes_[std::size_t(it - commands_.begin())];
    const std::int64_t now = measure(cmd);
    total_ += now - size;
    size = now;
    fitBudget();
}

// The oldest step goes while the steps hold more than the budget. Only a
// done step can go (the document has it applied, and one under the index
// is never redone over a state it wasn't made from), and never the newest.
// The document itself is as it was, so this moves the index by the steps
// dropped without an indexChanged; the clean state moves with it, or is
// gone with the step it was reached by.
void UndoStack::fitBudget() {
    int dropped = 0;
    while (total_ > budget_ && dropped < index_ && dropped < count() - 1) {
        total_ -= sizes_[std::size_t(dropped)];
        delete commands_[std::size_t(dropped)];
        ++dropped;
    }
    if (dropped == 0)
        return;
    commands_.erase(commands_.begin(), commands_.begin() + dropped);
    sizes_.erase(sizes_.begin(), sizes_.begin() + dropped);
    index_ -= dropped;
    if (clean_ != -1)
        clean_ = clean_ < dropped ? -1 : clean_ - dropped;
    if (index_ == 0) {
        emit canUndoChanged(false);
        emit undoTextChanged(QString());
    }
}

QAction* UndoStack::createUndoAction(QObject* parent, const QString& prefix) const {
    auto* action = new QAction(parent);
    action->setEnabled(canUndo());
    setPrefixedText(action, prefix, undoText());
    connect(this, &UndoStack::canUndoChanged, action, &QAction::setEnabled);
    connect(this, &UndoStack::undoTextChanged, action,
            [action, prefix](const QString& text) { setPrefixedText(action, prefix, text); });
    connect(action, &QAction::triggered, const_cast<UndoStack*>(this), &UndoStack::undo);
    return action;
}

QAction* UndoStack::createRedoAction(QObject* parent, const QString& prefix) const {
    auto* action = new QAction(parent);
    action->setEnabled(canRedo());
    setPrefixedText(action, prefix, redoText());
    connect(this, &UndoStack::canRedoChanged, action, &QAction::setEnabled);
    connect(this, &UndoStack::redoTextChanged, action,
            [action, prefix](const QString& text) { setPrefixedText(action, prefix, text); });
    connect(action, &QAction::triggered, const_cast<UndoStack*>(this), &UndoStack::redo);
    return action;
}

} // namespace bw
