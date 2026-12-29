#include "window_fixture.h"

#include "clipboard.h"
#include "conflicts_dialog.h"
#include "copy_dialog.h"
#include "file_info.h"
#include "history_window.h"
#include "job_panel.h"
#include "notice.h"
#include "permissions_dialog.h"

#include <QClipboard>
#include <QMimeData>

#include <sys/stat.h>
#include <unistd.h>

using Answer = Operations::Answer;

/// What the keys do with files, all the way from the key to the disk and back into the lists.
class OperationsTest : public WindowFixture {
    Q_OBJECT

private:
    QStringList trashed() const {
        return QDir(m_home->filePath(u"data/Trash/files"_s))
            .entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    }

    void setMode(const QString &name, uint mode) const {
        QCOMPARE(::chmod(QFile::encodeName(at(name)).constData(), mode), 0);
    }
    uint modeOf(const QString &name) const {
        struct stat found{};
        return ::stat(QFile::encodeName(at(name)).constData(), &found) == 0 ? found.st_mode & 07777U
                                                                            : ~0U;
    }
    /// A button of the open dialog.
    Button *buttonOf(const QString &text) const {
        for (Button *button : dialog<Dialog>()->findChildren<Button *>())
            if (button->text() == text)
                return button;
        return nullptr;
    }

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void copyingShowsAPlanAndTheSameKeyStartsIt() {
        fill(u"from/a.txt"_s, "hello");
        fill(u"from/b.txt"_s, "more");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_Insert);
        key(Qt::Key_Insert);
        QCOMPARE(marked(), 2U);
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        QVERIFY(!exists(u"to/a.txt"_s));
        key(Qt::Key_F5);
        QTRY_COMPARE(names(m_window->other()->list()), QStringList({u"a.txt"_s, u"b.txt"_s}));
        QTRY_VERIFY(quiet());
        QVERIFY(!dialog<CopyDialog>());
        QCOMPARE(read(u"to/a.txt"_s), "hello");
        QCOMPARE(read(u"from/a.txt"_s), "hello");
        QCOMPARE(marked(), 0U);
        // The marks can come back for the next step.
        key(Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(marked(), 2U);
    }

    void thePlanCanGoElsewhereAndUnderAnotherName() {
        fill(u"from/a.txt"_s, "hello");
        QDir(m_files->path()).mkpath(u"third"_s);
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F5);
        const auto fields = dialog<CopyDialog>()->findChildren<TextField *>();
        QVERIFY(fields.size() >= 2 && fields.at(0)->isVisible() && fields.at(1)->isVisible());
        fields.at(0)->setFocus();
        fields.at(0)->selectAll();
        type(u"../third"_s);
        fields.at(1)->setFocus();
        fields.at(1)->selectAll();
        type(u"z.txt"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(read(u"third/z.txt"_s), "hello");
        QVERIFY(!exists(u"to/a.txt"_s));
    }

    void withoutThePlanItStartsAtOnce() {
        fill(u"from/inner/deep.txt"_s, "deep");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        put(u"inner"_s);
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/inner/deep.txt"_s), "deep");
        QVERIFY(!dialog<Dialog>());
    }

    void movingTakesTheSourceAwayAndUndoBringsItBack() {
        fill(u"from/a.txt"_s, "hello");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F6);
        QTRY_COMPARE(names(), QStringList());
        QTRY_COMPARE(names(m_window->other()->list()), QStringList({u"a.txt"_s}));
        QTRY_VERIFY(m_window->operations().undoLabel().has_value());
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"a.txt"_s}));
        QCOMPARE(read(u"from/a.txt"_s), "hello");
        QTRY_VERIFY(!exists(u"to/a.txt"_s));
        QTRY_VERIFY(m_window->operations().redoLabel().has_value());
        key(Qt::Key_Y, Qt::ControlModifier);
        QTRY_COMPARE(read(u"to/a.txt"_s), "hello");
        QTRY_VERIFY(!exists(u"from/a.txt"_s));
    }

    void takenNamesAreAskedAboutTogetherAndBeforeTheStart() {
        fill(u"from/new.txt"_s, "newer text");
        fill(u"to/new.txt"_s, "old", 5000);
        fill(u"from/old.txt"_s, "old", 5000);
        fill(u"to/old.txt"_s, "newer text");
        fill(u"from/free.txt"_s, "free");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5);
        QTRY_VERIFY(dialog<ConflictsDialog>());
        QVERIFY(!exists(u"to/free.txt"_s));
        auto *names = dialog<ConflictsDialog>()->findChild<ConflictList *>();
        QCOMPARE(names->conflicts().size(), 2);
        QCOMPARE(names->openCount(), 2);
        // In the order of the names: "new.txt" is replaced, both "old.txt" stay.
        key(Qt::Key_R);
        key(Qt::Key_B);
        QCOMPARE(names->openCount(), 0);
        key(Qt::Key_Return);
        QTRY_COMPARE(read(u"to/free.txt"_s), "free");
        QTRY_COMPARE(read(u"to/new.txt"_s), "newer text");
        QTRY_COMPARE(read(u"to/old (2).txt"_s), "old");
        QCOMPARE(read(u"to/old.txt"_s), "newer text");
        QCOMPARE(trashed(), QStringList({u"new.txt"_s}));
    }

    void identicalFilesAndFoldersNeedNoAnswer() {
        fill(u"from/inner/same.txt"_s, "same", 100);
        fill(u"from/inner/new.txt"_s, "new");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        put(u"inner"_s);
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/inner/new.txt"_s), "new");
        QTRY_VERIFY(quiet());
        QVERIFY(QFile::remove(at(u"to/inner/new.txt"_s)));
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/inner/new.txt"_s), "new");
        QTRY_VERIFY(quiet());
        QVERIFY(!dialog<Dialog>());
        QTRY_COMPARE(m_window->operations().jobs().last().files.skipped, 1U);
        QCOMPARE(trashed(), QStringList());
    }

    void leavingTheQuestionsStartsNothing() {
        fill(u"from/a.txt"_s, "newer text");
        fill(u"to/a.txt"_s, "old", 5000);
        m_store->settings.askBeforeCopy = false;
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(dialog<ConflictsDialog>());
        key(Qt::Key_Escape);
        QVERIFY(!dialog<ConflictsDialog>());
        QTest::qWait(60);
        QCOMPARE(read(u"to/a.txt"_s), "old");
        QVERIFY(m_window->operations().jobs().isEmpty());
    }

    void aCopyBesideItselfGetsAnotherName() {
        fill(u"from/a.txt"_s, "hello");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F5, Qt::ShiftModifier);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"a copy.txt"_s, u"a.txt"_s}));
        QCOMPARE(read(u"from/a copy.txt"_s), "hello");
    }

    void aNameIsChangedInItsRow() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        fill(u"from/c.txt"_s, "c");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F2);
        type(u"x"_s);
        // The arrow saves the name and opens the next one.
        key(Qt::Key_Down);
        QVERIFY(list()->isRenaming());
        type(u"y"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"c.txt"_s, u"x.txt"_s, u"y.txt"_s}));
        QTRY_COMPARE(current(), u"y.txt"_s);
        QCOMPARE(read(u"from/x.txt"_s), "a");
        // The name is seen a moment before the job is over.
        QTRY_VERIFY(m_window->operations().undoLabel() &&
                    m_window->operations().undoLabel()->firstName == "b.txt");
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"b.txt"_s, u"c.txt"_s, u"x.txt"_s}));
    }

    void aTakenNameIsRefusedInTheRow() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F2);
        type(u"b"_s);
        key(Qt::Key_Return);
        QVERIFY(list()->isRenaming());
        key(Qt::Key_Escape);
        QCOMPARE(read(u"from/b.txt"_s), "b");
        QCOMPARE(read(u"from/a.txt"_s), "a");
    }

    void aNewFolderCanHaveFoldersInside() {
        openTwo();
        key(Qt::Key_F7);
        type(u"one/two/three"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(QFileInfo(at(u"from/one/two/three"_s)).isDir());
        QTRY_COMPARE(current(), u"one"_s);
        key(Qt::Key_F7, Qt::ShiftModifier);
        type(u"there"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(QFileInfo(at(u"to/there"_s)).isDir());
        key(Qt::Key_F4, Qt::ShiftModifier);
        type(u"note.txt"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(read(u"from/note.txt"_s), "");
        QTRY_COMPARE(current(), u"note.txt"_s);
    }

    void theTrashAsksAndUndoBringsBack() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_Delete);
        QVERIFY(dialog<Dialog>());
        QVERIFY(exists(u"from/a.txt"_s));
        key(Qt::Key_Return);
        QTRY_COMPARE(names(), QStringList({u"b.txt"_s}));
        QCOMPARE(trashed(), QStringList({u"a.txt"_s}));
        // The cursor stays where it was, so the next one can go the same way.
        QTRY_COMPARE(current(), u"b.txt"_s);
        QTRY_VERIFY(m_window->operations().undoLabel().has_value());
        QTRY_VERIFY(m_window->notice()->isVisible());
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"a.txt"_s, u"b.txt"_s}));
        QCOMPARE(read(u"from/a.txt"_s), "a");
        QTRY_COMPARE(trashed(), QStringList());
    }

    void deletingForGoodAlwaysAsks() {
        fill(u"from/a.txt"_s, "a");
        m_store->settings.askBeforeTrash = false;
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_Delete, Qt::ShiftModifier);
        QVERIFY(dialog<Dialog>());
        key(Qt::Key_Escape);
        QVERIFY(exists(u"from/a.txt"_s));
        key(Qt::Key_Delete, Qt::ShiftModifier);
        key(Qt::Key_Return);
        QTRY_VERIFY(!exists(u"from/a.txt"_s));
        QCOMPARE(trashed(), QStringList());
    }

    void theClipboardCopiesAndMoves() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_C, Qt::ControlModifier);
        QVERIFY(QGuiApplication::clipboard()->text().endsWith(u"/from/a.txt"_s));
        // In the same folder the copy gets a free name by itself.
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"a (2).txt"_s, u"a.txt"_s, u"b.txt"_s}));
        put(u"b.txt"_s);
        key(Qt::Key_X, Qt::ControlModifier);
        QVERIFY(filesOnClipboard().cut);
        key(Qt::Key_Tab);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"b.txt"_s}));
        QTRY_VERIFY(!exists(u"from/b.txt"_s));
        QVERIFY(!hasFilesOnClipboard());
    }

    void filesOfOtherProgramsCanBePasted() {
        fill(u"from/two words.txt"_s, "a");
        openTwo();
        auto *data = new QMimeData;
        data->setData(u"text/uri-list"_s,
                      "file://" + QFile::encodeName(at(u"from"_s)) + "/two%20words.txt\r\n");
        QGuiApplication::clipboard()->setMimeData(data);
        key(Qt::Key_Tab);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"two words.txt"_s}));
        QVERIFY(exists(u"from/two words.txt"_s));
    }

    void aTextBecomesAFile() {
        openTwo();
        QClipboard *clipboard = QGuiApplication::clipboard();
        clipboard->setText(u"Straße\nand more"_s);
        QVERIFY(m_window->commands().find(u"edit.paste"_s)->possible());
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(read(u"from/Pasted text.txt"_s), "Straße\nand more");
        QTRY_COMPARE(current(), u"Pasted text.txt"_s);
        clipboard->setText(u"{\"a\": [1, 2]}"_s);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(current(), u"Pasted text.json"_s);
        clipboard->setText(u"again"_s);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(current(), u"Pasted text (2).txt"_s);
        QCOMPARE(read(u"from/Pasted text (2).txt"_s), "again");
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(names(), QStringList({u"Pasted text.json"_s, u"Pasted text.txt"_s}));
        QCOMPARE(trashed(), QStringList({u"Pasted text (2).txt"_s}));
    }

    void aPictureBecomesAFile() {
        openTwo();
        QImage picture(40, 30, QImage::Format_RGB32);
        picture.fill(Qt::darkCyan);
        QGuiApplication::clipboard()->setImage(picture);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(current(), u"Pasted picture.png"_s);
        const QImage pasted(at(u"from/Pasted picture.png"_s));
        QCOMPARE(pasted.size(), picture.size());
        QCOMPARE(pasted.pixelColor(5, 5), QColor(Qt::darkCyan));

        // What is a file already stays as it is.
        auto *data = new QMimeData;
        data->setData(u"image/jpeg"_s, "the bytes of the camera");
        QGuiApplication::clipboard()->setMimeData(data);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(read(u"from/Pasted picture.jpg"_s), "the bytes of the camera");

        // A table has a text and a picture of it.
        data = new QMimeData;
        data->setImageData(picture);
        data->setText(u"1\t2"_s);
        QGuiApplication::clipboard()->setMimeData(data);
        key(Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(read(u"from/Pasted text.txt"_s), "1\t2");
    }

    void aPasswordDoesNotBecomeAFile() {
        openTwo();
        auto *data = new QMimeData;
        data->setText(u"correct horse"_s);
        data->setData(u"x-kde-passwordManagerHint"_s, "secret");
        QGuiApplication::clipboard()->setMimeData(data);
        key(Qt::Key_V, Qt::ControlModifier);
        QTest::qWait(150);
        QCOMPARE(names(), QStringList());
        QGuiApplication::clipboard()->clear();
    }

    void droppedFilesGoIntoTheFolder() {
        fill(u"from/a.txt"_s, "a");
        QDir(m_files->path()).mkpath(u"to/inner"_s);
        openTwo();
        emit m_window->other()->list()->dropped({QFile::encodeName(at(u"from/a.txt"_s))},
                                                QFile::encodeName(at(u"to/inner"_s)),
                                                Qt::MoveAction);
        QTRY_COMPARE(read(u"to/inner/a.txt"_s), "a");
        QTRY_VERIFY(!exists(u"from/a.txt"_s));
    }

    void whatDidNotWorkStaysSelected() {
        if (::geteuid() == 0)
            QSKIP("root may read everything");
        fill(u"from/a.txt"_s, "a");
        fill(u"from/secret.txt"_s, "secret");
        QCOMPARE(::chmod(QFile::encodeName(at(u"from/secret.txt"_s)).constData(), 0), 0);
        m_store->settings.askBeforeCopy = false;
        openTwo();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/a.txt"_s), "a");
        QTRY_COMPARE(chosen(), QStringList({u"from/secret.txt"_s}));
        QCOMPARE(marked(), 1U);
        QVERIFY(m_window->findChild<JobBar *>()->isVisible());
        // The same key once more, now that it may be read.
        QCOMPARE(::chmod(QFile::encodeName(at(u"from/secret.txt"_s)).constData(), 0600), 0);
        key(Qt::Key_F5);
        QTRY_COMPARE(read(u"to/secret.txt"_s), "secret");
        QTRY_COMPARE(marked(), 0U);
    }

    void theListOfJobsOpensAndCloses() {
        fill(u"from/a.txt"_s, "a");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        key(Qt::Key_J, Qt::ControlModifier);
        QVERIFY(dialog<JobPanel>());
        key(Qt::Key_Escape);
        QVERIFY(!dialog<JobPanel>());
        QVERIFY(list()->hasFocus());
    }

    void permissionsAreChangedAndComeBack() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        setMode(u"from/a.txt"_s, 0644);
        setMode(u"from/b.txt"_s, 0600);
        openTwo();
        put(u"a.txt"_s);
        run("file.permissions");
        QTRY_VERIFY(dialog<PermissionsDialog>());
        auto *grid = dialog<PermissionsDialog>()->grid();
        QCOMPARE(grid->on(), 0644U);
        QVERIFY(!buttonOf(u"Change"_s)->isEnabled());
        // The others may not read it any more: two lines down.
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_Space);
        QCOMPARE(grid->on(), 0640U);
        key(Qt::Key_Return);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 0640U);
        QTRY_VERIFY(quiet() && !dialog<PermissionsDialog>());
        QTRY_VERIFY(m_window->commands().find(u"edit.undo"_s)->possible());

        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 0644U);
        QTRY_VERIFY(quiet());

        // Two that are not alike: only what is clicked is changed.
        key(Qt::Key_A, Qt::ControlModifier);
        run("file.permissions");
        QTRY_VERIFY(dialog<PermissionsDialog>());
        grid = dialog<PermissionsDialog>()->grid();
        QCOMPARE(grid->on(), 0600U);
        QCOMPARE(grid->mixed(), 0044U);
        const auto click = [&](int row, int column) {
            QTest::mouseClick(grid, Qt::LeftButton, {}, grid->box(row, column).center());
        };
        click(1, 1);
        QCOMPARE(grid->on(), 0620U);
        for (int time = 0; time < 3; ++time)
            click(2, 0);
        QCOMPARE(grid->mixed(), 0044U);
        QTest::mouseClick(buttonOf(u"Change"_s), Qt::LeftButton);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 0664U);
        QTRY_COMPARE(modeOf(u"from/b.txt"_s), 0620U);
        QTRY_VERIFY(quiet());
    }

    void aNumberIsAnExactMode() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        setMode(u"from/a.txt"_s, 0755);
        setMode(u"from/b.txt"_s, 0600);
        openTwo();
        key(Qt::Key_A, Qt::ControlModifier);
        run("file.permissions");
        QTRY_VERIFY(dialog<PermissionsDialog>());
        auto *made = dialog<PermissionsDialog>();
        auto *number = made->findChild<TextField *>();
        QCOMPARE(number->text(), QString());
        number->setFocus();
        type(u"64"_s);
        QVERIFY(!buttonOf(u"Change"_s)->isEnabled());
        type(u"0"_s);
        QCOMPARE(made->grid()->on(), 0640U);
        QCOMPARE(made->change().take, 07137U);
        key(Qt::Key_Return);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 0640U);
        QTRY_COMPARE(modeOf(u"from/b.txt"_s), 0640U);
        QTRY_VERIFY(quiet());
    }

    void aFolderGivesItsPermissionsToWhatIsInIt() {
        fill(u"from/f/a.txt"_s, "a");
        setMode(u"from/f/a.txt"_s, 0600);
        setMode(u"from/f"_s, 0755);
        openTwo();
        put(u"f"_s);
        run("file.permissions");
        QTRY_VERIFY(dialog<PermissionsDialog>());
        auto *inside = dialog<PermissionsDialog>()->findChild<Switch *>();
        QVERIFY(inside->isVisible());
        QTest::mouseClick(inside, Qt::LeftButton);
        QTest::mouseClick(buttonOf(u"Change"_s), Qt::LeftButton);
        // But the text does not become a program.
        QTRY_COMPARE(modeOf(u"from/f/a.txt"_s), 0644U);
        QCOMPARE(modeOf(u"from/f"_s), 0755U);
        QTRY_VERIFY(quiet());
        run("edit.undo");
        QTRY_COMPARE(modeOf(u"from/f/a.txt"_s), 0600U);
        QTRY_VERIFY(quiet());
    }

    void ofALinkTheFileIsMeant() {
        fill(u"from/a.txt"_s, "a");
        setMode(u"from/a.txt"_s, 0644);
        QVERIFY(QFile::link(at(u"from/a.txt"_s), at(u"from/link"_s)));
        QVERIFY(QFile::link(u"nowhere"_s, at(u"from/lost"_s)));
        openTwo();
        put(u"link"_s);
        run("file.permissions");
        QTRY_VERIFY(dialog<PermissionsDialog>());
        QCOMPARE(dialog<PermissionsDialog>()->grid()->on(), 0644U);
        key(Qt::Key_Space);
        key(Qt::Key_Return);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 0244U);
        QTRY_VERIFY(quiet() && !dialog<Dialog>());
        put(u"lost"_s);
        run("file.permissions");
        QTRY_VERIFY(dialog<Dialog>());
        QVERIFY(!dialog<PermissionsDialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());
    }

    void theInspectorChangesPermissionsToo() {
        fill(u"from/a.txt"_s, "a");
        setMode(u"from/a.txt"_s, 0644);
        openTwo();
        put(u"a.txt"_s);
        run("view.inspector");
        const auto access = [this] {
            for (const FileInfo *info : m_window->findChildren<FileInfo *>())
                if (info->isVisible())
                    return info->factNamed(u"Access"_s);
            return QString();
        };
        QTRY_COMPARE(access(), u"rw-r--r--  644"_s);
        IconButton *change = nullptr;
        for (FileInfo *info : m_window->findChildren<FileInfo *>())
            if (info->isVisible())
                change = info->findChild<IconButton *>();
        QVERIFY(change);
        QTest::mouseClick(change, Qt::LeftButton);
        QTRY_VERIFY(dialog<PermissionsDialog>());
        // As `ls` writes it: the special one is in the place of the x.
        dialog<PermissionsDialog>()->findChild<TextField *>()->setFocus();
        key(Qt::Key_A, Qt::ControlModifier);
        type(u"4744"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(modeOf(u"from/a.txt"_s), 04744U);
        QTRY_COMPARE(access(), u"rwsr--r--  4744"_s);
        QTRY_VERIFY(quiet());
        run("edit.undo");
        QTRY_COMPARE(access(), u"rw-r--r--  644"_s);
        QTRY_VERIFY(quiet());
    }

    void anyStepOfTheHistoryIsUndone() {
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        m_store->settings.askBeforeCopy = false;
        m_store->settings.askBeforeTrash = false;
        openTwo();
        put(u"a.txt"_s);
        key(Qt::Key_F5);
        QTRY_VERIFY(exists(u"to/a.txt"_s) && quiet());
        put(u"b.txt"_s);
        key(Qt::Key_F8);
        QTRY_VERIFY(!exists(u"from/b.txt"_s) && quiet());

        run("edit.history");
        auto *history = dialog<HistoryWindow>();
        QVERIFY(history);
        HistoryList *steps = history->list();
        QCOMPARE(steps->steps().size(), 2);
        const auto copy = steps->steps().at(1);
        QCOMPARE(describe(copy), u"Copied “a.txt”"_s);
        QCOMPARE(QFile::decodeName(copy.to), at(u"to"_s));
        QVERIFY(qAbs(copy.started - QDateTime::currentSecsSinceEpoch()) < 60);
        // The copy, which was not the last thing.
        QTest::mouseClick(steps->viewport(), Qt::LeftButton, {}, steps->buttonOf(copy.id).center());
        QTRY_VERIFY(!exists(u"to/a.txt"_s));
        QVERIFY(!exists(u"from/b.txt"_s));
        QTRY_COMPARE(steps->steps().at(1).state, Operations::Step::State::CanRedo);
        // Back again with the keys. They mean the step under the cursor.
        steps->setFocus();
        key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(exists(u"to/a.txt"_s));
        QVERIFY(!exists(u"from/b.txt"_s));
        QTRY_COMPARE(steps->steps().at(1).state, Operations::Step::State::CanUndo);
        key(Qt::Key_Up);
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(exists(u"from/b.txt"_s));
        QVERIFY(exists(u"to/a.txt"_s));
        // Searching, and going to the folder.
        steps->setFilter(u"a.txt"_s);
        QVERIFY(steps->rectOf(copy.id).isValid());
        QVERIFY(!steps->rectOf(steps->steps().at(0).id).isValid());
        QTRY_VERIFY(quiet());
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<HistoryWindow>());
        QTRY_COMPARE(QFile::decodeName(m_window->active()->folder()), at(u"to"_s));
        QTRY_COMPARE(current(), u"a.txt"_s);
    }

    void aCopyLeavesThingsOutAndMakesItsFolder() {
        fill(u"from/app/code.js"_s, "code");
        fill(u"from/app/node_modules/left.js"_s, "left");
        fill(u"from/app/lib/old.tmp"_s, "tmp");
        openTwo();
        put(u"app"_s);
        key(Qt::Key_F5);
        auto *copy = dialog<CopyDialog>();
        QVERIFY(copy);
        const auto named = [&](const QString &text) {
            for (Button *button : copy->findChildren<Button *>())
                if (button->text() == text)
                    return button;
            return static_cast<Button *>(nullptr);
        };
        const auto label = [&](const QString &text) {
            const auto labels = copy->findChildren<Label *>();
            return std::any_of(labels.cbegin(), labels.cend(), [&](const Label *one) {
                return one->isVisible() && one->text().contains(text);
            });
        };
        QTRY_VERIFY(label(u"3 files"_s));
        // The options are folded away at first.
        const auto switches = copy->findChildren<Switch *>();
        const auto shown = [&] {
            return std::count_if(switches.cbegin(), switches.cend(),
                                 [](const Switch *one) { return one->isVisible(); });
        };
        QCOMPARE(shown(), 1);
        QTest::mouseClick(named(u"Options"_s), Qt::LeftButton);
        QCOMPARE(shown(), 3);
        QCOMPARE(m_store->settings.leaveOut, u"node_modules; .git; *.tmp"_s);
        switches.at(1)->setFocus();
        key(Qt::Key_Space);
        QTRY_VERIFY(label(u"1 file"_s) && label(u"2 left out"_s));
        // Now the field has the keys, with everything in it selected.
        type(u"node_modules"_s);
        QTRY_VERIFY(label(u"2 files"_s) && label(u"1 left out"_s));
        auto *to = copy->findChild<TextField *>();
        to->setFocus();
        to->selectAll();
        type(at(u"to/new/deep"_s));
        QTRY_VERIFY(label(u"will be created"_s));
        QVERIFY(!exists(u"to/new"_s));
        key(Qt::Key_F5);
        QTRY_VERIFY(exists(u"to/new/deep/app/code.js"_s) && quiet());
        QVERIFY(exists(u"to/new/deep/app/lib/old.tmp"_s));
        QVERIFY(!exists(u"to/new/deep/app/node_modules"_s));
        QCOMPARE(m_store->settings.leaveOut, u"node_modules"_s);
        // One step back takes the new folders away too.
        QTRY_VERIFY(m_window->operations().undoLabel());
        key(Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!exists(u"to/new"_s));
    }

    void olderFilesAreReplacedWithOneClick() {
        fill(u"from/a.txt"_s, "new a");
        fill(u"to/a.txt"_s, "old a");
        fill(u"from/b.txt"_s, "old b");
        fill(u"to/b.txt"_s, "new b");
        const auto age = [&](const QString &name, int seconds) {
            QFile file(at(name));
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::fromSecsSinceEpoch(1'000'000 + seconds),
                                     QFileDevice::FileModificationTime));
        };
        age(u"to/a.txt"_s, 0);
        age(u"from/a.txt"_s, 100);
        age(u"from/b.txt"_s, 0);
        age(u"to/b.txt"_s, 100);
        openTwo();
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5);
        auto *copy = dialog<CopyDialog>();
        QVERIFY(copy);
        const auto buttons = copy->findChildren<Button *>();
        const auto newer = std::find_if(buttons.cbegin(), buttons.cend(), [](const Button *one) {
            return one->text() == u"Replace Older"_s;
        });
        QVERIFY(newer != buttons.cend());
        QTRY_VERIFY((*newer)->isVisible());
        QTest::mouseClick(*newer, Qt::LeftButton);
        QVERIFY(!(*newer)->isVisible());
        key(Qt::Key_F5);
        QTRY_VERIFY(!dialog<CopyDialog>());
        QTRY_COMPARE(read(u"to/a.txt"_s), "new a");
        QTRY_VERIFY(quiet());
        QCOMPARE(read(u"to/b.txt"_s), "new b");
        QVERIFY(!dialog<ConflictsDialog>());
    }

    void inOnePaneThePlanIsAlwaysShown() {
        fill(u"from/a.txt"_s, "a");
        m_store->settings.askBeforeCopy = false;
        openTwo();
        m_window->setOnePane(true);
        put(u"a.txt"_s);
        key(Qt::Key_F5);
        QVERIFY(dialog<CopyDialog>());
        key(Qt::Key_Escape);
    }

    void aCopyCanBePausedAndStopped() {
        fill(u"from/large.bin"_s, QByteArray(256 << 20, 'x'));
        openTwo();
        Operations &operations = m_window->operations();
        QString problem;
        const auto plan = operations.plan(Operations::Transfer::Copy,
                                          {QFile::encodeName(at(u"from/large.bin"_s))},
                                          QFile::encodeName(at(u"to"_s)), {}, {}, &problem);
        QVERIFY2(plan != 0, qPrintable(problem));
        const Operations::JobId id = operations.start(plan);
        operations.pause(id);
        QTRY_VERIFY(operations.job(id) &&
                    operations.job(id)->state == Operations::JobState::Paused);
        QVERIFY(m_window->findChild<JobBar *>()->isVisible());
        // The window does not close over a running job without asking.
        m_window->close();
        QVERIFY(m_window->isVisible());
        QVERIFY(dialog<Dialog>());
        key(Qt::Key_Escape);
        operations.cancel(id);
        QTRY_VERIFY(operations.job(id)->isOver());
        QTRY_VERIFY(!exists(u"to/large.bin"_s));
        QCOMPARE(
            QDir(at(u"to"_s)).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
            QStringList());
        QVERIFY(exists(u"from/large.bin"_s));
    }
};

QTEST_MAIN(OperationsTest)
#include "operations_test.moc"
