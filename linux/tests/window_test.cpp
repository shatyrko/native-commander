#include "file_model.h"
#include "main_window.h"

#include <QAbstractItemModelTester>
#include <QFile>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

/// The window and the model with small folders.
class WindowTest : public QObject {
    Q_OBJECT

private:
    static void write(const QTemporaryDir &folder, const QString &name, int size) {
        QFile file(folder.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(size, 'x')), size);
    }

    static QStringList names(const FileModel &model) {
        QStringList names;
        for (int row = 0; row < model.rowCount(); ++row)
            names << model.index(row, FileModel::Name).data().toString();
        return names;
    }

    static std::shared_ptr<Listing> open(const QTemporaryDir &folder) {
        return Listing::open(QFile::encodeName(folder.path())).listing;
    }

private slots:
    void modelFollowsTheRulesOfQt() {
        QTemporaryDir folder;
        write(folder, QStringLiteral("b10"), 1);
        write(folder, QStringLiteral("b9"), 3);
        write(folder, QStringLiteral("a.txt"), 2);
        FileModel model;
        const QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(model.rowCount(), 0);
        model.sort(FileModel::Size, Qt::AscendingOrder);
        model.setFilter(QStringLiteral("x"));

        model.setListing(open(folder));
        QCOMPARE(names(model), QStringList({QStringLiteral("a.txt"), QStringLiteral("b9"),
                                            QStringLiteral("b10")}));
        model.sort(FileModel::Size, Qt::DescendingOrder);
        QCOMPARE(names(model), QStringList({QStringLiteral("b9"), QStringLiteral("a.txt"),
                                            QStringLiteral("b10")}));
        model.setFilter(QStringLiteral("B"));
        QCOMPARE(names(model), QStringList({QStringLiteral("b9"), QStringLiteral("b10")}));
        model.setListing(nullptr);
        QCOMPARE(model.rowCount(), 0);
    }

    void aBadRowIsHarmless() {
        QTemporaryDir folder;
        write(folder, QStringLiteral("only"), 1);
        FileModel model;
        model.setListing(open(folder));
        QVERIFY(!model.index(1, 0).isValid());
        QVERIFY(!model.data({}, Qt::DisplayRole).isValid());
        QVERIFY(!model.idAt({}).has_value());
    }

    void cursorAndSelectionStayOnTheirFiles() {
        QTemporaryDir folder;
        for (int i = 0; i < 50; ++i)
            write(folder, QStringLiteral("file%1").arg(i), 50 - i);
        MainWindow window;
        QSignalSpy opened(&window, &MainWindow::opened);
        window.openFolder(QFile::encodeName(folder.path()));
        QVERIFY(opened.wait());

        FileView *view = window.view();
        const auto current = [&] {
            return view->currentIndex().siblingAtColumn(0).data().toString();
        };
        QCOMPARE(current(), QStringLiteral("file0"));
        view->setCurrentIndex(window.model()->index(3, 0));
        view->sortByColumn(FileModel::Size, Qt::AscendingOrder);
        QCOMPARE(current(), QStringLiteral("file3"));
        QCOMPARE(view->currentIndex().row(), 46);
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QVERIFY(view->selectionModel()->isRowSelected(46));

        window.filter()->setText(QStringLiteral("3"));
        QCOMPARE(current(), QStringLiteral("file3"));
        window.filter()->setText(QStringLiteral("9"));
        QVERIFY(view->currentIndex().isValid());
        window.filter()->setText(QStringLiteral("nothing has this name"));
        QCOMPARE(window.model()->rowCount(), 0);
        QVERIFY(!view->currentIndex().isValid());
    }

    void aFolderThatCannotBeReadGivesAnError() {
        QTemporaryDir folder;
        MainWindow window;
        QSignalSpy opened(&window, &MainWindow::opened);
        window.openFolder(QFile::encodeName(folder.filePath(QStringLiteral("missing"))));
        QVERIFY(opened.wait());
        QVERIFY(!opened.first().first().toString().isEmpty());
        QCOMPARE(window.model()->rowCount(), 0);
    }

    void onlyTheLastFolderIsShown() {
        QTemporaryDir first;
        QTemporaryDir second;
        write(first, QStringLiteral("first"), 1);
        write(second, QStringLiteral("second"), 1);
        MainWindow window;
        QSignalSpy opened(&window, &MainWindow::opened);
        window.openFolder(QFile::encodeName(first.path()));
        window.openFolder(QFile::encodeName(second.path()));
        QVERIFY(opened.wait());
        QTest::qWait(50);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(names(*window.model()), QStringList(QStringLiteral("second")));
    }

    void aWindowMayCloseWhileItReads() {
        QTemporaryDir folder;
        {
            MainWindow window;
            window.openFolder(QFile::encodeName(folder.path()));
        }
        QTest::qWait(50);
    }
};

QTEST_MAIN(WindowTest)
#include "window_test.moc"
