#pragma once
// MCP over stdio: JSON-RPC 2.0, one message a line.

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <istream>
#include <ostream>

namespace bwmcp {

// What a tool call is handed to.
using Caller = std::function<QJsonObject(const QString& tool, const QJsonObject& arguments)>;

struct Server {
    QString version;  // the program's
    Caller call;
    // Told the agent's name from its initialize, if it gives one.
    std::function<void(const QString& agent)> client = {};
};

// The answer to one message; empty for a notification.
QByteArray answer(const QByteArray& message, const Server& server);

// Answers every line of `in` on `out` until `in` ends. A line over
// kMaxMessageBytes is read past and refused.
void serve(std::istream& in, std::ostream& out, const Server& server);

} // namespace bwmcp
