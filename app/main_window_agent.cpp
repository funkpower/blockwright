// MainWindow's live link for an AI agent (agent_link.h, PLAN §9): the setting,
// the status bar's word on who is connected, and when an edit or a save is
// refused rather than asked about.
#include "main_window.h"

#include "agent_link.h"
#include "blockwright/irc_read.h"
#include "canvas_view.h"
#include "layers_dock.h"
#include "select_tool.h"
#include "settings.h"
#include "text_tool.h"
#include "toolbox.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTreeWidget>

namespace bw {

namespace {

constexpr const char* kAllowAgentsKey = "agents/allow";

} // namespace

void MainWindow::createAgentLink() {
    agentLink_ = new AgentLink(&doc_, view_, {[this] { return agentEditProblem(); }, [this] { return agentSave(); }}, this);
    connect(agentLink_, &AgentLink::agentsChanged, this, &MainWindow::showAgents);
    connect(allowAgents_, &QAction::toggled, this, &MainWindow::setAgentsAllowed);
    if (appSettings()->value(QLatin1String(kAllowAgentsKey), false).toBool()) {
        const QSignalBlocker quiet(allowAgents_);
        QString error;
        allowAgents_->setChecked(agentLink_->setOn(true, &error));
        if (!error.isEmpty())
            statusBar()->showMessage(tr("AI agents can't connect: %1").arg(error), 8000);
        showAgents();
    }
}

void MainWindow::setAgentsAllowed(bool on) {
    QString error;
    if (!agentLink_->setOn(on, &error)) {
        statusBar()->showMessage(tr("AI agents can't connect: %1").arg(error), 8000);
        const QSignalBlocker quiet(allowAgents_);
        allowAgents_->setChecked(false);
        on = false;
    } else if (on) {
        appSettings()->setValue(QLatin1String(kAllowAgentsKey), true);
    } else {
        // off, the default, is kept as no entry
        appSettings()->remove(QLatin1String(kAllowAgentsKey));
    }
    showAgents();
}

void MainWindow::showAgents() {
    const QStringList agents = agentLink_->agents();
    agentLabel_->setVisible(agentLink_->on());
    agentLabel_->setText(agents.isEmpty()     ? tr("Agents: none connected")
                         : agents.size() == 1 ? tr("Agent connected: %1").arg(agents.first())
                                              : tr("%1 agents connected").arg(agents.size()));
    agentLabel_->setToolTip((agents.size() > 1 ? agents.join(QStringLiteral(", ")) + QLatin1Char('\n') : QString()).toHtmlEscaped() +
                            tr("An AI agent can see and edit the open piece. Edit > Allow AI Agents to Connect turns this off."));
}

QString MainWindow::agentEditProblem() const {
    if (QApplication::activeModalWidget())
        return tr("a dialog is open in the editor; try again when the person has closed it");
    if (QApplication::activePopupWidget())
        return tr("a menu is open in the editor; try again in a moment");
    if (view_->inDrag() || QApplication::mouseButtons() != Qt::NoButton)
        return tr("the person is drawing; try again in a moment");
    if (selectTool_->floating())
        return tr("the person is moving a floating selection; try again when it has landed");
    // an edit would end the person's, and their next key would go elsewhere
    if (const auto* text = qobject_cast<TextTool*>(tools_->find(QStringLiteral("text"))); text && (text->editing() || text->spot()))
        return tr("the person is typing with the Text tool; try again when they have finished (Esc, or another tool)");
    if (layers_->tree()->viewport()->findChild<QLineEdit*>())
        return tr("the person is renaming a layer; try again in a moment");
    return {};
}

QString MainWindow::agentSave() {
    const QString path = doc_.path();
    const FileForm form = doc_.form();
    if (path.isEmpty())
        return tr("the piece has no file yet; the person has to save it once, with File > Save As");
    if (form == FileForm::Ansi && (irc::isIrcTextName(QFile::encodeName(path).toStdString()) || !doc_.flatHoldsAll()))
        return tr("%1 can't hold the piece's layers and settings; the person can save it as a project with File > Save As")
            .arg(QFileInfo(path).fileName());
    if (restoredStamp_ && path == restoredPath_ && !(recovery::stampOf(path) == *restoredStamp_))
        return tr("the file has changed since the recovery copy was made from it; the person has to save it");
    QString error;
    if (!writeFile(path, form, &error, false, std::nullopt))
        return error;
    statusBar()->showMessage(tr("An agent saved %1").arg(path), 3000);
    return {};
}

} // namespace bw
