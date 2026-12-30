#include "notice.h"
#include "shrink_dialog.h"
#include "window_fixture.h"

#include <QBuffer>
#include <QImage>
#include <QPainter>

/// PDF files that get smaller.
class ShrinkTest : public WindowFixture {
    Q_OBJECT

    /// One page with a photograph that has far too many dots, or without one.
    void book(const QString &name, bool hasPicture = true) const {
        QImage picture(900, 600, QImage::Format_RGB888);
        for (int y = 0; y < picture.height(); ++y)
            for (int x = 0; x < picture.width(); ++x)
                picture.setPixel(x, y, qRgb(x / 5 + x * y % 23, y / 4, 90 + (x + y) % 17));
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(picture.save(&buffer, "jpg", 95));
        const auto stream = [](const QByteArray &details, const QByteArray &contents) {
            return "<<" + details + "/Length " + QByteArray::number(contents.size()) +
                   ">>stream\n" + contents + "\nendstream";
        };
        const QList<QByteArray> objects{
            "<</Type/Catalog/Pages 2 0 R>>",
            "<</Type/Pages/Count 1/Kids[3 0 R]>>",
            QByteArray("<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]") +
                (hasPicture ? "/Contents 4 0 R/Resources<</XObject<</P 5 0 R>>>>>>" : ">>"),
            stream({}, "144 0 0 96 20 50 cm /P Do"),
            stream("/Type/XObject/Subtype/Image/Width 900/Height 600/ColorSpace/DeviceRGB"
                   "/BitsPerComponent 8/Filter/DCTDecode",
                   jpeg),
        };
        const qsizetype count = hasPicture ? 5 : 3;
        QByteArray file = "%PDF-1.4\n";
        QByteArray places = "xref\n0 " + QByteArray::number(count + 1) + "\n0000000000 65535 f \n";
        for (qsizetype i = 0; i < count; ++i) {
            places += QByteArray::number(file.size()).rightJustified(10, '0') + " 00000 n \n";
            file += QByteArray::number(i + 1) + " 0 obj\n" + objects.at(i) + "\nendobj\n";
        }
        const QByteArray start = QByteArray::number(file.size());
        fill(name, file + places + "trailer\n<</Root 1 0 R/Size " + QByteArray::number(count + 1) +
                       ">>\nstartxref\n" + start + "\n%%EOF\n");
    }
    QString summary() const { return dialog<ShrinkDialog>()->summary()->text(); }
    void choose(int level) const {
        Choice *choice = dialog<ShrinkDialog>()->level();
        choice->setCurrent(level);
        emit choice->chosen(level);
    }

private slots:
    void init() { begin(); }
    void cleanup() { end(); }

    void theSizeIsKnownBefore() {
        book(u"a.pdf"_s);
        const qsizetype before = read(u"a.pdf"_s).size();
        open();
        put(u"a.pdf"_s);
        run("file.pdfShrink");
        QTRY_VERIFY(dialog<ShrinkDialog>());
        QTRY_VERIFY(summary().contains(u"% less"_s));
        QVERIFY(summary().contains(u"One picture"_s));
#ifdef NC_PDF
        QVERIFY(dialog<ShrinkDialog>()->view()->hasPictures());
#endif
        const QString medium = summary();
        choose(0);
        QTRY_VERIFY(summary().contains(u"% less"_s) && summary() != medium);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_window->notice()->text(), u"“a small.pdf” is ready"_s);
        const QByteArray after = read(u"a small.pdf"_s);
        QVERIFY(after.startsWith("%PDF-"));
        QVERIFY(after.size() * 3 < before);
        QCOMPARE(read(u"a.pdf"_s).size(), before);
        // The answer is the first one the next time.
        QTRY_VERIFY(!dialog<ShrinkDialog>());
        put(u"a.pdf"_s);
        run("file.pdfShrink");
        QTRY_VERIFY(dialog<ShrinkDialog>());
        QCOMPARE(dialog<ShrinkDialog>()->level()->current(), 0);
    }

    void aSmallFileIsLeftAlone() {
        // It ends up longer, because the new one has a list of its own.
        fill(u"a.pdf"_s, "%PDF-1.4\n1 0 obj<</Pages 2 0 R>>endobj\n"
                         "2 0 obj<</Type/Pages/Count 1/Kids[3 0 R]>>endobj\n"
                         "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 9 9]>>endobj\n"
                         "trailer<</Root 1 0 R>>");
        open();
        put(u"a.pdf"_s);
        run("file.pdfShrink");
        QTRY_VERIFY(dialog<ShrinkDialog>());
        QTRY_VERIFY(summary().contains(u"cannot get smaller"_s));
        key(Qt::Key_Return);
        QVERIFY(dialog<ShrinkDialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ShrinkDialog>());
        QCOMPARE(names(), QStringList({u"a.pdf"_s}));
    }

    void manyFilesAtOnce() {
        for (const QString &name : {u"a.pdf"_s, u"b.pdf"_s, u"c.pdf"_s})
            book(name);
        open();
        run("mark.all");
        run("file.pdfShrink");
        QTRY_VERIFY(dialog<ShrinkDialog>());
        QVERIFY(!dialog<ShrinkDialog>()->name());
        QTRY_VERIFY(summary().contains(u"“a.pdf” becomes"_s));
        // Also before all of it was tried.
        choose(2);
        key(Qt::Key_Return);
        QTRY_COMPARE(m_window->notice()->text(), u"3 files are ready"_s);
        for (const QString &name : {u"a small.pdf"_s, u"b small.pdf"_s, u"c small.pdf"_s})
            QVERIFY(read(name).size() * 2 < read(u"a.pdf"_s).size());
        QCOMPARE(read(u"a small.pdf"_s).size(), read(u"c small.pdf"_s).size());
    }

    void closingStopsTheWork() {
        book(u"a.pdf"_s);
        open();
        put(u"a.pdf"_s);
        run("file.pdfShrink");
        QTRY_VERIFY(dialog<ShrinkDialog>());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog<ShrinkDialog>());
        QThreadPool::globalInstance()->waitForDone();
        QTest::qWait(20);
        QCOMPARE(names(), QStringList({u"a.pdf"_s}));
    }
};

QTEST_MAIN(ShrinkTest)
#include "shrink_test.moc"
