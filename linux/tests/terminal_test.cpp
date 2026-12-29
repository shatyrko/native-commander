#include "dialog.h"
#include "menu.h"
#include "notice.h"
#include "side_card.h"
#include "terminal_colors.h"
#include "terminal_panel.h"
#include "window_fixture.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDropEvent>
#include <QMimeData>
#include <QScopeGuard>
#include <QTimer>

#include <type_traits>

/// The terminal below the panes, with a real shell in it.
class TerminalTest : public WindowFixture {
    Q_OBJECT

    TerminalPanel *panel() const { return m_window->terminal(); }
    TerminalView *view() const { return panel()->current(); }
    QString text() const { return view() ? view()->text() : u"(no terminal)"_s; }

    /// The shell is ready for the next command.
    bool waits() const { return view() && text().trimmed().endsWith(u'%'); }
    void openTerminal() {
        run("terminal.toggle");
        QVERIFY(view());
        QTRY_VERIFY(waits());
    }
    void enter(const QString &command) const {
        type(command);
        key(Qt::Key_Return);
    }
    QByteArray folderOfShell() const { return view()->state().folder; }
    QString said() const {
        const auto *notice = m_window->findChild<Notice *>();
        return notice->isVisible() ? notice->text() : QString();
    }

private slots:
    void init() {
        begin();
        QVERIFY(QDir(at({})).mkpath(u"with space"_s));
        QVERIFY(QDir(at({})).mkpath(u"other"_s));
        write(u"a.txt"_s, 3);
        write(u"it's b.txt"_s, 3);
        // The same shell everywhere, without the files of the person.
        QFile shell(m_home->filePath(u"shell"_s));
        QVERIFY(shell.open(QIODevice::WriteOnly));
        shell.write("#!/bin/sh\nunset ENV\nPS1='% '\nexport PS1\nexec sh -i\n");
        shell.close();
        QVERIFY(shell.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        m_store->settings.terminalShell = shell.fileName();
        open();
    }
    void cleanup() { end(); }

    void itOpensLargeFromTheFiles() {
        const auto shown = [this](int index) { return m_window->pane(index)->isVisible(); };
        run("terminal.large");
        QTRY_VERIFY(waits());
        QVERIFY(!shown(0) && !shown(1));
        QVERIFY(panel()->hasKeys());
        QTRY_VERIFY(panel()->height() > m_window->height() * 3 / 4);
        run("terminal.large");
        QVERIFY(shown(0) && shown(1));
        QVERIFY(panel()->hasKeys());
        // Also when it is there already, and the files have the keys.
        list()->setFocus();
        run("terminal.large");
        QVERIFY(!shown(0) && !shown(1) && panel()->hasKeys());
        run("terminal.toggle");
        QVERIFY(shown(0) && shown(1) && list()->hasFocus());
    }

private:
    /// The middle of a letter on the screen.
    QPoint pointAt(const QString &wanted) const {
        const QStringList lines = text().split(u'\n');
        for (qsizetype row = lines.size() - 1; row >= 0; --row)
            if (const qsizetype column = lines.at(row).indexOf(wanted); column >= 0)
                return QPointF(px(10) +
                                   (static_cast<double>(column) + 0.5) * view()->cellSize().width(),
                               (static_cast<double>(row) + 0.5) * view()->cellSize().height())
                    .toPoint();
        return {};
    }
    void click(const QString &wanted, Qt::KeyboardModifiers modifiers) const {
        QTest::mouseClick(view()->viewport(), Qt::LeftButton, modifiers, pointAt(wanted));
    }
    void hover(const QString &wanted, Qt::KeyboardModifiers modifiers) const {
        const QPointF at = pointAt(wanted);
        QMouseEvent move(QEvent::MouseMove, at, view()->viewport()->mapToGlobal(at), Qt::NoButton,
                         Qt::NoButton, modifiers);
        QCoreApplication::sendEvent(view()->viewport(), &move);
    }

    QStringList m_visited;

public slots:
    void visit(const QUrl &url) { m_visited << url.toString(); }

private slots:
    void aClickWithControlShowsAFile() {
        openTerminal();
        enter(u"clear; ls -1; echo go"_s);
        QTRY_VERIFY(text().contains(u"\ngo"_s) && waits());
        const auto cursor = [this] { return view()->viewport()->cursor().shape(); };
        hover(u"it's"_s, {});
        QTest::qWait(50);
        QCOMPARE(cursor(), Qt::IBeamCursor);
        // The name has a blank in it.
        hover(u"b.txt"_s, Qt::ControlModifier);
        QTRY_COMPARE(cursor(), Qt::PointingHandCursor);
        QTest::keyRelease(view(), Qt::Key_Control);
        QCOMPARE(cursor(), Qt::IBeamCursor);
        hover(u"b.txt"_s, Qt::ControlModifier);
        QTRY_COMPARE(cursor(), Qt::PointingHandCursor);
        click(u"it's"_s, Qt::ControlModifier);
        QTRY_COMPARE(current(), u"it's b.txt"_s);
        QVERIFY(list()->hasFocus());

        // Without waiting for the answer, and a folder is opened.
        click(u"with space"_s, Qt::ControlModifier);
        QTRY_COMPARE(m_window->pane(0)->folder(), QFile::encodeName(at(u"with space"_s)));
        // Nothing is there under these words.
        click(u"go"_s, Qt::ControlModifier);
        QTest::qWait(50);
        QCOMPARE(m_window->pane(0)->folder(), QFile::encodeName(at(u"with space"_s)));
    }

    void aClickWithControlOpensAnAddress() {
        QDesktopServices::setUrlHandler(u"https"_s, this, "visit");
        const auto end = qScopeGuard([] { QDesktopServices::unsetUrlHandler(u"https"_s); });
        openTerminal();
        enter(u"clear; echo 'see https://example.org/a?b=c.'; echo go"_s);
        QTRY_VERIFY(text().contains(u"\ngo"_s) && waits());
        click(u"example"_s, {});
        QTest::qWait(50);
        QCOMPARE(m_visited, QStringList());
        click(u"example"_s, Qt::ControlModifier);
        QTRY_COMPARE(m_visited, QStringList(u"https://example.org/a?b=c"_s));

        // The menu has it too.
        const QPoint place = pointAt(u"example"_s);
        QContextMenuEvent menu(QContextMenuEvent::Mouse, place,
                               view()->viewport()->mapToGlobal(place));
        QTimer choose;
        connect(&choose, &QTimer::timeout, this, [&choose] {
            auto *shown = qobject_cast<Menu *>(QApplication::activePopupWidget());
            if (!shown)
                return;
            choose.stop();
            for (QAction *action : shown->actions())
                if (action->text().startsWith(u"Open Link"_s))
                    shown->setActiveAction(action);
            QTest::keyClick(shown, shown->activeAction() ? Qt::Key_Return : Qt::Key_Escape);
        });
        choose.start(10);
        QCoreApplication::sendEvent(view()->viewport(), &menu);
        // Who moves the mouse on does not lose the link.
        hover(u"go"_s, {});
        QTRY_COMPARE(m_visited.size(), 2);
    }

    void itOpensBelowThePanesAndTakesTheKeys() {
        const int before = m_window->pane(0)->height();
        openTerminal();
        QVERIFY(m_window->isTerminalShown() && panel()->hasKeys());
        QVERIFY(m_window->pane(0)->height() < before);
        QCOMPARE(folderOfShell(), QFile::encodeName(m_files->path()));
        enter(u"echo hel''lo"_s);
        QTRY_VERIFY(text().contains(u"\nhello"_s));
        // With the keys in it, the same command hides it, and the shell stays.
        key(Qt::Key_QuoteLeft, Qt::ControlModifier);
        QVERIFY(!m_window->isTerminalShown());
        QVERIFY(list()->hasFocus());
        QCOMPARE(m_window->pane(0)->height(), before);
        QTRY_VERIFY(!panel()->isVisible());
        key(Qt::Key_QuoteLeft, Qt::ControlModifier);
        QVERIFY(panel()->isVisible() && panel()->hasKeys());
        QCOMPARE(panel()->tabCount(), 1);
        QVERIFY(text().contains(u"\nhello"_s));
        // From the files it only takes the keys.
        list()->setFocus();
        key(Qt::Key_QuoteLeft, Qt::ControlModifier);
        QVERIFY(m_window->isTerminalShown() && panel()->hasKeys());
    }

    void theKeyIsKnownByItsPlace() {
        // Ctrl and the key above Tab with a Ukrainian keyboard.
        const auto press = [this] {
            QKeyEvent event(QEvent::KeyPress, Qt::Key_Apostrophe, Qt::ControlModifier, 49, 0, 0,
                            u"'"_s);
            QCoreApplication::sendEvent(m_window->focusWidget(), &event);
        };
        press();
        QVERIFY(m_window->isTerminalShown() && panel()->hasKeys());
        press();
        QVERIFY(!m_window->isTerminalShown());
    }

    void theKeysBelongToTheProgram() {
        openTerminal();
        enter(u"cat -v"_s);
        QTRY_VERIFY(view()->state().busy);
        key(Qt::Key_F5);
        key(Qt::Key_Tab);
        key(Qt::Key_Escape);
        key(Qt::Key_L, Qt::ControlModifier);
        type(u"end"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(text().contains(u"^[[15~"_s) && text().contains(u"^[^Lend"_s));
        QVERIFY(!dialog<Dialog>());
        QVERIFY(panel()->hasKeys());
        key(Qt::Key_C, Qt::ControlModifier);
        QTRY_VERIFY(!view()->state().busy);
        // This one is for the window.
        key(Qt::Key_J, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(list()->hasFocus() && m_window->isTerminalShown());
        key(Qt::Key_J, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(panel()->hasKeys());
    }

    void theFolderGoesBothWays() {
        openTerminal();
        list()->setFocus();
        m_window->active()->open(QFile::encodeName(at(u"with space"_s)));
        ready();
        run("terminal.goHere");
        QTRY_COMPARE(folderOfShell(), QFile::encodeName(at(u"with space"_s)));
        QTRY_COMPARE(panel()->titles(), QStringList{u"with space"_s});
        view()->setFocus();
        enter(u"cd ../other"_s);
        QTRY_COMPARE(folderOfShell(), QFile::encodeName(at(u"other"_s)));
        key(Qt::Key_E, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(m_window->active()->folder(), QFile::encodeName(at(u"other"_s)));
        QVERIFY(list()->hasFocus());
        // While something runs, nothing is typed into it.
        view()->setFocus();
        enter(u"sleep 100"_s);
        QTRY_VERIFY(view()->state().busy);
        m_window->active()->open(QFile::encodeName(m_files->path()));
        ready();
        // For a moment it is still the shell itself, right before it becomes the other program.
        QTRY_VERIFY2((run("terminal.goHere"), said().contains(u"sleep"_s)), qPrintable(said()));
        QCOMPARE(folderOfShell(), QFile::encodeName(at(u"other"_s)));
    }

    void pathsAreWrittenSoThatTheShellReadsThem() {
        openTerminal();
        type(u"ls -1 "_s);
        list()->setFocus();
        list()->setCursorPath("it's b.txt");
        run("terminal.insertPath");
        QVERIFY(panel()->hasKeys());
        key(Qt::Key_Return);
        QTRY_VERIFY(text().contains(u"\n"_s + at(u"it's b.txt"_s)) ||
                    text().simplified().remove(u' ').contains(at(u"it'sb.txt"_s)));
        QVERIFY2(!text().contains(u"No such"_s), qPrintable(text()));

        // The same when they are dropped.
        enter(u"clear"_s);
        QTRY_VERIFY(waits());
        type(u"cat "_s);
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(at(u"it's b.txt"_s))});
        // Newer versions of Qt want the finer place.
        using Place = std::conditional_t<
            std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions, const QMimeData *,
                                    Qt::MouseButtons, Qt::KeyboardModifiers>,
            QPointF, QPoint>;
        QDragEnterEvent comes(Place(20, 20), Qt::CopyAction, &data, Qt::LeftButton, {});
        QCoreApplication::sendEvent(view()->viewport(), &comes);
        QVERIFY(comes.isAccepted());
        QDropEvent drop(QPointF(20, 20), Qt::CopyAction, &data, Qt::LeftButton, {});
        QCoreApplication::sendEvent(view()->viewport(), &drop);
        QVERIFY(drop.isAccepted());
        view()->setFocus();
        key(Qt::Key_Return);
        QTRY_VERIFY(text().contains(u"xxx"_s));
        QCOMPARE(read(u"it's b.txt"_s), "xxx");
    }

    void severalTerminalsHaveTabs() {
        openTerminal();
        enter(u"cd other"_s);
        QTRY_COMPARE(panel()->titles(), QStringList{u"other"_s});
        key(Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(panel()->tabCount(), 2);
        QCOMPARE(panel()->currentTab(), 1);
        QVERIFY(panel()->hasKeys());
        QTRY_VERIFY(waits());
        key(Qt::Key_PageDown, Qt::ControlModifier);
        QCOMPARE(panel()->currentTab(), 0);
        QVERIFY(view()->hasFocus());
        key(Qt::Key_PageUp, Qt::ControlModifier);
        QCOMPARE(panel()->currentTab(), 1);
        // A shell that ends takes its tab with it, and the last one the whole panel.
        enter(u"exit"_s);
        QTRY_COMPARE(panel()->tabCount(), 1);
        QVERIFY(view()->hasFocus());
        QCOMPARE(panel()->titles(), QStringList{u"other"_s});
        key(Qt::Key_D, Qt::ControlModifier);
        QTRY_COMPARE(panel()->tabCount(), 0);
        QVERIFY(!m_window->isTerminalShown());
        QVERIFY(list()->hasFocus());
        openTerminal();
        QCOMPARE(panel()->tabCount(), 1);
    }

    void whatRunsIsNotEndedWithoutAQuestion() {
        openTerminal();
        enter(u"sleep 100"_s);
        QTRY_VERIFY(view()->state().busy);
        QTRY_COMPARE(panel()->titles(), QStringList{u"sleep"_s});
        QCOMPARE(panel()->running(), QStringList{u"sleep"_s});
        key(Qt::Key_W, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(dialog<Dialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());
        QCOMPARE(panel()->tabCount(), 1);
        QVERIFY(panel()->hasKeys());

        m_window->close();
        QVERIFY(m_window->isVisible() && dialog<Dialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());

        key(Qt::Key_W, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(dialog<Dialog>());
        emit dialog<Dialog>() -> findChildren<Button *>().constLast()->clicked();
        QTRY_COMPARE(panel()->tabCount(), 0);
        QTRY_VERIFY(!m_window->isTerminalShown());
        m_window->close();
        QVERIFY(!m_window->isVisible());
    }

    void aShellThatIsNotThereIsExplained() {
        const auto explained = [this] {
            for (const auto *label : panel()->findChildren<Label *>())
                if (label->isVisible() && label->text().contains(u"shell"_s, Qt::CaseInsensitive))
                    return true;
            return false;
        };
        m_store->settings.terminalShell = u"/nowhere/shell"_s;
        run("terminal.toggle");
        QTRY_VERIFY(explained());
        QCOMPARE(panel()->tabCount(), 1);
        type(u"nothing happens"_s);
        panel()->closeTab(0);
        QVERIFY(!m_window->isTerminalShown());
        // One that is there, and gives up at once.
        m_store->settings.terminalShell = u"/bin/false"_s;
        run("terminal.toggle");
        QTRY_VERIFY(explained());
        QCOMPARE(panel()->tabCount(), 1);
    }

    void textIsSelectedCopiedAndPasted() {
        openTerminal();
        enter(u"clear; echo one two three"_s);
        QTRY_VERIFY(text().startsWith(u"one two three"_s) && waits());
        const QSizeF cell = view()->cellSize();
        const auto spot = [&](double column) {
            return QPoint(px(12) + qRound(column * cell.width()), qRound(cell.height() * 0.6));
        };
        // Two quick clicks take a word.
        QTest::mouseClick(view()->viewport(), Qt::LeftButton, {}, spot(5));
        QVERIFY(!view()->hasSelection());
        QTest::mouseDClick(view()->viewport(), Qt::LeftButton, {}, spot(5));
        QTRY_VERIFY(view()->hasSelection());
        key(Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), u"two"_s);
        type(u"echo "_s);
        key(Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        key(Qt::Key_Return);
        QTRY_VERIFY(text().contains(u"\ntwo"_s));
        // Whoever types selects no more.
        QTRY_VERIFY(waits());
        key(Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(view()->hasSelection());
        type(u"x"_s);
        QTRY_VERIFY(!view()->hasSelection());
    }

    void itScrollsBackAndIsSearched() {
        openTerminal();
        enter(u"i=0; while [ $i -lt 300 ]; do i=$((i+1)); echo line $i.; done"_s);
        QTRY_VERIFY(text().contains(u"line 300."_s) && waits());
        QVERIFY(!text().contains(u"line 200."_s));
        key(Qt::Key_Home, Qt::ShiftModifier);
        QTRY_VERIFY(text().contains(u"line 1."_s));
        QCOMPARE(view()->verticalScrollBar()->value(), 0);
        type(u" "_s);
        QTRY_VERIFY(text().contains(u"line 300."_s));

        key(Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(qobject_cast<TextField *>(m_window->focusWidget()));
        QTest::keyClicks(m_window->focusWidget(), u"line 77."_s);
        QTRY_VERIFY(text().contains(u"line 77."_s));
        QTest::keyClicks(m_window->focusWidget(), u"nowhere"_s);
        const auto notFound = [this] {
            for (const auto *label : panel()->findChildren<Label *>())
                if (label->isVisible() && label->text() == u"Not found"_s)
                    return true;
            return false;
        };
        QTRY_VERIFY(notFound());
        key(Qt::Key_Escape);
        QVERIFY(view()->hasFocus());
        QVERIFY(!notFound());
    }

    void itCanCoverThePanes() {
        openTerminal();
        const int height = panel()->height();
        key(Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(panel()->height() > height * 2);
        QVERIFY(!m_window->pane(0)->isVisible() && !m_window->pane(1)->isVisible());
        QVERIFY(panel()->hasKeys());
        // Whoever goes to the files sees them.
        key(Qt::Key_J, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(m_window->pane(0)->isVisible() && list()->hasFocus());
        QCOMPARE(panel()->height(), height);
    }

    void itsHeightIsChangedAndRemembered() {
        openTerminal();
        const int height = panel()->height();
        QTRY_COMPARE(panel()->mapTo(m_window.get(), QPoint()).y() + height > 0, true);
        QTest::qWait(250);
        const auto *card = panel()->parentWidget();
        const QPoint edge(m_window->width() / 2, card->y() - 2);
        QTest::mousePress(m_window.get(), Qt::LeftButton, {}, edge);
        QTest::mouseMove(m_window.get(), edge - QPoint(0, 80));
        QTest::mouseRelease(m_window.get(), Qt::LeftButton, {}, edge - QPoint(0, 80));
        QVERIFY2(qAbs(panel()->height() - height - 80) < 5,
                 qPrintable(QString::number(panel()->height())));
        const int now = panel()->height();
        m_window->close();
        m_window.reset();
        m_store.reset();
        m_store = std::make_unique<Store>();
        open();
        QVERIFY(m_window->isTerminalShown());
        QCOMPARE(panel()->height(), now);
        // The files have the keys after the start.
        QVERIFY(list()->hasFocus());
    }

    void everyColourCanBeRead() {
        for (const QString &theme : Theme::names())
            for (const bool dark : {true, false}) {
                const NcPalette palette = terminalPalette(theme, dark);
                const auto readable = [&](quint32 color) {
                    return contrast(color, palette.background);
                };
                const QByteArray name = theme.toUtf8() + (dark ? " dark" : " light");
                QVERIFY2(readable(palette.foreground) >= 5, name);
                for (int i = 0; i < 16; ++i) {
                    if (i == 0 && dark)
                        continue;
                    QVERIFY2(readable(palette.named[i]) >= (i == 8 ? 3.0 : 3.8),
                             name + " " + QByteArray::number(i));
                }
            }
    }
};

QTEST_MAIN(TerminalTest)
#include "terminal_test.moc"
