#include "comparison_dialog.h"
#include "conflicts_dialog.h"
#include "notice.h"
#include "window_fixture.h"

using Difference = Comparison::Difference;
using Wish = Comparison::Wish;

/// Comparing the folders of two panes, and making them alike.
class ComparisonTest : public WindowFixture {
    Q_OBJECT

    /// Three differences and something that is the same: `from` has a newer file and a new folder,
    /// `to` has a file of its own.
    void prepareFolders() {
        fill(u"from/same.txt"_s, "same", 500);
        fill(u"to/same.txt"_s, "same", 500);
        fill(u"from/letter.txt"_s, "the new letter", 10);
        fill(u"to/letter.txt"_s, "old", 900);
        fill(u"from/trip/day/one.txt"_s, "one", 300);
        fill(u"to/only.txt"_s, "only here", 300);
        // Whole seconds are the same on every disk.
        for (const char *side : {"from/same.txt", "to/same.txt"}) {
            QFile file(at(QString::fromLatin1(side)));
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::fromSecsSinceEpoch(1'700'000'000),
                                     QFileDevice::FileModificationTime));
        }
    }

    ComparisonDialog *compare() {
        run("file.compare");
        auto *shown = dialog<ComparisonDialog>();
        if (!shown || !finished(shown))
            return nullptr;
        return shown;
    }
    static bool finished(const ComparisonDialog *shown) {
        return QTest::qWaitFor([&] { return !shown->comparison()->state().isRunning; });
    }
    /// "letter.txt >" with < > for the directions, x( and x) for what will be deleted.
    static QStringList lines(const ComparisonDialog *shown) {
        static const QStringList signs = {u""_s, u" >"_s, u" <"_s, u" x("_s, u" x)"_s};
        QStringList lines;
        for (const Comparison::Line &line : shown->comparison()->lines(0, 1000))
            lines << QString::fromUtf8(line.below) + signs.at(static_cast<int>(line.wish));
        return lines;
    }

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void whatIsNewGoesToTheOtherPane() {
        prepareFolders();
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        QCOMPARE(lines(shown), (QStringList{u"letter.txt >"_s, u"only.txt"_s, u"trip >"_s}));
        QCOMPARE(shown->start()->text(), u"Copy 2 Files"_s);
        const auto line = shown->comparison()->lines(1, 1).constFirst();
        QVERIFY(!line.left.isThere && !line.left.isFolder && !line.right.isFolder);
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<ComparisonDialog>());
        QTRY_VERIFY(quiet());
        QCOMPARE(read(u"to/letter.txt"_s), "the new letter");
        QCOMPARE(read(u"to/trip/day/one.txt"_s), "one");
        QCOMPARE(read(u"to/only.txt"_s), "only here");
        // It is one step back.
        run("edit.undo");
        QTRY_VERIFY(quiet() && !exists(u"to/trip"_s));
        QCOMPARE(read(u"to/letter.txt"_s), "old");
    }

    void theActivePaneIsWhereItComesFrom() {
        prepareFolders();
        openTwo();
        m_window->activate(1);
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        QCOMPARE(shown->course()->current(), 2);
        QCOMPARE(lines(shown), (QStringList{u"letter.txt"_s, u"only.txt <"_s, u"trip"_s}));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ComparisonDialog>());
        QVERIFY(m_window->pane(1)->list()->hasFocus());
    }

    void theKeysChangeWhatHappens() {
        prepareFolders();
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        key(Qt::Key_0);
        QCOMPARE(lines(shown).at(0), u"letter.txt"_s);
        key(Qt::Key_Left);
        QCOMPARE(lines(shown).at(0), u"letter.txt <"_s);
        key(Qt::Key_Down);
        // It is only at the right, so nothing can go there.
        key(Qt::Key_Right);
        QCOMPARE(lines(shown).at(1), u"only.txt"_s);
        key(Qt::Key_Delete);
        QCOMPARE(lines(shown).at(1), u"only.txt x)"_s);
        key(Qt::Key_Space);
        QCOMPARE(lines(shown).at(1), u"only.txt"_s);
        key(Qt::Key_Space);
        QCOMPARE(lines(shown).at(1), u"only.txt <"_s);
        // All at once; each gets what it can.
        key(Qt::Key_Home);
        key(Qt::Key_End, Qt::ShiftModifier);
        key(Qt::Key_Delete);
        QCOMPARE(lines(shown), (QStringList{u"letter.txt <"_s, u"only.txt x)"_s, u"trip x("_s}));
        QCOMPARE(shown->start()->text(), u"Copy 1 File, Delete 2"_s);
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_0);
        QCOMPARE(lines(shown), (QStringList{u"letter.txt"_s, u"only.txt"_s, u"trip"_s}));
        QVERIFY(!shown->start()->isEnabled());
        key(Qt::Key_Return);
        QVERIFY(dialog<ComparisonDialog>());
    }

    void theMouseChangesWhatHappens() {
        prepareFolders();
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        QWidget *area = shown->list()->viewport();
        const auto place = [&](int line) {
            const QRect where(0, line * px(32), area->width(), px(32));
            return ComparisonList::partsOf(where);
        };
        shown->without()->setFocus();
        QTest::mouseClick(area, Qt::LeftButton, {}, place(1).chip.center());
        QVERIFY(!shown->without()->hasFocus());
        QCOMPARE(lines(shown).at(1), u"only.txt <"_s);
        // Two lines that are chosen together change together.
        QTest::mouseClick(area, Qt::LeftButton, {}, place(0).name.center());
        QTest::mouseClick(area, Qt::LeftButton, Qt::ShiftModifier, place(2).name.center());
        QTest::mouseClick(area, Qt::LeftButton, {}, place(2).chip.center());
        const QString now = lines(shown).at(2);
        QCOMPARE(now, u"trip x("_s);
        QCOMPARE(lines(shown).at(0), u"letter.txt x("_s);

        DifferenceChips *chips = shown->chips();
        QCOMPARE(chips->rectOf(Difference::Kinds), QRect());
        QTest::mouseClick(chips, Qt::LeftButton, {}, chips->rectOf(Difference::Same).center());
        QCOMPARE(lines(shown).size(), 4);
        QTest::mouseClick(chips, Qt::LeftButton, {}, chips->rectOf(Difference::OnlyLeft).center());
        QCOMPARE(lines(shown).size(), 3);
        QVERIFY(!lines(shown).join(u' ').contains(u"trip"_s));
    }

    void aMirrorMakesTheOtherSideTheSame() {
        prepareFolders();
        fill(u"from/older.txt"_s, "a", 900);
        fill(u"to/older.txt"_s, "bb", 10);
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        QTest::mouseClick(shown->mirror(), Qt::LeftButton);
        QCOMPARE(lines(shown),
                 (QStringList{u"letter.txt >"_s, u"older.txt >"_s, u"only.txt x)"_s, u"trip >"_s}));
        QStringList texts;
        for (const Label *label : shown->findChildren<Label *>())
            if (label->isVisible())
                texts << label->text();
        QVERIFY(texts.contains(u"1 newer file will be replaced by an older one."_s));
        shown->course()->setCurrent(1);
        emit shown->course()->chosen(1);
        QVERIFY(!shown->mirror()->isEnabled());
        QCOMPARE(lines(shown),
                 (QStringList{u"letter.txt >"_s, u"older.txt <"_s, u"only.txt <"_s, u"trip >"_s}));
        shown->course()->setCurrent(0);
        emit shown->course()->chosen(0);
        shown->setFocus();
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<ComparisonDialog>());
        QTRY_VERIFY(quiet() && !exists(u"to/only.txt"_s));
        QCOMPARE(read(u"to/older.txt"_s), "a");
        QVERIFY(QFileInfo::exists(m_home->filePath(u"data/Trash/files/only.txt"_s)));

        shown = compare();
        QVERIFY(shown);
        QCOMPARE(lines(shown), QStringList());
        QCOMPARE(shown->comparison()->state().differences.at(0), 4U);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ComparisonDialog>());

        // One step for what was copied and one for what was deleted.
        for (int step = 0; step < 2; ++step) {
            run("edit.undo");
            QTRY_VERIFY(quiet());
        }
        QCOMPARE(read(u"to/only.txt"_s), "only here");
        QCOMPARE(read(u"to/older.txt"_s), "bb");
        QCOMPARE(read(u"to/letter.txt"_s), "old");
        QVERIFY(!exists(u"to/trip"_s));
    }

    void contentsAndNamesToLeaveOut() {
        prepareFolders();
        fill(u"from/twin"_s, "abc", 100);
        fill(u"to/twin"_s, "abd", 100);
        for (const char *side : {"from/twin", "to/twin"}) {
            QFile file(at(QString::fromLatin1(side)));
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::fromSecsSinceEpoch(1'700'000'000),
                                     QFileDevice::FileModificationTime));
        }
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        QVERIFY(!lines(shown).contains(u"twin"_s));
        QTest::mouseClick(shown->contents(), Qt::LeftButton);
        QVERIFY(finished(shown));
        QVERIFY(lines(shown).contains(u"twin"_s));
        shown->without()->setFocus();
        type(u"twin; tr*"_s);
        QTRY_COMPARE(lines(shown), (QStringList{u"letter.txt >"_s, u"only.txt"_s}));
    }

    void whatHasChangedMeanwhileIsAsked() {
        prepareFolders();
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        fill(u"to/letter.txt"_s, "somebody has just written this", 0);
        key(Qt::Key_Return);
        QTRY_VERIFY(dialog<ConflictsDialog>());
        QVERIFY(!exists(u"to/trip"_s));
        // Back: nothing has happened, and it can begin again.
        dialog<ConflictsDialog>()->done();
        QTRY_VERIFY(!dialog<ConflictsDialog>() && shown->start()->isEnabled());
        QVERIFY(!exists(u"to/trip"_s));
        shown->setFocus();
        key(Qt::Key_Return);
        QTRY_VERIFY(dialog<ConflictsDialog>());
        key(Qt::Key_S);
        key(Qt::Key_Return);
        QTRY_VERIFY(!dialog<ComparisonDialog>());
        QTRY_VERIFY(quiet() && exists(u"to/trip/day/one.txt"_s));
        QCOMPARE(read(u"to/letter.txt"_s), "somebody has just written this");
    }

    void aLineIsShownInItsPane() {
        prepareFolders();
        openTwo();
        ComparisonDialog *shown = compare();
        QVERIFY(shown);
        emit shown->list()->showWanted(Comparison::Hand::Left, "trip/day/one.txt");
        QTRY_COMPARE(names(m_window->pane(0)->list()), QStringList{u"one.txt"_s});
        QVERIFY(!dialog<ComparisonDialog>());
        QCOMPARE(m_window->active(), m_window->pane(0));
        QTRY_COMPARE(current(), u"one.txt"_s);
    }

    void someFoldersCannotBeCompared() {
        prepareFolders();
        openTwo();
        m_window->pane(1)->open(m_window->pane(0)->folder());
        ready();
        run("file.compare");
        QVERIFY(!dialog<ComparisonDialog>());
        QTRY_VERIFY(m_window->notice()->isVisible());
        // One inside of the other: the reason is where the lines would be.
        m_window->pane(1)->open(QFile::encodeName(m_files->path()));
        ready();
        run("file.compare");
        auto *shown = dialog<ComparisonDialog>();
        QVERIFY(shown);
        QTRY_VERIFY(!shown->comparison()->problem().isEmpty());
        QVERIFY(!shown->start()->isEnabled());
        shown->done();
        run("pane.remove");
        QCOMPARE(m_window->paneCount(), 1);
        QVERIFY(!m_window->commands().find(u"file.compare"_s)->isPossible());
    }
};

QTEST_MAIN(ComparisonTest)
#include "comparison_test.moc"
