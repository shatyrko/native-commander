#include "file_info.h"
#include "file_panel.h"
#include "side_card.h"
#include "window_fixture.h"

/// The inspector, and the preview in place of a pane.
class BesideTest : public WindowFixture {
    Q_OBJECT

private slots:
    void init() {
        begin();
        QVERIFY(QDir(at({})).mkpath(u"folder/inside"_s));
        QImage picture(320, 200, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(at(u"a.png"_s)));
        write(u"b.txt"_s, 2000);
        write(u"c.txt"_s, 5);
        open({}, at(u"folder"_s));
        list()->setCursorPath("a.png");
    }
    void cleanup() { end(); }

    void theInspectorGoesWithTheCursor() {
        QVERIFY(m_window->inspector()->isHidden() || !m_window->inspector()->isVisible());
        const int before = m_window->pane(1)->geometry().right();
        run("view.inspector");
        QVERIFY(m_window->inspector()->isVisible());
        QVERIFY(m_window->pane(1)->geometry().right() < before);
        QTRY_VERIFY(shown(m_window->inspector()->view(), Preview::Kind::Picture));
        key(Qt::Key_Down);
        QTRY_COMPARE(m_window->inspector()->factNamed(u"Bytes"_s), u"2,000"_s);
        QCOMPARE(m_window->inspector()->factNamed(u"Where"_s), m_files->path());
        // On ".." it is about the folder itself.
        key(Qt::Key_Home);
        QTRY_COMPARE(m_window->inspector()->path(), QFile::encodeName(m_files->path()));
        // The other pane has another cursor.
        key(Qt::Key_Tab);
        list()->setCursorPath("inside");
        QTRY_COMPARE(m_window->inspector()->path(),
                     QFile::encodeName(at(u"folder/inside"_s)));
        run("view.inspector");
        QVERIFY(!m_window->inspector()->isVisible());
        QCOMPARE(m_window->pane(1)->geometry().right(), before);
    }

    void severalFilesAreCounted() {
        run("view.inspector");
        key(Qt::Key_A, Qt::ControlModifier);
        const auto *info = m_window->inspector();
        const auto says = [info](const QString &text) {
            for (const auto *label : info->findChildren<Label *>())
                if (label->isVisible() && label->text().contains(text))
                    return true;
            return false;
        };
        QTRY_VERIFY(says(u"4 selected"_s));
        QVERIFY(says(u"1 folder\n3 files"_s));
        QVERIFY(info->path().isEmpty());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!info->path().isEmpty());
    }

    void whatOthersChangeIsReadAgain() {
        run("view.inspector");
        list()->setCursorPath("c.txt");
        const FileInfo *info = m_window->inspector();
        QTRY_VERIFY(shown(info->view(), Preview::Kind::Text));
        QCOMPARE(info->view()->shown()->text, u"xxxxx"_s);
        write(u"c.txt"_s, 3000);
        QTRY_COMPARE(info->factNamed(u"Bytes"_s), u"3,000"_s);
        QTRY_COMPARE(info->view()->shown()->text.size(), 3000);
        QVERIFY(QFile::remove(at(u"c.txt"_s)));
        QTRY_COMPARE(current(), u"b.txt"_s);
        QTRY_COMPARE(info->path(), QFile::encodeName(at(u"b.txt"_s)));
    }

    void thePreviewTakesTheOtherPane() {
        const QRect place = m_window->pane(1)->geometry();
        run("view.preview");
        QVERIFY(!m_window->pane(1)->isVisible());
        QVERIFY(m_window->preview()->isVisible());
        QCOMPARE(m_window->preview()->parentWidget()->geometry(), place);
        QTRY_VERIFY(shown(m_window->preview()->view(), Preview::Kind::Picture));
        key(Qt::Key_Down);
        QTRY_VERIFY(shown(m_window->preview()->view(), Preview::Kind::Text));
        QVERIFY(list()->hasFocus());
        // Files still go to the pane that is behind it.
        QCOMPARE(m_window->other(), m_window->pane(1));
        // Tab changes the sides.
        key(Qt::Key_Tab);
        QCOMPARE(m_window->active(), m_window->pane(1));
        QVERIFY(m_window->pane(1)->isVisible());
        QVERIFY(!m_window->pane(0)->isVisible());
        QCOMPARE(m_window->preview()->parentWidget()->geometry(), m_window->pane(0)->geometry());
        list()->setCursorPath("inside");
        QTRY_VERIFY(shown(m_window->preview()->view(), Preview::Kind::Folder));
        run("view.preview");
        QVERIFY(m_window->pane(0)->isVisible());
        QVERIFY(!m_window->preview()->isVisible());
    }

    void theInspectorDoesNotShowItTwice() {
        run("view.inspector");
        QTRY_VERIFY(m_window->inspector()->view()->isVisible());
        run("view.preview");
        QTRY_VERIFY(!m_window->inspector()->view()->isVisible());
        QVERIFY(!m_window->inspector()->factNamed(u"Modified"_s).isEmpty());
        run("view.preview");
        QTRY_VERIFY(m_window->inspector()->view()->isVisible());
    }

    void thePreviewNeedsASecondPlace() {
        run("view.onePane");
        run("view.preview");
        QVERIFY(m_window->preview()->isVisible());
        run("view.preview");
        run("pane.remove");
        QCOMPARE(m_window->paneCount(), 1);
        run("view.preview");
        QCOMPARE(m_window->paneCount(), 2);
        QVERIFY(m_window->preview()->isVisible());
        QVERIFY(m_window->active()->isVisible());
    }

    void bothStayAfterTheNextStart() {
        run("view.inspector");
        run("view.preview");
        m_window->close();
        m_window.reset();
        m_store = std::make_unique<Store>();
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->resize(1200, 700);
        m_window->show();
        m_window->start({}, {});
        QVERIFY(m_window->inspector()->isVisible());
        QVERIFY(m_window->preview()->isVisible());
    }

private:
    void run(const char *command) const {
        m_window->commands().run(QLatin1StringView(command));
    }
    static bool shown(const FileView *view, Preview::Kind kind) {
        return view->shown() && view->shown()->kind == kind;
    }
};

QTEST_MAIN(BesideTest)
#include "beside_test.moc"
