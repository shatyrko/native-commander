#include "dialog.h"
#include "file_panel.h"
#include "markdown_styler.h"
#include "quick_view.h"
#include "text_editor.h"
#include "window_fixture.h"

#include <QPlainTextEdit>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>

#include <unistd.h>

/// Texts that are changed in the place where they are shown.
class EditorTest : public WindowFixture {
    Q_OBJECT

    QuickView *quick() const { return m_window->findChild<QuickView *>(); }
    FilePanel *panel() const { return quick() ? quick()->panel() : m_window->preview(); }
    TextEditor *editor() const { return panel()->view()->editor(); }
    bool isEditing() const { return panel()->isEditing(); }

    /// Opens Quick View on this file and begins to write.
    void edit(const QString &name) {
        list()->setCursorPath(QFile::encodeName(name));
        QCOMPARE(current(), name);
        key(Qt::Key_Space);
        QVERIFY(quick());
        QTRY_VERIFY(quick()->shown());
        key(Qt::Key_E);
        QTRY_VERIFY(isEditing());
        // Quick View has to have grown to its size before.
        QTRY_VERIFY(editor()->isVisible());
        QTRY_VERIFY(editor()->isAncestorOf(m_window->focusWidget()));
    }
    Dialog *dialog() const {
        for (auto *dialog : m_window->findChildren<Dialog *>())
            if (dialog->isVisible())
                return dialog;
        return nullptr;
    }
    /// Presses the button of the dialog that is open.
    void answer(const QString &text) {
        QTRY_VERIFY(dialog());
        for (auto *button : dialog()->findChildren<Button *>())
            if (button->isVisible() && button->text() == text) {
                QTest::mouseClick(button, Qt::LeftButton);
                return;
            }
        QFAIL(qPrintable(u"There is no button "_s + text));
    }
    void put(const QByteArray &text) const { fill(u"notes.txt"_s, text); }

private slots:
    void init() {
        begin();
        fill(u"notes.txt"_s, "one\r\ntwo\r\n");
        fill(u"page.md"_s, "# Title\n\nSome **bold** words.\n\n- first\n- second\n");
        fill(u"code.py"_s, "def one():\n  return 1\n");
        fill(u"zebra.txt"_s, "stripes\n");
        open();
    }
    void cleanup() { end(); }

    void aTextIsChangedInQuickView() {
        edit(u"notes.txt"_s);
        QVERIFY(!panel()->isUnsaved());
        type(u"zero "_s);
        QVERIFY(panel()->isUnsaved());
        QCOMPARE(read(u"notes.txt"_s), "one\r\ntwo\r\n");
        // Neither the letters nor the arrows mean what they mean for reading.
        key(Qt::Key_Right);
        type(u"of"_s);
        QCOMPARE(editor()->text(), u"zero oofne\ntwo\n"_s);
        key(Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!panel()->isUnsaved());
        // The ends of the lines are still those of Windows.
        QCOMPARE(read(u"notes.txt"_s), "zero oofne\r\ntwo\r\n");
        key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(panel()->isUnsaved());
        key(Qt::Key_Y, Qt::ControlModifier);
        QVERIFY(!panel()->isUnsaved());

        // First back to reading, then to the files.
        key(Qt::Key_Escape);
        QVERIFY(!isEditing());
        QTRY_COMPARE(quick()->shown()->text, u"zero oofne\ntwo\n"_s);
        QVERIFY(quick()->hasFocus());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!quick());
        QVERIFY(list()->hasFocus());
        QCOMPARE(current(), u"notes.txt"_s);
    }

    void nothingIsLostWithoutAQuestion() {
        edit(u"notes.txt"_s);
        type(u"A"_s);
        key(Qt::Key_Escape);
        QVERIFY(dialog());
        key(Qt::Key_Escape);
        QVERIFY(!dialog());
        QVERIFY(isEditing());
        QVERIFY(editor()->isAncestorOf(m_window->focusWidget()));
        type(u"B"_s);
        // The whole view, too, only goes when that is decided.
        quick()->done();
        answer(u"Save"_s);
        QTRY_VERIFY(!quick());
        QCOMPARE(read(u"notes.txt"_s), "ABone\r\ntwo\r\n");

        edit(u"notes.txt"_s);
        type(u"C"_s);
        key(Qt::Key_Escape);
        answer(u"Discard"_s);
        QVERIFY(!isEditing());
        QTRY_COMPARE(quick()->shown()->text, u"ABone\ntwo\n"_s);
        QCOMPARE(read(u"notes.txt"_s), "ABone\r\ntwo\r\n");
    }

    void theProgramAsksBeforeItEnds() {
        edit(u"notes.txt"_s);
        type(u"A"_s);
        QVERIFY(!m_window->close());
        answer(u"Cancel"_s);
        QVERIFY(m_window->isVisible());
        QVERIFY(isEditing());
        QVERIFY(!m_window->close());
        answer(u"Save"_s);
        QTRY_VERIFY(!m_window->isVisible());
        QCOMPARE(read(u"notes.txt"_s), "Aone\r\ntwo\r\n");
    }

    void thePreviewKeepsWhatIsNotSaved() {
        run("view.preview");
        list()->setCursorPath("notes.txt");
        run("file.editHere");
        QVERIFY(!quick());
        QTRY_VERIFY(isEditing());
        QVERIFY(editor()->isAncestorOf(m_window->focusWidget()));
        type(u"A"_s);
        // Delete is for the text here, and not for the file.
        key(Qt::Key_Delete);
        key(Qt::Key_F8);
        QVERIFY(!dialog());
        QCOMPARE(editor()->text(), u"Ane\ntwo\n"_s);

        list()->setFocus();
        list()->setCursorPath("zebra.txt");
        QTest::qWait(150);
        QVERIFY(isEditing());
        QCOMPARE(editor()->path(), QFile::encodeName(at(u"notes.txt"_s)));
        editor()->takeKeys();
        key(Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(read(u"notes.txt"_s), "Ane\r\ntwo\r\n");
        QTRY_VERIFY(!panel()->isUnsaved());
        // Once it is saved, the preview goes with the cursor again.
        key(Qt::Key_Escape);
        QVERIFY(list()->hasFocus());
        QTRY_COMPARE(panel()->view()->shown()->text, u"stripes\n"_s);

        run("file.editHere");
        QTRY_VERIFY(isEditing());
        type(u"B"_s);
        run("view.preview");
        answer(u"Discard"_s);
        QTRY_VERIFY(!m_window->isPreviewShown());
        QCOMPARE(read(u"zebra.txt"_s), "stripes\n");
    }

    void somebodyElseChangesTheFile() {
        edit(u"notes.txt"_s);
        // As long as nothing is written here, the text follows the file.
        put("other\n");
        editor()->lookAgain();
        QTRY_COMPARE(editor()->text(), u"other\n"_s);
        QVERIFY(!panel()->isUnsaved());
        type(u"my "_s);
        put("theirs, and longer\n");
        editor()->lookAgain();
        key(Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(dialog());
        QCOMPARE(read(u"notes.txt"_s), "theirs, and longer\n");
        // Enter does not decide about that.
        key(Qt::Key_Return);
        QVERIFY(!dialog());
        QCOMPARE(read(u"notes.txt"_s), "theirs, and longer\n");
        QVERIFY(panel()->isUnsaved());
        key(Qt::Key_S, Qt::ControlModifier);
        answer(u"Save Mine"_s);
        QTRY_COMPARE(read(u"notes.txt"_s), "my other\n");
        QTRY_VERIFY(!panel()->isUnsaved());

        type(u"X"_s);
        put("the third text\n");
        key(Qt::Key_S, Qt::ControlModifier);
        answer(u"Read the Other One"_s);
        QTRY_COMPARE(editor()->text(), u"the third text\n"_s);
        QVERIFY(!panel()->isUnsaved());

        type(u"X"_s);
        QVERIFY(QFile::remove(at(u"notes.txt"_s)));
        key(Qt::Key_S, Qt::ControlModifier);
        answer(u"Save"_s);
        QTRY_VERIFY(exists(u"notes.txt"_s));
        QTRY_COMPARE(read(u"notes.txt"_s).count('X'), 1);
    }

    void aProblemKeepsTheText() {
        if (::geteuid() == 0)
            QSKIP("Nothing is forbidden for root");
        edit(u"notes.txt"_s);
        type(u"A"_s);
        QVERIFY(QFile::setPermissions(at(u"notes.txt"_s), QFile::ReadOwner));
        QVERIFY(QFile::setPermissions(m_files->path(), QFile::ReadOwner | QFile::ExeOwner));
        key(Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(dialog());
        QVERIFY(QFile::setPermissions(m_files->path(),
                                      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        answer(u"OK"_s);
        QVERIFY(panel()->isUnsaved());
        QCOMPARE(read(u"notes.txt"_s), "one\r\ntwo\r\n");
        QCOMPARE(editor()->text(), u"Aone\ntwo\n"_s);
    }

    void aPageShowsItsSignsOnlyWhereTheCursorIs() {
        edit(u"page.md"_s);
        QVERIFY(editor()->isPage());
        auto *page = editor()->findChild<QTextEdit *>();
        QVERIFY(page && page->isVisible());
        const auto sizeAt = [page](int line, int position) {
            const QTextBlock block = page->document()->findBlockByNumber(line);
            for (const QTextLayout::FormatRange &range : block.layout()->formats())
                if (position >= range.start && position < range.start + range.length)
                    return range.format.intProperty(QTextFormat::FontPixelSize);
            return 0;
        };
        // The cursor is in the title.
        QVERIFY(sizeAt(0, 0) > 20);
        QCOMPARE(sizeAt(2, 5), 1);
        QVERIFY(sizeAt(2, 8) != 1);
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        QCOMPARE(page->textCursor().blockNumber(), 2);
        QCOMPARE(sizeAt(0, 0), 1);
        QVERIFY(sizeAt(0, 3) > 20);
        QVERIFY(sizeAt(2, 5) != 1);
        QVERIFY(!panel()->isUnsaved());

        // As it is written, nothing is hidden, and the steps are still known.
        type(u"X"_s);
        editor()->setSourceShown(true);
        QVERIFY(sizeAt(0, 0) != 1);
        key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(!panel()->isUnsaved());
        editor()->setSourceShown(false);
        QCOMPARE(sizeAt(0, 0), 1);
        QCOMPARE(editor()->text(), QString::fromUtf8(read(u"page.md"_s)));
    }

    void listsAndBoldWords() {
        edit(u"page.md"_s);
        auto *page = editor()->findChild<QTextEdit *>();
        const auto line = [page](int number) {
            return page->document()->findBlockByNumber(number).text();
        };
        const auto goTo = [page](int number, int position) {
            page->setTextCursor(QTextCursor(page->document()->findBlockByNumber(number)));
            QTextCursor cursor = page->textCursor();
            cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, position);
            page->setTextCursor(cursor);
        };
        goTo(5, 8);
        key(Qt::Key_Return);
        type(u"third"_s);
        QCOMPARE(line(6), u"- third"_s);
        // Twice Enter ends the list.
        key(Qt::Key_Return);
        QCOMPARE(line(7), u"- "_s);
        key(Qt::Key_Return);
        QCOMPARE(line(7), QString());
        type(u"9. nine"_s);
        key(Qt::Key_Return);
        QCOMPARE(line(8), u"10. "_s);
        type(u"ten"_s);

        goTo(8, 5);
        key(Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(line(8), u"10. **ten**"_s);
        key(Qt::Key_I, Qt::ControlModifier);
        QCOMPARE(line(8), u"10. ***ten***"_s);
        key(Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(line(8), u"10. *ten*"_s);
        key(Qt::Key_I, Qt::ControlModifier);
        QCOMPARE(line(8), u"10. ten"_s);
    }

    void programTextsKeepTheirSteps() {
        edit(u"code.py"_s);
        auto *code = editor()->findChild<QPlainTextEdit *>();
        QVERIFY(code && code->isVisible());
        const auto line = [code](int number) {
            return code->document()->findBlockByNumber(number).text();
        };
        key(Qt::Key_Down);
        key(Qt::Key_End);
        key(Qt::Key_Return);
        type(u"x"_s);
        QCOMPARE(line(2), u"  x"_s);
        key(Qt::Key_Home);
        key(Qt::Key_Tab);
        QCOMPARE(line(2).count(u' '), 4);
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_Tab);
        QCOMPARE(line(0), u"  def one():"_s);
        QCOMPARE(line(1), u"    return 1"_s);
        key(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(line(0), u"def one():"_s);
        QCOMPARE(line(1), u"  return 1"_s);
    }

    void onlyWholeTextsCanBeChanged_data() {
        QTest::addColumn<QByteArray>("contents");
        QTest::newRow("another alphabet") << QByteArray("Gr\xFC\xDF"
                                                        "e\n");
        QTest::newRow("no text") << QByteArray(100, '\0');
        QTest::newRow("an endless line") << QByteArray(30'000, 'x');
        QTest::newRow("too long") << QByteArray("line\n").repeated(500'000);
        QTest::newRow("a rare end of a paragraph") << QByteArray("one\xE2\x80\xA9two\n");
    }
    void onlyWholeTextsCanBeChanged() {
        QFETCH(const QByteArray, contents);
        put(contents);
        list()->setCursorPath("notes.txt");
        run("file.editHere");
        QTRY_VERIFY(dialog());
        QVERIFY(!isEditing());
        key(Qt::Key_Escape);
        QVERIFY(!dialog());
        QCOMPARE(read(u"notes.txt"_s), contents);
    }

    void markdownIsTakenApart_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("signs"); ///< # for a sign, a letter for a kind, . for the rest.
        const auto row = [](const char *text, const char *signs) {
            QTest::newRow(text) << QString::fromUtf8(text) << QString::fromUtf8(signs);
        };
        row("## Two", "###...");
        row("#tag", "....");
        row("a **b** c", "..##b##..");
        row("a * b * c", ".........");
        row("snake_case_name", "...............");
        row("_it_ __bo__", "#ii#.##bb##");
        row("***both***", "###mmmm###");
        row("`a*b*` *c*", "#cccc#.#i#");
        row("[a *b*](http://x_y_z)", "#ll#n################");
        row("\\*no\\*", "#...#.");
        row("~~old~~", "##sss##");
        row("- item", "LL....");
        row("1. item", "LLL....");
        row("> said", "QQpppp");
        row("---", "ppp");
    }
    void markdownIsTakenApart() {
        QFETCH(const QString, text);
        QFETCH(const QString, signs);
        const MarkdownLine line = markdownLine(text);
        QString found;
        for (const quint16 part : line.parts)
            found += part & PartSign                   ? u'#'
                     : part == (PartBold | PartItalic) ? u'm'
                     : part == (PartLink | PartItalic) ? u'n'
                     : part == (PartPale | PartBullet) ? u'Q'
                     : part & PartBold                 ? u'b'
                     : part & PartItalic               ? u'i'
                     : part & PartCode                 ? u'c'
                     : part & PartLink                 ? u'l'
                     : part & PartStruck               ? u's'
                     : part & PartBullet               ? u'L'
                     : part & PartPale                 ? u'p'
                                                       : u'.';
        QCOMPARE(found, signs);
    }
};

QTEST_MAIN(EditorTest)
#include "editor_test.moc"
