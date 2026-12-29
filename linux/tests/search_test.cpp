#include "search_bar.h"
#include "window_fixture.h"

#include <QJsonArray>

/// Looking for files in a pane, and working with what was found.
class SearchTest : public WindowFixture {
    Q_OBJECT

private:
    Pane *pane() const { return m_window->active(); }

    void put(const QString &name, const QByteArray &text) const {
        QDir(m_files->path()).mkpath(QFileInfo(name).path());
        QFile file(at(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(text), text.size());
    }

    void search(const QString &command = u"go.search"_s) const {
        m_window->commands().run(command);
    }

    /// All that was found, with the way to it, as soon as the search is through.
    QStringList found() const {
        const Listing *listing = list()->listing();
        QStringList paths;
        for (size_t row = 0; listing && row < listing->count(); ++row)
            paths << readable(listing->path(listing->row(row)->id));
        return paths;
    }
    void expectFound(const QStringList &paths) const {
        QTRY_VERIFY2(pane()->showsFound() && !pane()->isReading() && found() == paths,
                     qPrintable(found().join(u", "_s)));
    }

private slots:
    void init() {
        begin();
        put(u"readme.md"_s, "# Harbour\nBoats and ships\n");
        put(u"src/main.rs"_s, "fn main() {\n    let boat = 1;\n    let boats = 2;\n}\n");
        put(u"src/ui/boat.png"_s, QByteArray("\0boat", 5));
        put(u"docs/boat.txt"_s, "at the pier\n");
        put(u".hidden/boat"_s, "x");
        open();
    }
    void cleanup() { end(); }

    void findsWhileTyping() {
        search();
        QVERIFY(pane()->isSearching());
        QVERIFY(pane()->searchBar()->hasKeys());
        QVERIFY2(!pane()->showsFound(), "nothing was typed yet, so the folder stays");
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        type(u".t"_s);
        expectFound({u"docs/boat.txt"_s});
        const auto hit = list()->listing()->hit(0);
        QCOMPARE(hit.place, u"docs"_s);

        // The keys go to the list, and Escape goes back to the folder.
        key(Qt::Key_Down);
        QVERIFY(list()->hasFocus());
        QCOMPARE(current(), u"docs/boat.txt"_s);
        key(Qt::Key_Escape);
        QVERIFY(!pane()->isSearching());
        QTRY_COMPARE(names(), (QStringList{u"docs"_s, u"src"_s, u"readme.md"_s}));
    }

    void flatViewShowsTheFilesOfAllFolders() {
        run("view.flat");
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s, u"src/main.rs"_s, u"readme.md"_s});
        QVERIFY(list()->hasFocus());
        QVERIFY(m_window->commands().find(u"view.flat"_s)->on());
        // It can be narrowed down like a search, and sorted like a folder.
        list()->sortBy(Column::Size, Qt::DescendingOrder);
        QCOMPARE(found().constFirst(), u"src/main.rs"_s);
        list()->setCursorPath("docs/boat.txt");
        run("go.search");
        QVERIFY(pane()->searchBar()->hasKeys());
        type(u"boat"_s);
        QTRY_COMPARE(found().size(), 2);
        QVERIFY(!pane()->isFlat());
        // Again, and back to where the file lies.
        run("view.flat");
        QTRY_COMPARE(found().size(), 4);
        list()->setFocus();
        list()->setCursorPath("docs/boat.txt");
        run("view.flat");
        QTRY_VERIFY(!pane()->showsFound() && !pane()->isReading());
        QCOMPARE(current(), u"docs"_s);
        run("view.flat");
        QTRY_VERIFY(pane()->showsFound() && found().size() == 4);
        list()->setCursorPath("readme.md");
        key(Qt::Key_Escape);
        QTRY_VERIFY(!pane()->showsFound() && !pane()->isReading());
        QCOMPARE(current(), u"readme.md"_s);
    }

    void emptyFieldShowsTheFolder() {
        search();
        type(u"b"_s);
        QTRY_VERIFY(pane()->showsFound());
        key(Qt::Key_Backspace);
        QTRY_COMPARE(names(), (QStringList{u"docs"_s, u"src"_s, u"readme.md"_s}));
        QVERIFY(pane()->isSearching());
        QVERIFY(pane()->searchBar()->hasKeys());
    }

    void findsTextWithItsLine() {
        search(u"go.searchText"_s);
        type(u"BOAT"_s);
        expectFound({u"src/main.rs"_s, u"readme.md"_s});
        const auto hit = list()->listing()->hit(list()->listing()->row(0)->id);
        QCOMPARE(hit.line, u"let boat = 1;"_s);
        QCOMPARE(hit.lineNumber, 2);
        QCOMPARE(hit.lineCount, 2);
        QCOMPARE(list()->rows(), FileList::Rows::FoundLines);
    }

    void wrongExpressionKeepsWhatWasFound() {
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        SearchQuery query = pane()->searchBar()->query();
        query.regex = true;
        query.name = u"(boat"_s;
        pane()->searchBar()->setQuery(query);
        const int before = pane()->searchBar()->heightFor(500);
        emit pane() -> searchBar()->queryChanged(false);
        QVERIFY(pane()->searchBar()->heightFor(500) > before);
        QCOMPARE(found().size(), 2);
    }

    void chipsNarrowItDown() {
        search();
        type(u"boat"_s);
        SearchBar *bar = pane()->searchBar();
        SearchQuery query = bar->query();
        query.extensions = u"txt, md"_s;
        query.hidden = true;
        bar->setQuery(query);
        emit bar->queryChanged(false);
        expectFound({u"docs/boat.txt"_s});
        // A click on the first chip takes the extensions away.
        QTest::mouseClick(bar, Qt::LeftButton, {}, {px(20), px(36 + 6 + 13)});
        QVERIFY(bar->query().extensions.isEmpty());
        expectFound({u".hidden/boat"_s, u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
    }

    void backReturnsToTheResults() {
        search();
        type(u"ui"_s);
        expectFound({u"src/ui"_s});
        key(Qt::Key_Return);
        key(Qt::Key_Return);
        ready();
        QVERIFY(!pane()->isSearching());
        QCOMPARE(names(), QStringList{u"boat.png"_s});
        QCOMPARE(pane()->folder(), QFile::encodeName(at(u"src/ui"_s)));
        m_window->commands().run(u"go.back"_s);
        expectFound({u"src/ui"_s});
        QCOMPARE(pane()->searchBar()->query().name, u"ui"_s);
        QCOMPARE(current(), u"src/ui"_s);
        m_window->commands().run(u"go.forward"_s);
        ready();
        QCOMPARE(names(), QStringList{u"boat.png"_s});
    }

    void tabKeepsItsResults() {
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        list()->setFocus();
        m_window->commands().run(u"tab.new"_s);
        ready();
        QVERIFY(!pane()->isSearching());
        m_window->commands().run(u"tab.next"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        QVERIFY(pane()->isSearching());
    }

    void showsAFileInItsFolder() {
        search();
        type(u"boat txt"_s);
        expectFound({u"docs/boat.txt"_s});
        list()->setFocus();
        m_window->commands().run(u"go.reveal"_s);
        ready();
        QCOMPARE(pane()->folder(), QFile::encodeName(at(u"docs"_s)));
        QCOMPARE(current(), u"boat.txt"_s);
        QVERIFY(!m_window->commands().find(u"go.reveal"_s)->isPossible());
    }

    void renamesAndUndoes() {
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_F2);
        QVERIFY(list()->isRenaming());
        type(u"canoe"_s);
        key(Qt::Key_Return);
        // It stays in the list, although it has another name now.
        expectFound({u"src/ui/boat.png"_s, u"docs/canoe.txt"_s});
        QVERIFY(QFile::exists(at(u"docs/canoe.txt"_s)));
        QTRY_COMPARE(current(), u"docs/canoe.txt"_s);
        m_window->commands().run(u"edit.undo"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
    }

    void movesFromManyFoldersAndUndoes() {
        QDir(m_files->path()).mkdir(u"target"_s);
        m_window->other()->open(QFile::encodeName(at(u"target"_s)));
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        list()->setFocus();
        m_window->commands().run(u"mark.all"_s);
        QCOMPARE(chosen(), (QStringList{u"docs/boat.txt"_s, u"src/ui/boat.png"_s}));
        m_store->settings.askBeforeCopy = false;
        m_window->commands().run(u"file.move"_s);
        QTRY_VERIFY(QFile::exists(at(u"target/boat.txt"_s)));
        QTRY_VERIFY(!QFile::exists(at(u"src/ui/boat.png"_s)));
        QTRY_COMPARE(found(), QStringList());
        m_window->commands().run(u"edit.undo"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
    }

    void anotherFolderOfThePath() {
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        emit pane() -> searchBar()->folderWanted(QFile::encodeName(at(u"src"_s)));
        expectFound({u"ui/boat.png"_s});
        pane()->closeSearch();
        ready();
        QCOMPARE(pane()->folder(), QFile::encodeName(m_files->path()));
    }

    void whatWasFilteredIsLookedForBelow() {
        m_window->filter()->setText(u"boat"_s);
        QCOMPARE(names(), QStringList());
        search();
        QVERIFY(m_window->filter()->text().isEmpty());
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
    }

    void nextStartOpensTheFolder() {
        search();
        type(u"boat"_s);
        expectFound({u"src/ui/boat.png"_s, u"docs/boat.txt"_s});
        const QJsonObject state = pane()->state();
        const QJsonObject tab = state.value(u"tabs"_s).toArray().first().toObject();
        QCOMPARE(tab.value(u"folder"_s).toString(),
                 QString::fromLatin1(QFile::encodeName(m_files->path()).toPercentEncoding("/ ")));
    }
};

QTEST_MAIN(SearchTest)
#include "search_test.moc"
