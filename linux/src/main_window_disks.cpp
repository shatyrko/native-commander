/// Taking disks out: a stick, a card, an external disk.

#include "main_window.h"

#include "dialog.h"
#include "disks.h"
#include "eject_dialog.h"
#include "format.h"
#include "notice.h"
#include "places.h"
#include "shelf.h"
#include "terminal_panel.h"

#include <QFuture>
#include <QPromise>
#include <QThread>

using namespace Qt::StringLiterals;

void MainWindow::addDiskCommands() {
    // The disk that the person means: the line with the keys in Places, or where the pane is. A
    // server is let go in the same way.
    const auto connected = [this] {
        if (const auto server = m_places->serverWithKeys())
            return server;
        return m_places->removableWithKeys() ? std::nullopt
                                             : m_places->serverWith(active()->folder());
    };
    const auto wanted = [this] {
        if (const auto disk = m_places->removableWithKeys())
            return disk;
        if (const auto disk = m_places->removableWith(active()->folder()))
            return disk;
        return m_places->onlyRemovable();
    };
    Command &command =
        m_commands.add(u"go.eject"_s, tr("Go"), tr("Eject or Disconnect"), Icon::Eject, u"Ctrl+E"_s,
                       [this, wanted, connected] {
                           if (const auto server = connected())
                               disconnectServer(server->root, nameOfServer(server->server), false);
                           else if (const auto disk = wanted())
                               eject(disk->path);
                       });
    command.possible = [wanted, connected] {
        return connected().has_value() || wanted().has_value();
    };
    command.reason = [this] {
        return m_places->hasRemovable() ? tr("Go to the disk that is to be ejected")
                                        : tr("There is no disk that could be ejected");
    };
}

void MainWindow::eject(const QByteArray &mounted) {
    const auto disk = m_places->removableWith(mounted);
    tryToEject(mounted, disk ? disk->name : readable(nameOf(mounted)));
}

void MainWindow::tryToEject(const QByteArray &mounted, const QString &name) {
    if (m_ejecting.contains(mounted))
        return;
    m_ejecting.insert(mounted);
    m_places->setEjecting(mounted, true);
    const bool hadDialog = !m_ejectDialog.isNull();
    // A shell of our own that only waits there is not worth a question.
    m_terminal->leaveDisk(mounted, homeFolder());
    auto promise = std::make_shared<QPromise<Ejection>>();
    promise->future().then(this, [this, mounted, name, hadDialog](const Ejection &ejection) {
        m_ejecting.remove(mounted);
        m_places->setEjecting(mounted, false);
        if (ejection.outcome == Ejection::Outcome::InUse && m_ejectDialog) {
            m_ejectDialog->stillInUse(ejection.inUse);
            return;
        }
        if (ejection.outcome == Ejection::Outcome::InUse) {
            // The person has closed the dialog meanwhile, so the disk stays in.
            if (hadDialog)
                return;
            m_ejectDialog = new EjectDialog(this, name, ejection.inUse);
            connect(m_ejectDialog, &EjectDialog::tryWanted, this,
                    [this, mounted, name] { tryToEject(mounted, name); });
            m_ejectDialog->open();
            return;
        }
        if (m_ejectDialog)
            m_ejectDialog->done();
        if (ejection.outcome == Ejection::Outcome::Done)
            ejected(mounted, name);
        else
            showProblem(this, tr("“%1” could not be ejected").arg(name), ejection.reason);
    });
    // Storing everything on a slow stick takes long, and the threads of the pool have other work.
    QThread *thread = QThread::create([promise, mounted] {
        promise->start();
        promise->addResult(ejectDisk(mounted));
        promise->finish();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void MainWindow::ejected(const QByteArray &mounted, const QString &name) {
    for (Pane *pane : std::as_const(m_panes))
        pane->leaveDisk(mounted);
    m_shelf->look();
    m_places->askForDisks();
    m_notice->show(tr("“%1” can be taken out now").arg(name));
}
