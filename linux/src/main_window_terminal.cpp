/// The terminal below the panes: when it is there, and what goes back and forth between it and the
/// lists.

#include "main_window.h"

#include "dialog.h"
#include "format.h"
#include "notice.h"
#include "side_card.h"
#include "terminal_panel.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {
constexpr int motionTime = 150;
} // namespace

void MainWindow::addTerminalCommands() {
    const QString group = tr("Terminal");
    m_commands
        .add(u"terminal.toggle"_s, group, tr("Terminal"), Icon::Terminal, u"Ctrl+`"_s,
             [this] {
                 if (!m_terminalShown || !m_terminal->hasKeys()) {
                     setTerminalShown(true);
                     m_terminal->takeKeys();
                 } else {
                     setTerminalShown(false);
                 }
             })
        .on = [this] { return m_terminalShown; };
    m_commands.add(u"terminal.switch"_s, group, tr("Switch Between Files and Terminal"), Icon::Swap,
                   u"Ctrl+Shift+J"_s, [this] {
                       if (m_terminalShown && m_terminal->hasKeys()) {
                           setTerminalLarge(false);
                           list()->setFocus();
                       } else {
                           setTerminalShown(true);
                           m_terminal->takeKeys();
                       }
                   });
    m_commands.add(u"terminal.new"_s, group, tr("New Terminal"), Icon::Plus, {}, [this] {
        setTerminalShown(true, false);
        m_terminal->openTab(folderForTerminal());
        m_terminal->takeKeys();
    });
    m_commands.add(u"terminal.goHere"_s, group, tr("Go to This Folder in the Terminal"), Icon::Go,
                   u"Ctrl+Shift+G"_s, [this] { goInTerminal(); });
    m_commands
        .add(u"terminal.showFolder"_s, group, tr("Show the Terminal's Folder in the Pane"),
             Icon::FolderOpen, u"Ctrl+Shift+E"_s,
             [this] {
                 const QByteArray folder = m_terminal->current()->state().folder;
                 if (folder.isEmpty())
                     return;
                 setTerminalLarge(false);
                 active()->open(folder);
                 list()->setFocus();
             })
        .possible = [this] { return m_terminalShown && m_terminal->current(); };
    m_commands.add(u"terminal.insertPath"_s, group, tr("Insert Path into the Terminal"), Icon::Link,
                   u"Ctrl+Alt+Return"_s, [this] {
                       QList<QByteArray> paths = list()->chosenPaths();
                       if (paths.isEmpty())
                           paths << active()->folder();
                       setTerminalShown(true);
                       if (!m_terminal->current()->insertPaths(paths))
                           m_notice->show(
                               tr("A name contains characters that a terminal cannot take"));
                       m_terminal->takeKeys();
                   });
    m_commands
        .add(u"terminal.large"_s, group, tr("Large Terminal"), Icon::OnePane, u"Ctrl+Shift+M"_s,
             [this] {
                 const bool large = !m_terminalLarge;
                 setTerminalShown(true);
                 setTerminalLarge(large);
                 m_terminal->takeKeys();
             })
        .on = [this] { return m_terminalShown && m_terminalLarge; };
}

void MainWindow::setUpTerminal() {
    m_terminalCard = new SideCard(this);
    m_terminal = new TerminalPanel(m_store, m_commands, m_terminalCard);
    m_terminalCard->hide();
    connect(m_terminal, &TerminalPanel::newTabWanted, this,
            [this] { m_commands.run(u"terminal.new"_s); });
    connect(m_terminal, &TerminalPanel::hideWanted, this, [this] { setTerminalShown(false); });
    connect(m_terminal, &TerminalPanel::emptied, this, [this] { setTerminalShown(false); });
    connect(m_terminal, &TerminalPanel::keysTaken, this, [this](bool taken) {
        m_terminalCard->setOn(taken);
        for (Pane *pane : std::as_const(m_panes))
            pane->setKeysElsewhere(taken);
    });
    connect(m_terminal, &TerminalPanel::fileWanted, this, &MainWindow::openFile);
    connect(m_terminal, &TerminalPanel::linkWanted, this, [this](const TerminalView::Link &link) {
        if (!link.isThere())
            return;
        if (!link.isFile) {
            const QString address = QString::fromUtf8(link.target);
            if (!QDesktopServices::openUrl(QUrl(address)))
                showProblem(this, tr("No application can open this address"), address);
            return;
        }
        setTerminalLarge(false);
        if (QFileInfo(readable(link.target)).isDir())
            active()->open(link.target);
        else
            active()->reveal(link.target);
        list()->setFocus();
    });
    m_terminalMotion.setDuration(motionTime);
    m_terminalMotion.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_terminalMotion, &QVariantAnimation::valueChanged, this, &MainWindow::moveTerminal);
    connect(&m_terminalMotion, &QVariantAnimation::finished, this, [this] {
        if (!m_terminalShown)
            m_terminalCard->hide();
    });
}

/// An archive is no folder for a shell, but it lies in one.
QByteArray MainWindow::folderForTerminal() const {
    const QByteArray archive = active()->archive();
    return archive.isEmpty() ? active()->folder() : parentOf(archive);
}

/// `begin`: starts a shell if there is none yet.
void MainWindow::setTerminalShown(bool shown, bool begin) {
    if (shown && begin && m_terminal->tabCount() == 0)
        m_terminal->openTab(folderForTerminal());
    if (shown == m_terminalShown)
        return;
    const bool hadKeys = m_terminal->hasKeys();
    m_terminalShown = shown;
    // The panes take their new places at once, and only the card moves: that is one picture to push
    // around instead of several lists to lay out again and again.
    m_terminalMotion.stop();
    place();
    m_terminalCard->raise();
    if (m_started && isVisible()) {
        m_terminalMotion.setStartValue(shown ? 1.0 : 0.0);
        m_terminalMotion.setEndValue(shown ? 0.0 : 1.0);
        m_terminalMotion.start();
        moveTerminal(m_terminalMotion.startValue());
        m_terminalCard->show();
    } else {
        m_terminalCard->setVisible(shown);
    }
    if (!shown && hadKeys)
        list()->setFocus();
    m_toolbar->updateStates();
    saveState();
}

/// `away` is 0 when the card is in its place and 1 when it is below the window.
void MainWindow::moveTerminal(const QVariant &away) {
    const int way = height() - m_terminalPlace.top();
    m_terminalCard->move(m_terminalPlace.topLeft() + QPoint(0, qRound(away.toDouble() * way)));
}

void MainWindow::setTerminalLarge(bool large) {
    if (m_terminalLarge == large)
        return;
    // A pane that is hidden with the keys in it hands them to the next one, and that one wants to
    // be seen.
    if (large)
        m_terminal->takeKeys();
    m_terminalLarge = large;
    m_terminal->setLarge(large);
    place();
    m_toolbar->updateStates();
}

void MainWindow::goInTerminal() {
    const QByteArray folder = folderForTerminal();
    if (m_terminal->tabCount() == 0) {
        setTerminalShown(true);
        return;
    }
    setTerminalShown(true);
    const TerminalView *view = m_terminal->current();
    if (view->state().folder == folder)
        return;
    switch (m_terminal->current()->goTo(folder)) {
    case NC_WENT:
        break;
    case NC_WENT_NOT_NAME:
        m_notice->show(tr("The name contains characters that a terminal cannot take"));
        break;
    case NC_WENT_NOT_BUSY:
        m_notice->show(tr("“%1” is running in the terminal").arg(view->state().program),
                       tr("New Terminal"), [this] { m_commands.run(u"terminal.new"_s); });
        break;
    }
}

bool MainWindow::askAboutTerminals() {
    const QStringList running = m_terminal->running();
    if (running.isEmpty())
        return true;
    askToConfirm(this,
                 running.size() == 1
                     ? tr("“%1” is still running in the terminal").arg(running.constFirst())
                     : tr("%1 programs are still running in terminals").arg(running.size()),
                 tr("Quitting ends what runs there."), running.size() > 1 ? running : QStringList(),
                 tr("Quit Now"), Button::Kind::Danger, [this] {
                     m_quitAnyway = true;
                     close();
                 });
    return false;
}
