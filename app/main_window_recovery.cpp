// Crash recovery in the window (PLAN §11, Autosave and recovery; #708): the
// recovery copy kept while the document has unsaved changes, and the offer
// at launch to restore the copies a window that is gone left behind.

#include "main_window.h"

#include "message_box.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QUndoStack>

#include <utility>

namespace bw {

void MainWindow::createRecovery() {
    recoveryTimer_ = new QTimer(this);
    recoveryTimer_->setSingleShot(true);
    connect(recoveryTimer_, &QTimer::timeout, this, &MainWindow::writeRecovery);
    // Every edit, its undo and redo move the stack's index; what changes
    // outside the stack (open, new, the light, a save under another name)
    // says so itself.
    connect(doc_.undoStack(), &QUndoStack::indexChanged, this, &MainWindow::recoveryChanged);
    connect(&doc_, &Document::reset, this, &MainWindow::recoveryChanged);
    connect(&doc_, &Document::lightChanged, this, &MainWindow::recoveryChanged);
    connect(&doc_, &Document::pathChanged, this, &MainWindow::recoveryChanged);
    connect(&doc_, &Document::reset, this, [this] { restoredStamp_.reset(); });
    connect(&doc_, &Document::fileWritten, this, [this](const QString& path) {
        recovery_.fileWritten(path);
        if (path == restoredPath_)
            restoredStamp_.reset();
        // a save that leaves the document modified (flattened) still
        // changes the stamp the copy carries
        if (path == doc_.path() && doc_.isModified())
            recoveryChanged();
    });
    connect(&doc_, &Document::modifiedChanged, this, [this](bool modified) {
        if (modified) {
            recoveryChanged();
            return;
        }
        // Saved whole, undone back to the saved state, or replaced: the
        // file on disk is the document again.
        recovery_.remove();
        recoveryTimer_->stop();
        recoveryStale_ = false;
    });
}

void MainWindow::recoveryChanged() {
    recoveryStale_ = true;
    // Not restarted by later changes, so steady drawing still gets a copy
    // every interval.
    if (!recoveryTimer_->isActive())
        recoveryTimer_->start(recovery::interval());
}

void MainWindow::writeRecovery() {
    if (!doc_.isModified()) {
        recovery_.remove();
        recoveryStale_ = false;
        return;
    }
    if (!recoveryStale_)
        return;
    QString error;
    if (recovery_.write(doc_.project(), doc_.path(), doc_.form(), &error)) {
        recoveryStale_ = false;
        return;
    }
    statusBar()->showMessage(tr("Could not write the recovery copy: %1").arg(error), 5000);
    recoveryTimer_->start(recovery::interval());
}

bool MainWindow::restoreRecovery(recovery::Orphan& orphan, QString* error) {
    project::Project p;
    if (!Document::readProject(orphan.file, &p, error))
        return false;
    if (!takeProject(std::move(p), orphan.originalPath, orphan.form, error))
        return false;
    restoredPath_ = orphan.originalPath;
    restoredStamp_ = orphan.originalStamp;
    doc_.markUnsaved();
    // The window's own copy first: the orphan goes only once a copy this
    // window owns holds the same work.
    if (restoredStamp_)
        recovery_.keepStamp(restoredPath_, *restoredStamp_);
    QString why;
    if (recovery_.write(doc_.project(), doc_.path(), doc_.form(), &why)) {
        recoveryStale_ = false;
        recoveryTimer_->stop();
        recovery::discard(orphan);
    } else {
        statusBar()->showMessage(tr("Could not write the recovery copy: %1").arg(why), 5000);
    }
    return true;
}

bool MainWindow::restoredOriginalChanged(const QString& path) {
    if (!restoredStamp_ || path != restoredPath_ || recovery::stampOf(path) == *restoredStamp_)
        return false;
    const auto answer =
        bw::warning(this, tr("Save"),
                    tr("%1 has changed since the recovery copy was made from it. Save over it anyway?")
                        .arg(QDir::toNativeSeparators(path)),
                    QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
    return answer != QMessageBox::Save;
}

bool MainWindow::offerRecovery() {
    std::vector<recovery::Orphan> found = recovery::orphans();
    for (recovery::Orphan& o : found) {
        const QString name = o.originalPath.isEmpty()
                                 ? tr("an untitled document")
                                 : QFileInfo(o.originalPath).fileName();
        const QString when = QLocale().toString(o.written, QLocale::ShortFormat);
        QMessageBox box(QMessageBox::Question, QString(), QString(), QMessageBox::NoButton, promptParent());
        box.setObjectName(QStringLiteral("recoveryBox"));
        const QString target = o.originalPath.isEmpty()
                                   ? tr("Restore opens it unsaved and untitled.")
                                   : tr("Restore opens it unsaved, to be saved to %1.")
                                         .arg(QDir::toNativeSeparators(o.originalPath));
        setBoxText(&box, tr("Recover Unsaved Changes"),
                   tr("Blockwright closed without saving the changes to %1. A copy written %2 can be restored.")
                       .arg(name, when),
                   target + QLatin1Char(' ') +
                       tr("Discard deletes the copy; Not Now keeps it for the next start."));
        QPushButton* restore = box.addButton(tr("Restore"), QMessageBox::AcceptRole);
        restore->setObjectName(QStringLiteral("restore"));
        QPushButton* discard = box.addButton(QMessageBox::Discard);
        discard->setObjectName(QStringLiteral("discard"));
        QPushButton* later = box.addButton(tr("Not Now"), QMessageBox::RejectRole);
        later->setObjectName(QStringLiteral("notNow"));
        box.setDefaultButton(restore);
        box.setEscapeButton(later);
        box.exec();
        if (box.clickedButton() == discard) {
            recovery::discard(o);
            continue;
        }
        if (box.clickedButton() != restore)
            continue;
        QString error;
        if (restoreRecovery(o, &error))
            return true;
        bw::warning(promptParent(), tr("Recover Unsaved Changes"),
                    tr("Could not restore %1:\n%2").arg(QDir::toNativeSeparators(o.file), error));
    }
    return false;
}

} // namespace bw
