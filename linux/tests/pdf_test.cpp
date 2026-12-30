#include "archive_dialogs.h"
#include "notice.h"
#include "pdf_dialog.h"
#include "window_fixture.h"

#ifdef NC_PDF
#include <QPdfDocument>
#endif

namespace {
/// Two pages, 100 and 300 wide. The password is "open".
constexpr const char *lockedFile =
    "JVBERi0xLjQKJbutwN4KMSAwIG9iago8PC9UeXBlL1BhZ2VzL0NvdW50IDIvS2lkc1syIDAgUiAzIDAgUl0+Pgpl"
    "bmRvYmoKMiAwIG9iago8PC9UeXBlL1BhZ2UvUGFyZW50IDEgMCBSL01lZGlhQm94WzAgMCAxMDAgMjAwXT4+CmVu"
    "ZG9iagozIDAgb2JqCjw8L1R5cGUvUGFnZS9QYXJlbnQgMSAwIFIvTWVkaWFCb3hbMCAwIDMwMCAyMDBdPj4KZW5k"
    "b2JqCjQgMCBvYmoKPDwvVHlwZS9DYXRhbG9nL1BhZ2VzIDEgMCBSPj4KZW5kb2JqCjUgMCBvYmoKPDwvRmlsdGVy"
    "L1N0YW5kYXJkL1YgMi9SIDMvTGVuZ3RoIDEyOC9PKPP5+r5KqoAFR/qpUQxmWR8i0fii/UmU2xx0mRj9hTM/KS9V"
    "KJR0Dr8KTiSm59B3ogVFcXG/zqDDAAOPXFwklwyQZqiSjikvUCAtMzkwMD4+CmVuZG9iago2IDAgb2JqCjw8L1Jv"
    "b3QgNCAwIFIvSURbKDAxMjM0NTY3ODlhYmNkZWYpKDAxMjM0NTY3ODlhYmNkZWYpXS9FbmNyeXB0IDUgMCBSL1R5"
    "cGUvWFJlZi9TaXplIDcvV1sxIDQgMl0vSW5kZXhbMSA2XS9MZW5ndGggNDI+PnN0cmVhbQoBAAAADwAAAQAAAEgA"
    "AAEAAACJAAABAAAAygAAAQAAAPcAAAEAAAF/AAAKZW5kc3RyZWFtIAplbmRvYmoKCnN0YXJ0eHJlZgozODMKJSVF"
    "T0Y=";
} // namespace

/// Pages of PDF files that become new files.
class PdfTest : public WindowFixture {
    Q_OBJECT

    /// Empty pages of these widths, all 200 high.
    void book(const QString &name, const QList<int> &widths) const {
        QByteArray kids;
        QList<QByteArray> objects{"<</Type/Catalog/Pages 2 0 R>>", {}};
        for (const int width : widths) {
            kids += QByteArray::number(objects.size() + 1) + " 0 R ";
            objects << "<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + QByteArray::number(width) +
                           " 200]>>";
        }
        objects[1] =
            "<</Type/Pages/Count " + QByteArray::number(widths.size()) + "/Kids[" + kids + "]>>";
        QByteArray file = "%PDF-1.4\n";
        const QByteArray count = QByteArray::number(objects.size() + 1);
        QByteArray places = "xref\n0 " + count + "\n0000000000 65535 f \n";
        for (qsizetype i = 0; i < objects.size(); ++i) {
            places += QByteArray::number(file.size()).rightJustified(10, '0') + " 00000 n \n";
            file += QByteArray::number(i + 1) + " 0 obj\n" + objects.at(i) + "\nendobj\n";
        }
        const QByteArray start = QByteArray::number(file.size());
        fill(name, file + places + "trailer\n<</Root 1 0 R/Size " + count + ">>\nstartxref\n" +
                       start + "\n%%EOF\n");
    }
    /// How wide the pages of a file are; a page that lies on its side is 200 wide.
    QList<int> widthsOf([[maybe_unused]] const QString &name) const {
        QList<int> widths;
#ifdef NC_PDF
        QPdfDocument document;
        document.load(at(name));
        for (int page = 0; page < document.pageCount(); ++page)
            widths << qRound(document.pagePointSize(page).width());
#endif
        return widths;
    }
    static void compare(const QList<int> &found, const QList<int> &wanted) {
#ifdef NC_PDF
        QCOMPARE(found, wanted);
#else
        Q_UNUSED(found)
        Q_UNUSED(wanted)
#endif
    }
    void openPages(const QStringList &files) {
        open();
        put(files.constFirst());
        if (files.size() > 1)
            for (const QString &file : files) {
                put(file);
                key(Qt::Key_Insert);
            }
        run("file.pdfPages");
    }
    PagesView *view() const { return dialog<PdfDialog>()->view(); }
    QList<int> numbers() const {
        QList<int> all;
        for (const PagesView::Page &page : view()->pages())
            all << page.number + 1;
        return all;
    }
    void choose(PdfDialog::Parts parts) const {
        Choice *choice = dialog<PdfDialog>()->parts();
        choice->setCurrent(static_cast<int>(parts));
        emit choice->chosen(static_cast<int>(parts));
    }
    QString summary() const { return dialog<PdfDialog>()->summary()->text(); }

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void pagesAreWrittenAsAText() {
        const auto read = [](const char *text, int count = 12) {
            const auto pages = pagesOfText(QString::fromUtf8(text), count);
            return pages ? textOfPages(*pages) : u"nothing"_s;
        };
        QCOMPARE(read("1-3, 7"), u"1-3, 7"_s);
        QCOMPARE(read("1,2,3"), u"1-3"_s);
        QCOMPARE(read(" 2 4;6 – 8 "), u"2, 4, 6-8"_s);
        QCOMPARE(read("10-"), u"10-12"_s);
        QCOMPARE(read("-2"), u"1-2"_s);
        QCOMPARE(read("5-3"), u"5-3"_s);
        QCOMPARE(read("2, 1"), u"2, 1"_s);
        QCOMPARE(read("3, 1-4"), u"3, 1-2, 4"_s);
        QCOMPARE(read(""), u""_s);
        for (const char *wrong : {"0", "13", "1-13", "a", "-", "1--3", "1.5", "99999999999"})
            QCOMPARE(read(wrong), u"nothing"_s);
    }

    void pagesAreMovedTurnedAndLeftOut() {
        book(u"a.pdf"_s, {100, 110, 120, 130, 140});
        openPages({u"a.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        QCOMPARE(dialog<PdfDialog>()->numbers()->text(), u"1-5"_s);
        QVERIFY(summary().contains("All 5 pages"_L1));
        QTRY_VERIFY(summary().contains(u"“a (2).pdf”"_s));
        QVERIFY(view()->hasFocus());
        key(Qt::Key_Right);
        key(Qt::Key_Right, Qt::ShiftModifier);
        key(Qt::Key_R);
        QVERIFY(summary().contains("2 turned"_L1));
        key(Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(numbers(), (QList{1, 4, 2, 3, 5}));
        key(Qt::Key_Left, Qt::AltModifier);
        key(Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(numbers(), (QList{2, 3, 1, 4, 5}));
        key(Qt::Key_End);
        key(Qt::Key_Delete);
        QCOMPARE(dialog<PdfDialog>()->numbers()->text(), u"2-3, 1, 4"_s);
        key(Qt::Key_Delete);
        QCOMPARE(dialog<PdfDialog>()->numbers()->text(), u"2-3, 1, 4-5"_s);
        key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(summary().contains("4 of 5 pages"_L1));
        dialog<PdfDialog>()->name()->setText(u"new"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(exists(u"new.pdf"_s));
        compare(widthsOf(u"new.pdf"_s), {200, 200, 100, 130});
        compare(widthsOf(u"a.pdf"_s), {100, 110, 120, 130, 140});
    }

    void theTextAndThePicturesAreTheSame() {
        book(u"a.pdf"_s, {100, 110, 120, 130, 140});
        openPages({u"a.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        TextField *field = dialog<PdfDialog>()->numbers();
        field->setFocus();
        field->selectAll();
        type(u"2-3,5"_s);
        QCOMPARE(numbers(), (QList{1, 2, 3, 4, 5}));
        QCOMPARE(view()->numbersIn(), (QList{1, 2, 4}));
        field->selectAll();
        type(u"5,2-3"_s);
        QCOMPARE(numbers(), (QList{5, 2, 3, 1, 4}));
        type(u",9"_s);
        QVERIFY(summary().contains("only the pages 1 to 5"_L1));
        key(Qt::Key_Return);
        QVERIFY(dialog<PdfDialog>());
        key(Qt::Key_Backspace);
        key(Qt::Key_Backspace);
        QCOMPARE(field->text(), u"5,2-3"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(exists(u"a (2).pdf"_s));
        compare(widthsOf(u"a (2).pdf"_s), {140, 110, 120});
    }

    void aPageIsMovedWithTheMouse() {
        book(u"a.pdf"_s, {100, 110, 120});
        openPages({u"a.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        QWidget *area = view()->viewport();
        const QPoint from = view()->rectOf(0).center();
        const QPoint to = view()->rectOf(2).center() + QPoint(20, 0);
        QTest::mousePress(area, Qt::LeftButton, {}, from);
        QTest::mouseMove(area, (from + to) / 2);
        QTest::mouseMove(area, to);
        QTest::mouseRelease(area, Qt::LeftButton, {}, to);
        QCOMPARE(numbers(), (QList{2, 3, 1}));
        QTest::mouseClick(area, Qt::LeftButton, Qt::ControlModifier, view()->rectOf(0).center());
        key(Qt::Key_Space);
        QCOMPARE(view()->numbersIn(), (QList{2}));
    }

    void severalFilesBecomeOne() {
        book(u"a.pdf"_s, {100, 110});
        book(u"b.pdf"_s, {120});
        fill(u"c.txt"_s, "no pages");
        open();
        put(u"c.txt"_s);
        QVERIFY(!m_window->commands().find(u"file.pdfPages"_s)->isPossible());
        end();
        begin();
        book(u"a.pdf"_s, {100, 110});
        book(u"b.pdf"_s, {120});
        openPages({u"a.pdf"_s, u"b.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        QCOMPARE(dialog<PdfDialog>()->numbers()->text(), u"1-3"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_window->notice()->text(), u"“Merged.pdf” is ready"_s);
        compare(widthsOf(u"Merged.pdf"_s), {100, 110, 120});
        QTRY_COMPARE(current(), u"Merged.pdf"_s);
        QTest::mouseClick(
            m_window->notice(), Qt::LeftButton, {},
            QPoint(m_window->notice()->width() - 30, m_window->notice()->height() / 2));
        QTRY_VERIFY(!exists(u"Merged.pdf"_s));
        QVERIFY(exists(u"a.pdf"_s) && exists(u"b.pdf"_s));
    }

    void oneFileBecomesSeveral() {
        QList<int> widths;
        for (int i = 0; i < 11; ++i)
            widths << 100 + i;
        book(u"a.pdf"_s, widths);
        openPages({u"a.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        choose(PdfDialog::Parts::Some);
        dialog<PdfDialog>()->each()->setFocus();
        dialog<PdfDialog>()->each()->selectAll();
        type(u"4"_s);
        QVERIFY(summary().contains(u"3 new files, from “a 1.pdf” to “a 3.pdf”"_s));
        choose(PdfDialog::Parts::Each);
        QVERIFY(summary().contains(u"11 new files, from “a 01.pdf” to “a 11.pdf”"_s));
        choose(PdfDialog::Parts::Some);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_window->notice()->text(), u"3 files are ready"_s);
        compare(widthsOf(u"a 1.pdf"_s), {100, 101, 102, 103});
        compare(widthsOf(u"a 3.pdf"_s), {108, 109, 110});
    }

    void aLockedFileAsksForItsPassword() {
        fill(u"locked.pdf"_s, QByteArray::fromBase64(lockedFile));
        openPages({u"locked.pdf"_s});
        QTRY_VERIFY(dialog<Dialog>());
        auto *field = dialog<Dialog>()->findChild<PasswordField *>();
        QVERIFY(field);
        type(u"wrong"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(
            std::ranges::any_of(dialog<Dialog>()->findChildren<Label *>(), [](const Label *one) {
                return one->text() == "The password is wrong."_L1;
            }));
        type(u"open"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(dialog<PdfDialog>());
        QVERIFY(summary().contains("no password"_L1));
        key(Qt::Key_Return);
        QTRY_VERIFY(exists(u"locked (2).pdf"_s));
        compare(widthsOf(u"locked (2).pdf"_s), {100, 300});
        // Who does not know it can leave.
        QTRY_VERIFY(!dialog<Dialog>());
        put(u"locked.pdf"_s);
        run("file.pdfPages");
        QTRY_VERIFY(dialog<Dialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());
        QTRY_VERIFY(!m_window->findChild<PdfOpening *>());
    }

    void damagedFilesAreNamed() {
        book(u"a.pdf"_s, {100});
        fill(u"b.pdf"_s, "no pages at all");
        openPages({u"a.pdf"_s, u"b.pdf"_s});
        QTRY_VERIFY(dialog<PdfDialog>());
        const auto says = [this](const QString &text) {
            return std::ranges::any_of(
                dialog<Dialog>()->findChildren<QLabel *>(),
                [&](const QLabel *one) { return one->text().contains(text); });
        };
        QVERIFY(says(u"b.pdf: The file is damaged"_s));
        QVERIFY(summary().contains("One page"_L1));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<Dialog>());
        run("mark.none");
        put(u"b.pdf"_s);
        run("file.pdfPages");
        QTRY_VERIFY(dialog<Dialog>());
        QVERIFY(!dialog<PdfDialog>());
        QVERIFY(says(u"b.pdf: The file is damaged"_s));
    }

    void picturesOfPagesCome() {
#ifdef NC_PDF
        book(u"a.pdf"_s, {100, 110});
        const PdfFile::Opened opened = PdfFile::open(QFile::encodeName(at(u"a.pdf"_s)));
        QVERIFY(opened.file);
        PagePainter painter({opened.file});
        QList<QSize> sizes;
        connect(&painter, &PagePainter::painted, this,
                [&](const PagePainter::Wish &, const QImage &picture) { sizes << picture.size(); });
        painter.setWishes({{0, 1, 200}, {0, 0, 100}});
        QTRY_COMPARE(sizes, (QList{QSize(110, 200), QSize(50, 100)}));
#endif
    }
};

QTEST_MAIN(PdfTest)
#include "pdf_test.moc"
