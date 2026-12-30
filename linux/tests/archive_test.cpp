#include "window_fixture.h"

#include "archive_dialogs.h"
#include "archives.h"
#include "clipboard.h"
#include "columns.h"
#include "copy_dialog.h"
#include "file_info.h"
#include "file_panel.h"
#include "files_outside.h"
#include "notice.h"
#include "quick_view.h"
#include "search_bar.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QMenu>
#include <QMimeData>

/// Archives in the window: they open like folders, files come out of them, and new ones are made.
class ArchiveTest : public WindowFixture {
    Q_OBJECT

public slots:
    /// What the program would hand to another one.
    void opened(const QUrl &address) { m_opened.append(address.toLocalFile()); }

private:
    QStringList m_opened;

    /// Packs what `names` say, seen from the folder of the files, and waits for the archive.
    void pack(const QString &archive, const QStringList &what, const QString &password = {},
              Operations::PackFormat format = Operations::PackFormat::Zip) const {
        Operations::PackOrder order;
        for (const QString &name : what)
            order.sources.append(QFile::encodeName(at(name)));
        order.folder = QFile::encodeName(QFileInfo(at(archive)).path());
        order.name = QFile::encodeName(QFileInfo(archive).fileName());
        order.password = password;
        order.format = format;
        Operations operations(QFile::encodeName(m_home->filePath(u"packing"_s)));
        QString problem;
        const Operations::JobId job = operations.pack(order, &problem);
        QVERIFY2(job != 0, qPrintable(problem));
        QTRY_VERIFY(operations.job(job) && operations.job(job)->isOver());
        QCOMPARE(operations.job(job)->state, Operations::JobState::Done);
        QVERIFY(exists(archive));
    }

    /// An archive with a text and a folder at the left, an empty folder at the right.
    void openTrip(const QString &password = {}) {
        fill(u"trip/notes.txt"_s, "pack the tent");
        fill(u"trip/days/first.txt"_s, "rain");
        fill(u"trip/days/second.txt"_s, "sun");
        QDir(m_files->path()).mkpath(u"from"_s);
        pack(u"from/trip.zip"_s, {u"trip/notes.txt"_s, u"trip/days"_s}, password);
        openTwo();
    }
    void goInside() const {
        put(u"trip.zip"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
    }
    QByteArray here() const { return m_window->active()->folder(); }

    void typePassword(const QString &password) const {
        PasswordField *field = nullptr;
        QTRY_VERIFY((field = dialog<PasswordField>()));
        QTRY_VERIFY(field->field()->hasFocus());
        type(password);
        key(Qt::Key_Return);
    }

private slots:
    void init() {
        begin();
        m_opened.clear();
        // Nothing may really be started by a test.
        QDesktopServices::setUrlHandler(u"file"_s, this, "opened");
    }
    void cleanup() {
        QDesktopServices::unsetUrlHandler(u"file"_s);
        end();
    }

    void enterGoesInsideAndBackspaceComesBack() {
        openTrip();
        goInside();
        QCOMPARE(here(), QFile::encodeName(at(u"from/trip.zip"_s)));
        QCOMPARE(m_window->active()->archive(), here());
        put(u"days"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"first.txt"_s, u"second.txt"_s}));
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
        QCOMPARE(current(), u"days"_s);
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), QStringList({u"trip.zip"_s}));
        QCOMPARE(current(), u"trip.zip"_s);
        QVERIFY(m_window->active()->archive().isEmpty());
        key(Qt::Key_Left, Qt::AltModifier);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
        QVERIFY(m_opened.isEmpty());
    }

    void aPathLeadsInsideAndATabRemembersIt() {
        openTrip();
        m_window->active()->open(QFile::encodeName(at(u"from/trip.zip/days"_s)));
        QTRY_COMPARE(names(), QStringList({u"first.txt"_s, u"second.txt"_s}));
        const QJsonObject state = m_window->active()->state();
        m_window->active()->open(QFile::encodeName(m_files->path()));
        QTRY_VERIFY(names().contains(u"trip"_s));
        m_window->active()->restore(state, "/");
        QTRY_COMPARE(names(), QStringList({u"first.txt"_s, u"second.txt"_s}));
    }

    void filesAreCopiedOut() {
        openTrip();
        goInside();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/notes.txt"_s), "pack the tent");
        QTRY_COMPARE(read(u"to/days/second.txt"_s), "sun");
        QTRY_VERIFY(quiet());
        QVERIFY(QFileInfo(at(u"to/notes.txt"_s)).isWritable());
    }

    void withASinglePaneTheyGoBesideTheArchive() {
        openTrip();
        goInside();
        while (m_window->paneCount() > 1)
            m_window->removePane(1);
        put(u"notes.txt"_s);
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"from/notes.txt"_s), "pack the tent");
    }

    void aLockedArchiveAsksForItsPassword() {
        openTrip(u"secret"_s);
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        typePassword(u"wrong"_s);
        // The question stays until the password fits.
        QTRY_VERIFY(dialog<PasswordField>() && dialog<PasswordField>()->field()->hasSelectedText());
        QVERIFY(!exists(u"to/notes.txt"_s));
        type(u"secret"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(read(u"to/notes.txt"_s), "pack the tent");
        QVERIFY(!dialog<Dialog>());
        // It is not asked for a second time.
        put(u"days"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/days/first.txt"_s), "rain");
    }

    void aQuietStartAsksToo() {
        openTrip(u"secret"_s);
        m_store->settings.askBeforeCopy = false;
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(dialog<PasswordField>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());
        QVERIFY(quiet());
        key(Qt::Key_F5);
        typePassword(u"secret"_s);
        QTRY_COMPARE(read(u"to/notes.txt"_s), "pack the tent");
    }

    void nothingInsideCanBeChanged() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        const QList<std::pair<int, Qt::KeyboardModifiers>> keys{{Qt::Key_F2, {}},
                                                                {Qt::Key_F6, {}},
                                                                {Qt::Key_F7, {}},
                                                                {Qt::Key_F8, {}},
                                                                {Qt::Key_Delete, Qt::ShiftModifier},
                                                                {Qt::Key_X, Qt::ControlModifier},
                                                                {Qt::Key_F5, Qt::AltModifier}};
        for (const auto &[pressed, modifiers] : keys) {
            m_window->notice()->show(u"nothing yet"_s);
            key(pressed, modifiers);
            QVERIFY(!dialog<Dialog>());
            QVERIFY(!list()->isRenaming());
            QCOMPARE(m_window->notice()->text(), u"Files inside an archive cannot be changed"_s);
        }
        // Nor can anything be put into it from the other pane.
        fill(u"to/new.txt"_s, "new");
        key(Qt::Key_Tab);
        QTRY_COMPARE(names(), QStringList({u"new.txt"_s}));
        m_window->notice()->show(u"nothing yet"_s);
        key(Qt::Key_F5);
        QVERIFY(!dialog<Dialog>());
        QCOMPARE(m_window->notice()->text(), u"Files inside an archive cannot be changed"_s);
    }

    void aSearchInsideLooksThere() {
        openTrip();
        goInside();
        key(Qt::Key_F7, Qt::AltModifier);
        type(u"first"_s);
        Pane *pane = m_window->active();
        QTRY_VERIFY(pane->showsFound() && !pane->isReading() && list()->listing()->count() == 1);
        QCOMPARE(list()->listing()->path(list()->listing()->row(0)->id), "days/first.txt");
        // It is still an archive.
        key(Qt::Key_Down);
        m_window->notice()->show(u"nothing yet"_s);
        key(Qt::Key_F8);
        QCOMPARE(m_window->notice()->text(), u"Files inside an archive cannot be changed"_s);
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/first.txt"_s), "rain");
        // The flat view shows all of it, and Escape comes back.
        run("view.flat");
        QTRY_COMPARE(list()->listing()->count(), 3U);
        key(Qt::Key_Escape);
        QTRY_COMPARE(names(), (QStringList{u"days"_s, u"notes.txt"_s}));
    }

    void aSearchLooksIntoArchivesToo() {
        openTrip();
        fill(u"from/notes.md"_s, "on the disk");
        key(Qt::Key_F7, Qt::AltModifier);
        type(u"notes"_s);
        Pane *pane = m_window->active();
        const auto count = [&] { return pane->showsFound() ? list()->listing()->count() : 0; };
        QTRY_COMPARE(count(), 1U);
        // As a person finds it: in the menu of the search bar.
        for (IconButton *button : pane->searchBar()->findChildren<IconButton *>())
            if (button->toolTip() == u"Narrow Down"_s)
                QTest::mouseClick(button, Qt::LeftButton);
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        QVERIFY(menu);
        for (QAction *action : menu->actions())
            if (action->text() == u"In Archives Too"_s)
                action->trigger();
        menu->close();
        QTRY_VERIFY(pane->searchBar()->query().archives);
        QTRY_COMPARE(count(), 2U);
        const Listing *listing = list()->listing();
        const auto packed = listing->find("trip.zip/notes.txt");
        QVERIFY(packed && listing->isPacked(*packed) && listing->isQuick(*packed));
        QVERIFY(!listing->isPacked(*listing->find("notes.md")));
        // Without a real desktop nobody gives the keys back after a menu.
        m_window->activateWindow();
        list()->setFocus();
        QTRY_VERIFY(list()->hasFocus());
        const auto refuses = [&](int pressed) {
            m_window->notice()->show(u"nothing yet"_s);
            key(pressed);
            return m_window->notice()->text() == u"Files inside an archive cannot be changed"_s;
        };
        // Only what is in the archive cannot be changed.
        list()->setCursorPath("trip.zip/notes.txt");
        QVERIFY(refuses(Qt::Key_F2));
        QVERIFY(!list()->isRenaming());
        QVERIFY(refuses(Qt::Key_F8));
        list()->setCursorPath("notes.md");
        QVERIFY(m_window->commands().find(u"file.trash"_s)->possible());
        // Both at once can be copied, but not moved.
        list()->changeMarks([](Listing &all) { all.markAll(NC_MARK_ALL); });
        QVERIFY(refuses(Qt::Key_F6));
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/notes.txt"_s), "pack the tent");
        QTRY_COMPARE(read(u"to/notes.md"_s), "on the disk");
        // A file from the archive opens as a copy.
        list()->changeMarks([](Listing &all) { all.markAll(NC_UNMARK_ALL); });
        list()->setCursorPath("trip.zip/notes.txt");
        key(Qt::Key_Return);
        QTRY_COMPARE(m_opened.size(), 1);
        QVERIFY(m_opened.constFirst() != at(u"from/trip.zip/notes.txt"_s));
        QFile copy(m_opened.constFirst());
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), "pack the tent");
    }

    void theClipboardCopiesOutOfIt() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_C, Qt::ControlModifier);
        key(Qt::Key_Tab);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(read(u"to/notes.txt"_s), "pack the tent");
    }

    void anotherProgramGetsRealFiles() {
        openTrip();
        goInside();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_C, Qt::ControlModifier);
        const QMimeData *data = QGuiApplication::clipboard()->mimeData();
        QVERIFY(data->hasUrls() && data->hasFormat(gnomeFormat) && isFromArchive(data));
        QVERIFY(!filesOnClipboard().cut);
        // Whoever only looks at the clipboard gets the addresses, and nothing is unpacked.
        const QList<QUrl> places = data->urls();
        QCOMPARE(places.size(), 2);
        for (const QUrl &place : places)
            QVERIFY(!QFileInfo::exists(place.toLocalFile()));

        // An ordinary file in the middle keeps its place.
        const QByteArray ordinary = QFile::encodeName(at(u"trip/notes.txt"_s));
        const QByteArray archive = QFile::encodeName(at(u"from/trip.zip"_s));
        const QList<QByteArray> paths = {archive + "/days", ordinary, archive + "/notes.txt"};
        const std::unique_ptr<QMimeData> dragged(
            dataOutside(new FilesOutside(paths, FilesOutside::Way::Drag), paths));
        QCOMPARE(pathsIn(dragged.get()), paths);
        const QList<QUrl> given = dragged->urls();
        QCOMPARE(given.size(), 3);
        QCOMPARE(given.at(1).toLocalFile(), at(u"trip/notes.txt"_s));
        QFile first(given.at(0).toLocalFile() + u"/first.txt"_s);
        QVERIFY(first.open(QIODevice::ReadOnly));
        QCOMPARE(first.readAll(), "rain");
        QVERIFY(QFileInfo(given.at(2).toLocalFile()).isWritable());
        QCOMPARE(dragged->data(gnomeFormat).split('\n').size(), 4);
        // The same files, so the same places as those on the clipboard.
        QVERIFY(places.contains(given.at(0)) && places.contains(given.at(2)));
    }

    void anotherProgramGetsNothingWithoutThePassword() {
        openTrip(u"open"_s);
        const QByteArray archive = QFile::encodeName(at(u"from/trip.zip"_s));
        const QList<QByteArray> paths = {archive + "/notes.txt"};
        auto *files = new FilesOutside(paths, FilesOutside::Way::Drag);
        emit m_window->list()->leavingArchive(files);
        const std::unique_ptr<QMimeData> dragged(dataOutside(files, paths));
        const auto *notice = m_window->findChild<Notice *>();
        QVERIFY(dragged->urls().isEmpty());
        QTRY_VERIFY(notice->isVisible());
        QVERIFY(notice->text().contains(u"password"_s));
        std::optional<QString> problem;
        Archives::unlock(m_window.get(), archive, u"open"_s,
                         [&problem](const QString &answer) { problem = answer; });
        QTRY_VERIFY(problem.has_value());
        QCOMPARE(*problem, QString());
        // The next try does not remember the failure.
        QCOMPARE(dragged->urls().size(), 1);
        QVERIFY(QFileInfo::exists(dragged->urls().constFirst().toLocalFile()));
    }

    void whatIsDraggedOutIsUnpackedAtTheEdgeOfTheWindow() {
        openTrip();
        const QList<QByteArray> paths = {QFile::encodeName(at(u"from/trip.zip"_s)) + "/days"};
        auto *files = new FilesOutside(paths, FilesOutside::Way::Drag);
        const std::unique_ptr<QMimeData> dragged(dataOutside(files, paths));
        const QString place = QFile::decodeName(files->places().constFirst());
        QTest::qWait(50);
        QVERIFY(!QFileInfo::exists(place));
        files->expectQuestion();
        QTRY_VERIFY(QFileInfo::exists(place + u"/second.txt"_s));
    }

    void extractingMakesAFolderAndCanBeUndone() {
        openTrip();
        put(u"trip.zip"_s);
        key(Qt::Key_F9, Qt::AltModifier | Qt::ShiftModifier);
        QTRY_COMPARE(read(u"from/trip/notes.txt"_s), "pack the tent");
        QTRY_COMPARE(names(), QStringList({u"trip"_s, u"trip.zip"_s}));
        QTRY_VERIFY(quiet() && m_window->operations().undoLabel());
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"trip.zip"_s}));

        key(Qt::Key_F9, Qt::AltModifier);
        QTRY_VERIFY(dialog<CopyDialog>());
        const auto fields = dialog<CopyDialog>()->findChildren<TextField *>();
        QCOMPARE(std::count_if(fields.cbegin(), fields.cend(),
                               [](const TextField *one) { return one->isVisible(); }),
                 1);
        key(Qt::Key_F9);
        QTRY_COMPARE(read(u"to/trip/days/first.txt"_s), "rain");
    }

    void onlyArchivesCanBeExtracted() {
        openTrip();
        fill(u"from/a.txt"_s, "a");
        QTRY_VERIFY(names().contains(u"a.txt"_s));
        const Command *extract = m_window->commands().find(u"archive.extract"_s);
        put(u"trip.zip"_s);
        QVERIFY(extract->isPossible());
        put(u"a.txt"_s);
        QVERIFY(!extract->isPossible());
        key(Qt::Key_A, Qt::ControlModifier);
        QVERIFY(!extract->isPossible());
    }

    void aNewArchiveIsMade() {
        fill(u"from/a.txt"_s, "first");
        fill(u"from/b.txt"_s, "second");
        openTwo();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5, Qt::AltModifier);
        auto *made = dialog<PackDialog>();
        QVERIFY(made);
        // It is named after the folder. The name is selected, so typing replaces it.
        QCOMPARE(made->findChildren<TextField *>().at(0)->text(), u"from"_s);
        type(u"both"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(exists(u"from/both.zip"_s));
        QTRY_VERIFY(quiet());
        QCOMPARE(marked(), 0U);
        QTRY_COMPARE(names(), QStringList({u"a.txt"_s, u"b.txt"_s, u"both.zip"_s}));
        // The new archive is what the person wants to see.
        QTRY_COMPARE(current(), u"both.zip"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"a.txt"_s, u"b.txt"_s}));
    }

    void aNewArchiveCanHaveAPasswordAndReplaceAnOldOne() {
        fill(u"from/a.txt"_s, "first");
        fill(u"to/a.zip"_s, "old");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F5, Qt::AltModifier);
        auto *made = dialog<PackDialog>();
        QVERIFY(made);
        QVERIFY(!made->findChildren<Switch *>().at(0)->isVisible());
        Choice *where = made->findChildren<Choice *>().at(0);
        QTest::mouseClick(where, Qt::LeftButton, {},
                          {where->width() - px(20), where->height() / 2});
        Switch *replace = made->findChildren<Switch *>().at(0);
        QVERIFY(replace->isVisible());
        QTest::mouseClick(replace, Qt::LeftButton);
        QVERIFY(replace->isOn());
        made->findChild<PasswordField *>()->field()->setFocus();
        type(u"secret"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(quiet() && QFileInfo(at(u"to/a.zip"_s)).size() > 10);
        QCOMPARE(m_store->settings.packToOther, true);
        QVERIFY(QFile::exists(m_home->filePath(u"data/Trash/files/a.zip"_s)));
        NcError error;
        const QByteArray path = QFile::encodeName(at(u"to/a.zip"_s));
        QVERIFY(nc_archive_needs_password(reinterpret_cast<const uint8_t *>(path.constData()),
                                          static_cast<size_t>(path.size()), &error));
    }

    void everyKindCanBeMadeAndOpened() {
        fill(u"trip/notes.txt"_s, "pack the tent");
        fill(u"trip/days/first.txt"_s, "rain");
        QDir(m_files->path()).mkpath(u"from"_s);
        using Format = Operations::PackFormat;
        const QList<std::pair<QString, Format>> kinds{
            {u"a.7z"_s, Format::SevenZip},    {u"a.tar"_s, Format::Tar},
            {u"a.tar.gz"_s, Format::TarGz},   {u"a.tar.xz"_s, Format::TarXz},
            {u"a.tar.zst"_s, Format::TarZst}, {u"a.zip"_s, Format::Zip}};
        for (const auto &[name, format] : kinds)
            pack(u"from/"_s + name, {u"trip/notes.txt"_s, u"trip/days"_s}, {}, format);
        openTwo();
        QCOMPARE(names().size(), kinds.size());
        for (const auto &[name, format] : kinds) {
            put(name);
            key(Qt::Key_Return);
            QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
            key(Qt::Key_Backspace);
            QTRY_COMPARE(names().size(), kinds.size());
        }
    }

    void aChangedArchiveIsReadAgain() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        fill(u"trip/later.txt"_s, "home");
        pack(u"trip/new.zip"_s, {u"trip/notes.txt"_s, u"trip/later.txt"_s});
        // As most programs do it: a finished file takes the place of the old one.
        QCOMPARE(::rename(qPrintable(at(u"trip/new.zip"_s)), qPrintable(at(u"from/trip.zip"_s))),
                 0);
        QTRY_COMPARE(names(), QStringList({u"later.txt"_s, u"notes.txt"_s}));
        QCOMPARE(current(), u"notes.txt"_s);
        // The new file is watched as well.
        QVERIFY(QFile::remove(at(u"from/trip.zip"_s)));
        QTRY_VERIFY(!list()->listing());
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), QStringList());
    }

    void quickViewLooksInside() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Space);
        const auto *view = m_window->findChild<QuickView *>();
        QVERIFY(view);
        QTRY_VERIFY(view->shown());
        QCOMPARE(view->shown()->text, u"pack the tent"_s);
        key(Qt::Key_Left);
        QTRY_VERIFY(view->shown() && view->shown()->kind == Preview::Kind::Folder);
        QCOMPARE(view->shown()->files, 2U);
    }

    void quickViewUnlocks() {
        openTrip(u"secret"_s);
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Space);
        const QPointer<QuickView> view = m_window->findChild<QuickView *>();
        QTRY_VERIFY(view->shown());
        QVERIFY(view->shown()->isLocked);
        key(Qt::Key_Return);
        typePassword(u"secret"_s);
        QTRY_VERIFY(view && view->shown() && !view->shown()->isLocked);
        QCOMPARE(view->shown()->text, u"pack the tent"_s);
    }

    void enterOpensACopyInTheProgram() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_opened.size(), 1);
        QFile copy(m_opened.constFirst());
        QCOMPARE(QFileInfo(copy).fileName(), u"notes.txt"_s);
        QVERIFY(m_opened.constFirst().startsWith(m_home->path()));
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), "pack the tent");
        // Nothing is locked for root, so this looks at the permissions themselves.
        QVERIFY(!(copy.permissions() & QFile::WriteOwner));
    }

    void aLockedFileIsOpenedAfterItsPassword() {
        openTrip(u"secret"_s);
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Return);
        typePassword(u"secret"_s);
        QTRY_COMPARE(m_opened.size(), 1);
    }

    void anArchiveCanGoToItsProgramInstead() {
        openTrip();
        m_window->active()->setArchivesOpened(false);
        put(u"trip.zip"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_opened, QStringList({at(u"from/trip.zip"_s)}));
        // This key always looks inside.
        key(Qt::Key_PageDown, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
    }

    void aDocumentOpensLikeAFolderOnlyOnRequest() {
        openTrip();
        QVERIFY(QFile::rename(at(u"from/trip.zip"_s), at(u"from/trip.docx"_s)));
        fill(u"from/plain.txt"_s, "no archive");
        QTRY_COMPARE(names(), QStringList({u"plain.txt"_s, u"trip.docx"_s}));
        put(u"trip.docx"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_opened.size(), 1);
        key(Qt::Key_PageDown, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), QStringList({u"plain.txt"_s, u"trip.docx"_s}));
        put(u"plain.txt"_s);
        key(Qt::Key_PageDown, Qt::ControlModifier);
        QTRY_VERIFY(!list()->listing());
        QVERIFY(list()->message().contains(u"is not a folder"_s));
    }

    void aBrokenArchiveSaysSo() {
        fill(u"from/broken.zip"_s, "this is no archive");
        openTwo();
        put(u"broken.zip"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(!list()->listing() && !m_window->active()->isReading());
        QVERIFY(!list()->message().isEmpty());
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), QStringList({u"broken.zip"_s}));
    }

    void theInspectorKnowsWhatTheArchiveKnows() {
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Return, Qt::AltModifier);
        FileInfo *inspector = m_window->inspector();
        QTRY_VERIFY(!inspector->factNamed(u"Modified"_s).isEmpty());
        QVERIFY(inspector->factNamed(u"Where"_s).endsWith(u"from/trip.zip"_s));
        QVERIFY(inspector->factNamed(u"Owner"_s).isEmpty());
        QTRY_VERIFY(inspector->view()->shown());
        QCOMPARE(inspector->view()->shown()->text, u"pack the tent"_s);
    }

    void columnsAndOpenedFoldersWork() {
        openTrip();
        goInside();
        put(u"days"_s);
        key(Qt::Key_Right);
        QTRY_COMPARE(names(),
                     QStringList({u"days"_s, u"first.txt"_s, u"second.txt"_s, u"notes.txt"_s}));
        m_window->setOnePane(true);
        m_window->active()->setView(FileList::View::Columns);
        QTRY_COMPARE(names(), QStringList({u"days"_s, u"notes.txt"_s}));
        QTRY_VERIFY(!m_window->active()->columns()->above().isEmpty());
        const FileList *before = m_window->active()->columns()->above().constLast();
        QTRY_VERIFY(before->listing());
        QCOMPARE(names(before), QStringList({u"trip.zip"_s}));
    }

    void copiesOfAnOldProgramAreRemoved() {
        const QString old = m_home->filePath(u"taken-out/12345/ab/1"_s);
        QVERIFY(QDir().mkpath(old));
        openTrip();
        goInside();
        put(u"notes.txt"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_opened.size(), 1);
        Archives::removeOldCopies();
        QVERIFY(!QFile::exists(old));
        // What this program has unpacked stays as long as it runs.
        QVERIFY(QFile::exists(m_opened.constFirst()));
    }
};

QTEST_MAIN(ArchiveTest)
#include "archive_test.moc"
