#pragma once
// Takes an AI agent's tool calls for the open document over the live link
// (mcp/link.h, PLAN §9): the tools are mcp/tools.h's, the same as for a
// file, and each edit is one undo step of the document. Off until turned on.

#include "link.h"

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <map>
#include <set>

namespace bw {

class CanvasView;
class Document;

class AgentLink : public QObject {
    Q_OBJECT
public:
    // What the window decides: why an edit can't be taken now (empty: it
    // can), and a save to the document's own file with no dialog, which
    // returns why not (empty: saved).
    struct Window {
        std::function<QString()> busy;
        std::function<QString()> save;
    };
    AgentLink(Document* doc, CanvasView* view, Window window, QObject* parent = nullptr);

    bool setOn(bool on, QString* error);
    bool on() const { return server_.listening(); }
    QStringList agents() const { return server_.clients(); }

signals:
    void agentsChanged();

private:
    class OpenDocument;
    QString revision() const;

    Document* doc_;
    CanvasView* view_;
    Window window_;
    bwmcp::LinkServer server_;
    QString session_;  // tells this window's revisions from another's
    std::uint64_t changes_ = 1;
    std::uint64_t lastStep_ = 0;
    std::map<int, std::set<std::uint64_t>> steps_;  // the undo steps each connection made
};

} // namespace bw
