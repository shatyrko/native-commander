#include "window_fixture.h"

#include "dialog.h"
#include "keys_list.h"
#include "palette.h"
#include "quick_view.h"

#include <QClipboard>
#include <QMenu>
#include <QSignalSpy>

#include <sys/stat.h>

class WindowTest : public WindowFixture {
    Q_OBJECT

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void theCursorGoesWithTheKeysAndIntoFolders() {
        QVERIFY(QDir(m_files->path()).mkdir(u"inner"_s));
        write(u"inner/deep"_s);
        write(u"a"_s);
        open();
        QCOMPARE(names(), QStringList({u"inner"_s, u"a"_s}));
        QCOMPARE(current(), QString());
        key(Qt::Key_Down);
        QCOMPARE(current(), u"inner"_s);
        key(Qt::Key_End);
        QCOMPARE(current(), u"a"_s);
        key(Qt::Key_Up);
        key(Qt::Key_Return);
        ready();
        QCOMPARE(readable(m_window->active()->folder()), at(u"inner"_s));
        QCOMPARE(names(), QStringList(u"deep"_s));
        key(Qt::Key_Backspace);
        ready();
        QCOMPARE(current(), u"inner"_s);
        key(Qt::Key_Left, Qt::AltModifier);
        ready();
        QCOMPARE(names(), QStringList(u"deep"_s));
        // ".." is a line like any other.
        key(Qt::Key_Return);
        ready();
        QCOMPARE(names(), QStringList({u"inner"_s, u"a"_s}));
    }

private:
    /// Chooses an entry of the menu that opens next, from the event loop like a person does.
    void chooseNext(const QString &title, bool withMouse) {
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [timer, title, withMouse] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            timer->deleteLater();
            timer->stop();
            for (QAction *action : menu->actions()) {
                if (action->text().section(u'\t', 0, 0) != title)
                    continue;
                if (withMouse) {
                    const QPoint place = menu->actionGeometry(action).center();
                    QTest::mouseMove(menu, place);
                    QTest::mouseClick(menu, Qt::LeftButton, {}, place);
                } else {
                    menu->setActiveAction(action);
                    QTest::keyClick(menu, Qt::Key_Return);
                }
                return;
            }
            menu->close();
        });
        timer->start(10);
    }
    void openMenu(const QPoint &at) const {
        // Qt takes a click for the end of the one that opened the menu if the pointer has not moved
        // since.
        QTest::mouseMove(list()->viewport(), at);
        QContextMenuEvent event(QContextMenuEvent::Mouse, at, list()->viewport()->mapToGlobal(at));
        QCoreApplication::sendEvent(list()->viewport(), &event);
    }

private slots:
    void whatIsChosenInAMenuHappens_data() {
        QTest::addColumn<bool>("withMouse");
        QTest::newRow("keys") << false;
        QTest::newRow("mouse") << true;
    }
    void whatIsChosenInAMenuHappens() {
        QFETCH(const bool, withMouse);
        write(u"a"_s);
        write(u"b"_s);
        open();
        QGuiApplication::clipboard()->clear();
        chooseNext(u"Copy Name"_s, withMouse);
        openMenu(pointOf(u"b"_s));
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), u"b"_s);

        // An entry of a menu in the menu.
        chooseNext(u"Select"_s, withMouse);
        openMenu(pointOf(u"b"_s));
        QTRY_VERIFY(qobject_cast<QMenu *>(QApplication::activePopupWidget()) &&
                    qobject_cast<QMenu *>(QApplication::activePopupWidget())->title() ==
                        u"Select"_s);
        chooseNext(u"Select All"_s, withMouse);
        QTRY_COMPARE(marked(), 2);
        QTRY_VERIFY(!QApplication::activePopupWidget());
    }

    void typingFindsEntriesOfMenusInAMenu() {
        write(u"a"_s);
        write(u"b"_s);
        open();
        openMenu(pointOf(u"b"_s));
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        QVERIFY(menu);
        // The whole menu fits on a small screen.
        QVERIFY2(menu->sizeHint().height() < 760,
                 qPrintable(QString::number(menu->sizeHint().height())));
        const qsizetype before = menu->actions().size();
        QTest::keyClicks(menu, u"select al"_s);
        QVERIFY(menu->activeAction());
        QCOMPARE(menu->activeAction()->text().section(u'\t', 0, 0), u"Select All"_s);
        QTest::keyClick(menu, Qt::Key_Backspace);
        // "Deselect All" has these letters, too.
        QCOMPARE(menu->actions().size(), before + 2);
        QTest::keyClick(menu, Qt::Key_L);
        QTest::keyClick(menu, Qt::Key_Return);
        QTRY_COMPARE(marked(), 2);
        QTRY_VERIFY(!QApplication::activePopupWidget());
    }

    void aFolderOpensInItsPlace() {
        QVERIFY(QDir(m_files->path()).mkpath(u"one/two"_s));
        write(u"one/two/file"_s);
        open();
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QTRY_COMPARE(names(), QStringList({u"one"_s, u"two"_s}));
        key(Qt::Key_Right);
        QCOMPARE(current(), u"one/two"_s);
        key(Qt::Key_Right);
        QTRY_COMPARE(names(), QStringList({u"one"_s, u"two"_s, u"file"_s}));
        // A new file in the folder below appears there, and everything stays open.
        write(u"one/two/another"_s);
        QTRY_COMPARE(names(), QStringList({u"one"_s, u"two"_s, u"another"_s, u"file"_s}));
        QCOMPARE(current(), u"one/two"_s);
        key(Qt::Key_Left);
        QCOMPARE(names(), QStringList({u"one"_s, u"two"_s}));
        key(Qt::Key_Left);
        QCOMPARE(current(), u"one"_s);
    }

    void marksAndTheCursorAreTwoThings() {
        for (const auto *name : {"a.txt", "b.txt", "c.jpg", "d.jpg", "e.txt"})
            write(QLatin1StringView(name), 10);
        open();
        key(Qt::Key_Down);
        QCOMPARE(chosen(), QStringList(u"a.txt"_s));
        key(Qt::Key_Insert);
        key(Qt::Key_Down);
        key(Qt::Key_Insert);
        QCOMPARE(chosen(), QStringList({u"a.txt"_s, u"c.jpg"_s}));
        QCOMPARE(current(), u"d.jpg"_s);
        QCOMPARE(list()->listing()->marks().bytes, 20ULL);
        key(Qt::Key_Asterisk, Qt::KeypadModifier);
        QCOMPARE(chosen(), QStringList({u"b.txt"_s, u"d.jpg"_s, u"e.txt"_s}));
        key(Qt::Key_Slash, Qt::KeypadModifier);
        QCOMPARE(marked(), 0ULL);
        key(Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(chosen(), QStringList({u"b.txt"_s, u"d.jpg"_s, u"e.txt"_s}));
        key(Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(marked(), 5ULL);
        key(Qt::Key_Escape);
        QCOMPARE(marked(), 0ULL);
        key(Qt::Key_Plus, Qt::KeypadModifier | Qt::AltModifier);
        QCOMPARE(chosen(), QStringList({u"c.jpg"_s, u"d.jpg"_s}));
        // Shift takes a range, and gives back what it leaves.
        key(Qt::Key_Escape);
        key(Qt::Key_Home);
        key(Qt::Key_Down);
        key(Qt::Key_Down, Qt::ShiftModifier);
        key(Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(chosen(), QStringList({u"a.txt"_s, u"b.txt"_s, u"c.jpg"_s}));
        key(Qt::Key_Up, Qt::ShiftModifier);
        QCOMPARE(chosen(), QStringList({u"a.txt"_s, u"b.txt"_s}));
    }

    void marksByAPattern() {
        for (const auto *name : {"a.txt", "b.jpg", "c.PNG", "draft.jpg"})
            write(QLatin1StringView(name));
        open();
        key(Qt::Key_Plus, Qt::KeypadModifier);
        QVERIFY(Dialog::isAnyOpen());
        type(u"*.jpg; *.png | draft*"_s);
        key(Qt::Key_Return);
        QCOMPARE(chosen(), QStringList({u"b.jpg"_s, u"c.PNG"_s}));
        QTRY_VERIFY(!Dialog::isAnyOpen());
        QTRY_VERIFY(list()->hasFocus());
    }

    void theMouseMarksLikeEverywhere() {
        for (const auto *name : {"a", "b", "c", "d"})
            write(QLatin1StringView(name));
        open();
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, {}, pointOf(u"b"_s));
        QCOMPARE(current(), u"b"_s);
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, Qt::ControlModifier, pointOf(u"b"_s));
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, Qt::ControlModifier, pointOf(u"d"_s));
        QCOMPARE(chosen(), QStringList({u"b"_s, u"d"_s}));
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, {}, pointOf(u"a"_s));
        QCOMPARE(marked(), 0ULL);
        QTest::mouseClick(list()->viewport(), Qt::LeftButton, Qt::ShiftModifier, pointOf(u"c"_s));
        QCOMPARE(chosen(), QStringList({u"a"_s, u"b"_s, u"c"_s}));
    }

    void typingFindsANameAndNotACommand() {
        for (const auto *name : {"alpha", "beta", "bravo", "brown fox"})
            write(QLatin1StringView(name));
        write(u"Документ"_s);
        open();
        type(u"br"_s);
        QCOMPARE(current(), u"bravo"_s);
        type(u"own "_s);
        QCOMPARE(current(), u"brown fox"_s);
        key(Qt::Key_Escape);
        type(u"док"_s);
        QCOMPARE(current(), u"Документ"_s);
    }

    void theFilterIsForBothPanes() {
        write(u"one"_s);
        write(u"two"_s);
        open();
        key(Qt::Key_F, Qt::ControlModifier);
        type(u"TW"_s);
        QCOMPARE(names(m_window->pane(0)->list()), QStringList(u"two"_s));
        QCOMPARE(names(m_window->pane(1)->list()), QStringList(u"two"_s));
        key(Qt::Key_Return);
        QVERIFY(list()->hasFocus());
        QCOMPARE(m_window->filter()->text(), u"TW"_s);
        key(Qt::Key_Escape);
        QCOMPARE(names(), QStringList({u"one"_s, u"two"_s}));
    }

    void hiddenFilesAppearOnDemand() {
        write(u".secret"_s);
        write(u"open"_s);
        open();
        QCOMPARE(names(), QStringList(u"open"_s));
        key(Qt::Key_H, Qt::ControlModifier);
        QCOMPARE(names(), QStringList({u".secret"_s, u"open"_s}));
        QVERIFY(m_store->settings.hiddenShown);
    }

    void tabGoesToTheOtherPane() {
        QVERIFY(QDir(m_files->path()).mkdir(u"right"_s));
        write(u"right/file"_s);
        open(m_files->path(), at(u"right"_s));
        QVERIFY(m_window->pane(0)->isActive());
        key(Qt::Key_Tab);
        QVERIFY(m_window->pane(1)->isActive());
        QVERIFY(m_window->pane(1)->list()->hasFocus());
        QCOMPARE(names(), QStringList(u"file"_s));
        key(Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(names(m_window->pane(0)->list()), QStringList(u"file"_s));
        QVERIFY(m_window->pane(0)->isActive());
        key(Qt::Key_Exclam, Qt::ControlModifier | Qt::ShiftModifier);
    }

    void onePaneShowsTheActiveOne() {
        open();
        m_window->setOnePane(true);
        QVERIFY(m_window->pane(0)->isVisible());
        QVERIFY(!m_window->pane(1)->isVisible());
        key(Qt::Key_Tab);
        QVERIFY(m_window->pane(1)->isVisible());
        QVERIFY(!m_window->pane(0)->isVisible());
    }

    void tabsOpenCloseAndComeBack() {
        QVERIFY(QDir(m_files->path()).mkdir(u"inner"_s));
        open();
        key(Qt::Key_Down);
        key(Qt::Key_Up, Qt::ControlModifier);
        ready();
        QCOMPARE(m_window->active()->tabCount(), 2);
        QCOMPARE(readable(m_window->active()->folder()), at(u"inner"_s));
        key(Qt::Key_Tab, Qt::ControlModifier);
        ready();
        QCOMPARE(current(), u"inner"_s);
        key(Qt::Key_Tab, Qt::ControlModifier);
        key(Qt::Key_W, Qt::ControlModifier);
        ready();
        QCOMPARE(m_window->active()->tabCount(), 1);
        QCOMPARE(readable(m_window->active()->folder()), m_files->path());
        key(Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
        ready();
        QCOMPARE(m_window->active()->tabCount(), 2);
        QCOMPARE(readable(m_window->active()->folder()), at(u"inner"_s));
    }

    void theFolderFollowsTheDisk() {
        for (const auto *name : {"a", "b", "c"})
            write(QLatin1StringView(name));
        open();
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        QCOMPARE(current(), u"b"_s);
        write(u"aa"_s);
        QTRY_COMPARE(names(), QStringList({u"a"_s, u"aa"_s, u"b"_s, u"c"_s}));
        QCOMPARE(current(), u"b"_s);
        // The file under the cursor is gone: the cursor stays in its place.
        QVERIFY(QFile::remove(at(u"b"_s)));
        QTRY_COMPARE(names(), QStringList({u"a"_s, u"aa"_s, u"c"_s}));
        QCOMPARE(current(), u"c"_s);
        // Nothing moves while the list is held still.
        list()->holdStill(true);
        write(u"0"_s);
        QTest::qWait(400);
        QCOMPARE(names().size(), 3);
        list()->holdStill(false);
        QTRY_COMPARE(names().size(), 4);
    }

    void theCursorAndTheMarksSurviveSorting() {
        for (int i = 0; i < 50; ++i)
            write(u"file%1"_s.arg(i), 50 - i);
        open();
        type(u"file3"_s);
        QCOMPARE(current(), u"file3"_s);
        key(Qt::Key_Insert);
        QCOMPARE(current(), u"file4"_s);
        key(Qt::Key_F6, Qt::ControlModifier);
        QCOMPARE(names().constFirst(), u"file49"_s);
        QCOMPARE(current(), u"file4"_s);
        QCOMPARE(chosen(), QStringList(u"file3"_s));
        key(Qt::Key_F6, Qt::ControlModifier);
        QCOMPARE(names().constFirst(), u"file0"_s);
    }

    void aFolderThatCannotBeReadSaysSo() {
        open(at(u"missing"_s));
        QVERIFY(!list()->listing());
        // The keys still work, and lead out of it.
        key(Qt::Key_Backspace);
        ready();
        QVERIFY(list()->listing());
    }

    void onlyTheLastFolderIsShown() {
        QVERIFY(QDir(m_files->path()).mkdir(u"first"_s));
        QVERIFY(QDir(m_files->path()).mkdir(u"second"_s));
        write(u"first/one"_s);
        write(u"second/two"_s);
        open();
        QSignalSpy opened(m_window->active(), &Pane::opened);
        m_window->active()->open(QFile::encodeName(at(u"first"_s)));
        m_window->active()->open(QFile::encodeName(at(u"second"_s)));
        ready();
        QTest::qWait(50);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(names(), QStringList(u"two"_s));
    }

    void renamingInARow() {
        write(u"a.tar.gz"_s);
        write(u"b.txt"_s);
        open();
        key(Qt::Key_Down);
        QSignalSpy wanted(list(), &FileList::renameWanted);
        list()->startRename();
        QVERIFY(list()->isRenaming());
        auto *field = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(field);
        QCOMPARE(field->selectedText(), u"a.tar"_s);
        type(u"new"_s);
        QCOMPARE(field->text(), u"new.gz"_s);
        // Down saves and goes on with the next name.
        key(Qt::Key_Down);
        QCOMPARE(wanted.size(), 1);
        QCOMPARE(wanted.first().at(1).toString(), u"new.gz"_s);
        QVERIFY(list()->isRenaming());
        QCOMPARE(qobject_cast<QLineEdit *>(QApplication::focusWidget())->text(), u"b.txt"_s);
        // A name that is taken or impossible is refused where it is typed.
        qobject_cast<QLineEdit *>(QApplication::focusWidget())->setText(u"a/b"_s);
        key(Qt::Key_Return);
        QVERIFY(list()->isRenaming());
        QCOMPARE(wanted.size(), 1);
        key(Qt::Key_Escape);
        QVERIFY(!list()->isRenaming());
        QVERIFY(list()->hasFocus());
    }

    void thePathCanBeTyped() {
        QVERIFY(QDir(m_files->path()).mkdir(u"inner"_s));
        open();
        key(Qt::Key_L, Qt::ControlModifier);
        auto *field = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(field);
        QCOMPARE(field->text(), m_files->path());
        field->setText(at(u"inner"_s));
        key(Qt::Key_Return);
        ready();
        QCOMPARE(readable(m_window->active()->folder()), at(u"inner"_s));
        QVERIFY(list()->hasFocus());
    }

    void aFewLettersLeadToAFolder() {
        QVERIFY(QDir(m_files->path()).mkdir(u"native-commander"_s));
        QVERIFY(QDir(m_files->path()).mkdir(u"music"_s));
        open(at(u"native-commander"_s), at(u"music"_s));
        m_window->active()->open(QFile::encodeName(m_files->path()));
        ready();
        key(Qt::Key_P, Qt::ControlModifier);
        type(u"nc"_s);
        key(Qt::Key_Return);
        ready();
        QCOMPARE(readable(m_window->active()->folder()), at(u"native-commander"_s));
        QTRY_VERIFY(list()->hasFocus());
    }

    void everyCommandIsInThePalette() {
        open();
        key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        type(u"hidden"_s);
        key(Qt::Key_Return);
        QVERIFY(m_store->settings.hiddenShown);
        QTRY_VERIFY(list()->hasFocus());
        // The keys of the commands work again.
        key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(!m_store->settings.hiddenShown);
    }

    void noKeyBelongsToTwoCommands() {
        open();
        QHash<QKeySequence, QString> owners;
        for (const Command *command : m_window->commands().all())
            for (const QKeySequence &keys : command->keys()) {
                QVERIFY2(!keys.isEmpty(), qPrintable(command->id));
                QVERIFY2(!owners.contains(keys),
                         qPrintable(command->id + u" and "_s + owners.value(keys) + u": "_s +
                                    keys.toString()));
                owners.insert(keys, command->id);
            }
    }

    void theNextStartShowsTheSame() {
        QVERIFY(QDir(m_files->path()).mkdir(u"left"_s));
        QVERIFY(QDir(m_files->path()).mkdir(u"right"_s));
        open(at(u"left"_s), at(u"right"_s));
        m_window->active()->newTab(QFile::encodeName(m_files->path()));
        key(Qt::Key_F6, Qt::ControlModifier);
        key(Qt::Key_Tab);
        const QRect left = m_window->pane(0)->geometry();
        const QPoint border(left.right() + 3, left.center().y());
        QTest::mousePress(m_window.get(), Qt::LeftButton, {}, border);
        QTest::mouseMove(m_window.get(), border - QPoint(150, 0));
        QTest::mouseRelease(m_window.get(), Qt::LeftButton, {}, border - QPoint(150, 0));
        m_window->close();
        m_window.reset();
        m_store = std::make_unique<Store>();
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->show();
        m_window->start({}, {});
        ready();
        QCOMPARE(m_window->pane(0)->tabCount(), 2);
        QCOMPARE(readable(m_window->pane(0)->folder()), m_files->path());
        QCOMPARE(m_window->pane(0)->list()->sortColumn(), Column::Size);
        QCOMPARE(readable(m_window->pane(1)->folder()), at(u"right"_s));
        QVERIFY(m_window->pane(1)->isActive());
        QVERIFY(m_window->pane(0)->width() < m_window->pane(1)->width());
    }

    void aDamagedSettingsFileIsKeptAside() {
        QFile file(m_home->filePath(u"settings.json"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{ \"zoom\": 150, ");
        file.close();
        m_store = std::make_unique<Store>();
        QCOMPARE(m_store->settings.zoom, 100);
        QVERIFY(QFile::exists(m_home->filePath(u"settings.json.broken"_s)));
    }

    void thePathIsCopied() {
        write(u"a file"_s);
        open();
        key(Qt::Key_Down);
        key(Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), at(u"a file"_s));
        key(Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(QGuiApplication::clipboard()->text(), u"a file"_s);
    }

    void quickViewGoesFromFileToFile() {
        QImage picture(300, 200, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(at(u"a.png"_s)));
        QFile text(at(u"b.py"_s));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.write("# comment\nprint('Привіт')\n");
        text.close();
        QFile old(at(u"c.txt"_s));
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.write("\xCF\xF0\xE8\xE2\xB3\xF2"); // "Привіт" in the old encoding of Windows
        old.close();
        QFile page(at(u"d.md"_s));
        QVERIFY(page.open(QIODevice::WriteOnly));
        page.write("# Title\n\nText with `code`.\n\n```\nblock\n```\n");
        page.close();
        write(u"e.bin"_s, 0);
        QFile bytes(at(u"f.bin"_s));
        QVERIFY(bytes.open(QIODevice::WriteOnly));
        bytes.write(QByteArray(100, '\0'));
        bytes.close();
        open();
        key(Qt::Key_Down);
        key(Qt::Key_Space);
        auto *view = m_window->findChild<QuickView *>();
        QVERIFY(view);
        const auto shows = [&](Preview::Kind kind) {
            return view->shown() && view->shown()->kind == kind;
        };
        QTRY_VERIFY(shows(Preview::Kind::Picture));
        QCOMPARE(view->shown()->pictureSize, QSize(300, 200));
        key(Qt::Key_Right);
        QTRY_VERIFY(shows(Preview::Kind::Text));
        QCOMPARE(view->shown()->language, u"python"_s);
        key(Qt::Key_Down);
        QTRY_COMPARE(view->shown()->text, u"Привіт"_s);
        // The cursor of the pane goes with it.
        QCOMPARE(current(), u"c.txt"_s);
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(Preview::Kind::Markdown));
        key(Qt::Key_M);
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(Preview::Kind::Text));
        key(Qt::Key_Down);
        QTRY_VERIFY(shows(Preview::Kind::Bytes));
        key(Qt::Key_Down);
        QCOMPARE(current(), u"f.bin"_s);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!m_window->findChild<QuickView *>());
        QVERIFY(list()->hasFocus());
    }

    void keysCanBeChanged() {
        open();
        Commands &commands = m_window->commands();
        key(Qt::Key_F1);
        auto *keys = m_window->findChild<KeysList *>();
        QVERIFY(keys);
        keys->setFilter(u"Show Hidden"_s);
        // The line of the group, then the line of the command; the button for one more key at its
        // end.
        const QPoint more(keys->viewport()->width() - px(20) - px(10), px(40) + px(20));
        QTest::mouseMove(keys->viewport(), more);
        QTest::mouseClick(keys->viewport(), Qt::LeftButton, {}, more);
        // A key that belongs to another command is taken only when it is pressed twice.
        key(Qt::Key_T, Qt::ControlModifier);
        QCOMPARE(commands.find(u"tab.new"_s)->keys().size(), 1);
        key(Qt::Key_T, Qt::ControlModifier);
        QVERIFY(commands.find(u"tab.new"_s)->keys().isEmpty());
        QCOMPARE(commands.find(u"view.hidden"_s)->keys().size(), 3);
        key(Qt::Key_Escape);
        QTRY_VERIFY(list()->hasFocus());
        key(Qt::Key_T, Qt::ControlModifier);
        QVERIFY(m_store->settings.hiddenShown);
        QCOMPARE(m_window->active()->tabCount(), 1);
        // It is still so after the next start.
        m_window.reset();
        m_store.reset();
        m_store = std::make_unique<Store>();
        open();
        QCOMPARE(m_window->commands().find(u"view.hidden"_s)->keys().size(), 3);
        QVERIFY(m_window->commands().find(u"tab.new"_s)->keys().isEmpty());
    }

    void quickViewDoesNotWaitForAPipe() {
        QCOMPARE(::mkfifo(QFile::encodeName(at(u"pipe"_s)).constData(), 0600), 0);
        const Preview preview = loadPreview(QFile::encodeName(at(u"pipe"_s)));
        QCOMPARE(preview.kind, Preview::Kind::Problem);
        QCOMPARE(loadPreview("/nowhere/at all").kind, Preview::Kind::Problem);
    }

    void aWindowMayCloseWhileItReads() {
        {
            MainWindow window(*m_store);
            window.start(QFile::encodeName(m_files->path()), "/");
        }
        QTest::qWait(50);
    }
};

QTEST_MAIN(WindowTest)
#include "window_test.moc"
