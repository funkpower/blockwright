#pragma once

// The document's undo history (PLAN §4, Undo): QUndoStack's behaviour for
// push, merge, undo, redo, setIndex, obsolete steps and the clean state,
// plus a memory budget. QUndoStack only bounds its history by a step count
// set while it is empty, and can't drop its oldest steps otherwise.

#include <QObject>
#include <QString>
#include <QUndoCommand>

#include <cstdint>
#include <vector>

class QAction;

namespace bw {

// A step that knows about how many bytes it holds beyond the command
// itself: its cell deltas, cell copies and strings.
class UndoStep : public QUndoCommand {
public:
    using QUndoCommand::QUndoCommand;
    virtual std::int64_t bytes() const = 0;
};

class UndoStack : public QObject {
    Q_OBJECT
public:
    // The history's memory budget (PLAN §4, Undo).
    static constexpr std::int64_t kDefaultBudget = std::int64_t{512} * 1024 * 1024;
    // What any step counts for over its own bytes(): the command, its text
    // and the stack's bookkeeping.
    static constexpr std::int64_t kStepOverhead = 256;

    explicit UndoStack(QObject* parent = nullptr);
    ~UndoStack() override;

    // As QUndoStack::push, then the budget: while the steps, done and
    // undone, hold more than it, the oldest done step is deleted, so undo
    // stops above it. The newest step is always kept.
    void push(QUndoCommand* cmd);
    void undo();
    void redo();
    void setIndex(int idx);
    void clear();

    int count() const { return int(commands_.size()); }
    int index() const { return index_; }
    const QUndoCommand* command(int index) const;
    bool canUndo() const { return index_ > 0; }
    bool canRedo() const { return index_ < count(); }
    QString undoText() const;
    QString redoText() const;
    QString text(int idx) const;

    // The clean state is the index save set; -1 once that step has gone
    // (resetClean, a step under it changed, or the budget dropped it), and
    // then undo can't make the document clean.
    bool isClean() const { return index_ == clean_; }
    int cleanIndex() const { return clean_; }
    void setClean() { setIndexPrivate(index_, true); }
    void resetClean();

    std::int64_t budget() const { return budget_; }
    // Sets the budget (tests) and applies it now.
    void setBudget(std::int64_t bytes);
    // Every step's bytes, done and undone, as last counted.
    std::int64_t bytes() const { return total_; }
    // Counts `cmd`'s bytes again after it changed on the stack (a generator
    // run landing in its step), and applies the budget.
    void stepChanged(const QUndoCommand* cmd);

    // As QUndoStack's: an action that undoes (redoes), enabled while there
    // is a step to, named "<prefix> <step>".
    QAction* createUndoAction(QObject* parent, const QString& prefix) const;
    QAction* createRedoAction(QObject* parent, const QString& prefix) const;

signals:
    void indexChanged(int idx);
    void cleanChanged(bool clean);
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);
    void undoTextChanged(const QString& undoText);
    void redoTextChanged(const QString& redoText);

private:
    static std::int64_t measure(const QUndoCommand* cmd);
    void setIndexPrivate(int idx, bool clean);
    void emitIndexSignals();
    // Deletes the step at `i` (obsolete), as QUndoStack does.
    void takeAt(int i);
    void fitBudget();

    std::vector<QUndoCommand*> commands_;
    std::vector<std::int64_t> sizes_;
    int index_ = 0;
    int clean_ = 0;
    std::int64_t budget_ = kDefaultBudget;
    std::int64_t total_ = 0;
};

} // namespace bw
