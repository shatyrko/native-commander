#include "conversion.h"
#include "documents.h"
#include "file_panel.h"
#include "notice.h"
#include "obsidian_dialog.h"
#include "sheet_view.h"
#include "window_fixture.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QUrl>

/// Documents of other programs that are read as texts.
class DocumentsTest : public WindowFixture {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_system;
    QByteArray m_path = qgetenv("PATH");
    QList<QUrl> m_opened;

    /// A program that says what the test wants.
    void program(const QString &name, const QByteArray &text) const {
        const QString path = m_system->filePath(u"bin/"_s + name);
        QDir(m_system->path()).mkpath(u"bin"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\n" + text + '\n');
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    /// Tesseract that knows these languages and reads "Hello" and them out of every picture.
    void tesseract(const QByteArray &languages) const {
        program(u"tesseract"_s,
                "case $1 in --list-langs) printf 'List of languages:\\n" + languages +
                    "\\n'; exit;; esac\n"
                    "printf 'level\\n5\\t1\\t1\\t1\\t1\\t1\\t10\\t10\\t300\\t40\\t90\\tHello\\n'\n"
                    "for one; do last=$before; before=$one; [ \"$last\" = -l ] && "
                    "printf \"5\\t1\\t1\\t1\\t1\\t2\\t330\\t10\\t300\\t40\\t90\\t$one\\n\"; done; "
                    "true");
    }
    FileView *view() const { return m_window->preview()->view(); }
    QTextBrowser *page() const { return view()->findChild<QTextBrowser *>(); }
    void show(const QString &name) {
        put(name);
        QTRY_COMPARE(view()->shown() ? view()->shown()->path : QByteArray(),
                     QFile::encodeName(at(name)));
    }
    QString notice() const {
        return m_window->notice()->isVisible() ? m_window->notice()->text() : QString();
    }
    void answer(const QString &text) const {
        for (auto *button : dialog<Dialog>()->findChildren<Button *>())
            if (button->isVisible() && button->text() == text) {
                QTest::mouseClick(button, Qt::LeftButton);
                return;
            }
        QFAIL(qPrintable(u"There is no button "_s + text));
    }

private slots:
    void init() {
        begin();
        m_system = std::make_unique<QTemporaryDir>();
        QDir(m_system->path()).mkpath(u"bin"_s);
        // The scripts need a few programs, but the real Tesseract must stay out of this.
        qputenv("PATH", QFile::encodeName(m_system->filePath(u"bin"_s)));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_system->path()));
        m_opened.clear();
        QDesktopServices::setUrlHandler(u"obsidian"_s, this, "opened");
        fill(u"page.html"_s, "<h1>Harbour</h1><p>Some <b>bold</b> words.</p>"
                             "<script>alert(1)</script>"
                             "<img src=\"data:image/gif;base64,"
                             "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7\">");
        fill(u"boats.csv"_s, "Boat,Length\nSeagull,12\n\"Wind, Wave\",9\n");
        fill(u"notes.txt"_s, "one\ntwo\n");
        fill(u"scan.png"_s, "no real picture");
        fill(u"broken.docx"_s, "PK no document");
    }
    void cleanup() {
        end();
        qputenv("PATH", m_path);
        QDesktopServices::unsetUrlHandler(u"obsidian"_s);
    }

    void aDocumentIsShownAsAPage() {
        open();
        run("view.preview");
        show(u"page.html"_s);
        QCOMPARE(view()->shown()->kind, Preview::Kind::Document);
        QTRY_VERIFY(page()->isVisible());
        QVERIFY(page()->toPlainText().startsWith(u"Harbour\nSome bold words."_s));
        QVERIFY(!page()->toPlainText().contains(u"alert"_s));
        QCOMPARE(view()->shown()->pictures.size(), 1);
        // A page of the web can also be seen as it is written, and changed.
        QVERIFY(view()->hasSource());
        QVERIFY(view()->canEdit());
        view()->setSourceShown(true);
        QVERIFY(!page()->isVisible());
        QVERIFY(view()->findChild<QPlainTextEdit *>()->toPlainText().startsWith(u"<h1>"_s));
        // That is for a page, and not for a text that has only one side.
        show(u"boats.csv"_s);
        QVERIFY(view()->findChild<QPlainTextEdit *>()->toPlainText().startsWith(u"Boat,"_s));
        view()->setSourceShown(false);
        // Tables look like in a spreadsheet, and their cells can be copied.
        auto *sheets = view()->findChild<SheetView *>();
        QVERIFY(sheets->isVisible());
        QCOMPARE(sheets->chosenText(), u"Boat\tLength\nSeagull\t12\nWind, Wave\t9"_s);
        QTest::mouseClick(sheets->viewport(), Qt::LeftButton, {}, {px(60), px(28 * 2 + 10)});
        QCOMPARE(sheets->chosenText(), u"Wind, Wave"_s);
        // A click on the number of a row takes all of it.
        QTest::mouseClick(sheets->viewport(), Qt::LeftButton, {}, {px(5), px(28 + 10)});
        QCOMPARE(sheets->chosenText(), u"Seagull\t12"_s);
        // What is no document is shown like any other file.
        show(u"broken.docx"_s);
        QCOMPARE(view()->shown()->kind, Preview::Kind::Text);
        QVERIFY(!view()->hasSource());
    }

    void sheetsAreFoundInTheText() {
        const QList<Sheet> sheets =
            sheetsIn(u"## First \\*one\\*\n\n| a | b\\|c |\n| --- | --- |\n| x<br>y |  |\n\n…\n\n"
                     "## Second\n\n| --- | 2 |\n| --- | --- |\n| --- | \\\\ |\n"_s);
        QCOMPARE(sheets.size(), 2);
        QCOMPARE(sheets.at(0).name, u"First *one*"_s);
        QCOMPARE(sheets.at(0).rows,
                 (QList<QStringList>{{u"a"_s, u"b|c"_s}, {u"x y"_s, QString()}}));
        QVERIFY(sheets.at(0).isCut);
        QCOMPARE(sheets.at(1).name, u"Second"_s);
        QCOMPARE(sheets.at(1).rows, (QList<QStringList>{{u"---"_s, u"2"_s}, {u"---"_s, u"\\"_s}}));
        QVERIFY(!sheets.at(1).isCut);
    }

    void aDocumentBecomesAMarkdownFile() {
        open();
        put(u"page.html"_s);
        run("file.toMarkdown");
        QTRY_VERIFY(exists(u"page.md"_s));
        QTRY_COMPARE(notice(), u"“page.md” is ready"_s);
        QCOMPARE(read(u"page.md"_s),
                 "# Harbour\n\nSome **bold** words.\n\n![](page%20files/image1.gif)\n");
        QVERIFY(exists(u"page files/image1.gif"_s));
        QTRY_COMPARE(current(), u"page.md"_s);
        // Nothing is ever replaced.
        put(u"page.html"_s);
        run("file.toMarkdown");
        QTRY_VERIFY(exists(u"page (2).md"_s));
        QTRY_COMPARE(notice(), u"“page (2).md” is ready"_s);
        // Texts, folders and programs are no documents.
        put(u"notes.txt"_s);
        QVERIFY(!m_window->commands().find(u"file.toMarkdown"_s)->possible());
        // It can be taken back, together with the pictures.
        QTest::mouseClick(m_window->notice(), Qt::LeftButton, {},
                          {m_window->notice()->width() - px(20), px(20)});
        QTRY_VERIFY(!exists(u"page (2).md"_s) && !exists(u"page (2) files"_s));
        QVERIFY(exists(u"page.md"_s));
    }

    void whatCannotBeReadIsTold() {
        open();
        for (const auto &name : {u"broken.docx"_s, u"boats.csv"_s})
            list()->listing()->mark(*list()->listing()->find(name.toUtf8()), true);
        QCOMPARE(marked(), 2);
        run("file.toMarkdown");
        QTRY_VERIFY(dialog<Dialog>());
        QStringList texts;
        for (const auto *label : dialog<Dialog>()->findChildren<QLabel *>())
            texts << label->text();
        QVERIFY(texts.contains(u"“broken.docx” could not be read"_s));
        QVERIFY(texts.contains(u"It is damaged, or it is something else than its name says."_s));
        // The other one is there all the same.
        QVERIFY(exists(u"boats.md"_s));
        QVERIFY(!exists(u"broken.md"_s));
    }

    void lettersInAPictureAreRecognized() {
        open();
        put(u"scan.png"_s);
        run("edit.copyContents");
        QTRY_VERIFY(dialog<Dialog>());
        QVERIFY(dialog<Dialog>()->findChildren<QLabel *>().constLast());
        answer(u"OK"_s);
        QTRY_VERIFY(!dialog<Dialog>());

        // With one language there is nothing to ask.
        tesseract("eng");
        run("edit.copyContents");
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), u"Hello eng\n"_s);
        QTRY_VERIFY(notice().startsWith(u"Copied a text of "_s));

        tesseract("deu\\neng\\nukr");
        run("file.toMarkdown");
        QTRY_VERIFY(dialog<LanguagesDialog>());
        const auto switches = dialog<LanguagesDialog>()->findChildren<Switch *>();
        QCOMPARE(switches.size(), 3);
        switches.at(0)->setOn(true);
        switches.at(1)->setOn(false);
        switches.at(2)->setOn(true);
        answer(u"Read the Text"_s);
        QTRY_VERIFY(exists(u"scan.md"_s));
        QTRY_COMPARE(read(u"scan.md"_s), "Hello deu+ukr\n");
        QCOMPARE(m_store->settings.recognizedLanguages, u"deu+ukr"_s);
        // Without an answer nothing happens.
        put(u"scan.png"_s);
        run("file.toMarkdown");
        QTRY_VERIFY(dialog<LanguagesDialog>());
        QVERIFY(dialog<LanguagesDialog>()->findChildren<Switch *>().at(2)->isOn());
        answer(u"Cancel"_s);
        QTRY_VERIFY(!m_window->findChild<Conversion *>());
        QVERIFY(!exists(u"scan (2).md"_s));
    }

    void readingCanBeStopped() {
        program(u"pdftohtml"_s, "exec /bin/sleep 30");
        fill(u"long.pdf"_s, "%PDF-1.4 x");
        open();
        put(u"long.pdf"_s);
        run("file.toMarkdown");
        QTRY_VERIFY(dialog<ReadingDialog>());
        // The window can be used while it goes on.
        answer(u"Go On in Background"_s);
        QTRY_VERIFY(!dialog<ReadingDialog>());
        QVERIFY(m_window->findChild<Conversion *>());
        delete m_window->findChild<Conversion *>();
        run("file.toMarkdown");
        QTRY_VERIFY(dialog<ReadingDialog>());
        answer(u"Stop"_s);
        QTRY_VERIFY(!m_window->findChild<Conversion *>());
        QVERIFY(!dialog<Dialog>());
        QVERIFY(!exists(u"long.md"_s));
    }

    void filesGoToObsidian() {
        // The command is there only for people who have Obsidian.
        open();
        QTest::qWait(50);
        put(u"notes.txt"_s);
        QVERIFY(!m_window->commands().find(u"file.toObsidian"_s)->possible());
        m_window.reset();

        QDir(m_system->path()).mkpath(u"Work"_s);
        QDir(m_system->path()).mkpath(u"My Notes"_s);
        QDir(m_system->path()).mkpath(u"obsidian"_s);
        QFile known(m_system->filePath(u"obsidian/obsidian.json"_s));
        QVERIFY(known.open(QIODevice::WriteOnly));
        known.write(QByteArray(R"({"vaults":{"a":{"path":"%1/Work","ts":1},)"
                               R"("b":{"path":"%1/My Notes","ts":2,"open":true}}})")
                        .replace("%1", QFile::encodeName(m_system->path())));
        known.close();
        open();
        QTRY_VERIFY(
            (put(u"notes.txt"_s), m_window->commands().find(u"file.toObsidian"_s)->possible()));
        for (const auto &name : {u"notes.txt"_s, u"page.html"_s, u"scan.png"_s})
            list()->listing()->mark(*list()->listing()->find(name.toUtf8()), true);
        run("file.toObsidian");
        QTRY_VERIFY(dialog<ObsidianDialog>());
        QStringList texts;
        for (const auto *label : dialog<ObsidianDialog>()->findChildren<QLabel *>())
            texts << label->text();
        QVERIFY(texts.contains(u"2 files become notes. 1 item is copied as it is."_s));
        dialog<ObsidianDialog>()->findChild<TextField *>()->setText(u"/In/../box "_s);
        answer(u"Send"_s);
        const QDir box(m_system->filePath(u"My Notes/In/box"_s));
        QTRY_COMPARE(box.entryList(QDir::Files, QDir::Name),
                     (QStringList{u"notes.md"_s, u"page.md"_s, u"scan.png"_s}));
        QTRY_COMPARE(m_opened.size(), 1);
        QCOMPARE(QUrl::fromPercentEncoding(m_opened.constFirst().toEncoded()),
                 u"obsidian://open?path="_s + box.filePath(u"notes.md"_s));
        QTRY_VERIFY(quiet());
        QCOMPARE(m_store->settings.vaultFolder, u"In/box"_s);
    }

public slots:
    void opened(const QUrl &address) { m_opened << address; }
};

QTEST_MAIN(DocumentsTest)
#include "documents_test.moc"
