#include "layout_menu.h"
#include "window_fixture.h"

#include <QJsonArray>

/// How the panes stand, how many there are, and saved workspaces.
class PanesTest : public WindowFixture {
    Q_OBJECT

private:
    void run(const char *command) const {
        m_window->commands().run(QLatin1StringView(command));
        ready();
    }
    void ready() const {
        for (int i = 0; i < m_window->paneCount(); ++i)
            QTRY_VERIFY(!m_window->pane(i)->isReading());
    }
    QByteArray path(const QString &name) const { return QFile::encodeName(at(name)); }
    QList<QByteArray> folders() const {
        QList<QByteArray> folders;
        for (int i = 0; i < m_window->paneCount(); ++i)
            folders << m_window->pane(i)->folder();
        return folders;
    }

private slots:
    void init() {
        begin();
        for (const char *name : {"one/deep/deeper", "two/deep", "three"})
            QDir(m_files->path()).mkpath(QLatin1StringView(name));
        write(u"one/a.txt"_s);
        open(at(u"one"_s), at(u"two"_s));
    }
    void cleanup() { end(); }

    void placesFillTheArea() {
        const QRect area(10, 20, 1001, 703);
        for (int count = 1; count <= Arrangement::most; ++count) {
            for (const Arrangement &one : Arrangement::ready(count)) {
                QCOMPARE(one.count(), count);
                const QList<QRect> places = one.places(area, 6, 100);
                QCOMPARE(places.size(), count);
                QRect all;
                for (qsizetype i = 0; i < places.size(); ++i) {
                    all |= places.at(i);
                    QVERIFY(places.at(i).width() >= 100 && places.at(i).height() >= 100);
                    for (qsizetype j = 0; j < i; ++j)
                        QVERIFY(!places.at(i).intersects(places.at(j)));
                }
                QCOMPARE(all, area);
                QCOMPARE(one.borders(area, 6, 100).size(), count - 1);
                QVERIFY(Arrangement::fromJson(one.toJson()).looksLike(one));
            }
        }
        // No room for the least width: everybody gets the same little.
        const QList<QRect> narrow = Arrangement::beside(4).places(QRect(0, 0, 118, 50), 6, 100);
        for (const QRect &place : narrow)
            QCOMPARE(place.width(), 25);
    }

    void nonsenseGivesTheUsualArrangement() {
        const auto usual = Arrangement();
        QVERIFY(Arrangement::fromJson({}).looksLike(usual));
        QJsonArray panes;
        for (int i = 0; i < 9; ++i)
            panes.append(1);
        const QJsonObject many{{u"groups"_s, QJsonArray{QJsonObject{{u"panes"_s, panes}}}}};
        QVERIFY(Arrangement::fromJson(many).looksLike(usual));
        const QJsonObject wrong{
            {u"groups"_s,
             QJsonArray{QJsonObject{{u"share"_s, -4}, {u"panes"_s, QJsonArray{0, u"x"_s}}}}}};
        const QList<QRect> places =
            Arrangement::fromJson(wrong).places(QRect(0, 0, 100, 206), 6, 10);
        QCOMPARE(places, (QList<QRect>{{0, 0, 100, 100}, {0, 106, 100, 100}}));
    }

    void bordersMoveOnlyTheirNeighbours() {
        const QRect area(0, 0, 1212, 600);
        Arrangement three = Arrangement::beside(3);
        const QList<QRect> before = three.places(area, 6, 100);
        auto borders = three.borders(area, 6, 100);
        three.drag(borders.at(0), {200, 10}, area, 6, 100);
        QList<QRect> after = three.places(area, 6, 100);
        QVERIFY(qAbs(after.at(0).right() - 197) <= 1);
        QCOMPARE(after.at(2), before.at(2));
        // Near the middle it stays on the middle, and far outside at the least width.
        three.drag(borders.at(0), {before.at(0).right() + 12, 10}, area, 6, 100);
        QVERIFY(qAbs(three.places(area, 6, 100).at(0).width() - before.at(0).width()) <= 1);
        three.drag(borders.at(0), {-500, 10}, area, 6, 100);
        QCOMPARE(three.places(area, 6, 100).at(0).width(), 100);
        QCOMPARE(three.places(area, 6, 100).at(2), before.at(2));
        three.even(borders.at(0));
        QVERIFY(qAbs(three.places(area, 6, 100).at(0).width() - before.at(0).width()) <= 1);

        // Rows have borders of their own.
        Arrangement rows(Qt::Vertical, {1, 2});
        borders = rows.borders(area, 6, 100);
        QVERIFY(!borders.at(0).upright && borders.at(1).upright);
        rows.drag(borders.at(1), {300, 500}, area, 6, 100);
        after = rows.places(area, 6, 100);
        QCOMPARE(after.at(0), QRect(0, 0, 1212, 297));
        QVERIFY(qAbs(after.at(1).width() - 297) <= 1);
    }

    void addsAndRemovesPanes() {
        run("pane.add");
        QCOMPARE(m_window->paneCount(), 3);
        QCOMPARE(m_window->active(), m_window->pane(2));
        QCOMPARE(folders(), (QList{path(u"one"_s), path(u"two"_s), path(u"one"_s)}));
        QVERIFY(list()->hasFocus());
        run("pane.add");
        QVERIFY(!m_window->commands().find(u"pane.add"_s)->isPossible());
        QCOMPARE(m_window->paneCount(), 4);

        // The one that goes is the active one, wherever it stands.
        m_window->activate(0);
        run("pane.remove");
        QCOMPARE(folders(), (QList{path(u"two"_s), path(u"one"_s), path(u"one"_s)}));
        QCOMPARE(m_window->active(), m_window->pane(0));
        QVERIFY(list()->hasFocus());
        run("pane.remove");
        run("pane.remove");
        QCOMPARE(m_window->paneCount(), 1);
        QCOMPARE(m_window->other(), m_window->active());
        QVERIFY(!m_window->commands().find(u"pane.remove"_s)->isPossible());
        QVERIFY(m_window->active()->width() > 900);
    }

    void filesGoToThePaneBefore() {
        run("pane.add");
        m_window->active()->open(path(u"three"_s));
        ready();
        QCOMPARE(m_window->other(), m_window->pane(0));
        QVERIFY(m_window->pane(0)->isDestination());
        m_window->activate(1);
        m_window->activate(0);
        QCOMPARE(m_window->other(), m_window->pane(1));
        run("pane.destination");
        QCOMPARE(m_window->other(), m_window->pane(2));
        QVERIFY(m_window->pane(2)->isDestination() && !m_window->pane(1)->isDestination());

        m_store->settings.askBeforeCopy = false;
        list()->setCursorPath("a.txt");
        run("file.copy");
        QTRY_VERIFY(QFile::exists(at(u"three/a.txt"_s)));
        QVERIFY(!QFile::exists(at(u"two/a.txt"_s)));
    }

    void twoPanesNeedNoSign() {
        QCOMPARE(m_window->other(), m_window->pane(1));
        QVERIFY(!m_window->pane(1)->isDestination());
        run("pane.swap");
        QCOMPARE(folders(), (QList{path(u"two"_s), path(u"one"_s)}));
        QCOMPARE(m_window->active(), m_window->pane(1));
        // Everything still belongs to the right pane.
        m_window->pane(0)->list()->setFocus();
        QCOMPARE(m_window->active(), m_window->pane(0));
    }

    void tabGoesAround() {
        run("pane.add");
        m_window->activate(0);
        key(Qt::Key_Tab);
        QCOMPARE(m_window->active(), m_window->pane(1));
        key(Qt::Key_Tab);
        key(Qt::Key_Tab);
        QCOMPARE(m_window->active(), m_window->pane(0));
        run("pane.previous");
        QCOMPARE(m_window->active(), m_window->pane(2));
        run("pane.2");
        QCOMPARE(m_window->active(), m_window->pane(1));
        QVERIFY(!m_window->commands().find(u"pane.4"_s)->isPossible());
    }

    void aLayoutStartsANewView() {
        m_window->active()->newTab(path(u"three"_s));
        ready();
        run("layout.four");
        QCOMPARE(m_window->paneCount(), 4);
        for (const QByteArray &folder : folders())
            QCOMPARE(folder, homeFolder());
        QCOMPARE(m_window->pane(0)->tabCount(), 1);
        QCOMPARE(m_window->pane(2)->x(), m_window->pane(0)->x());
        QVERIFY(m_window->pane(2)->y() > m_window->pane(0)->y());
        QVERIFY(m_window->commands().find(u"layout.four"_s)->isOn());

        run("layout.back");
        QCOMPARE(folders(), (QList{path(u"three"_s), path(u"two"_s)}));
        QCOMPARE(m_window->pane(0)->tabCount(), 2);
    }

    void panesWalkInStep() {
        run("pane.inStep");
        m_window->active()->open(path(u"one/deep"_s));
        ready();
        QCOMPARE(folders(), (QList{path(u"one/deep"_s), path(u"two/deep"_s)}));
        // There is no such folder on the other side, so it waits.
        m_window->active()->open(path(u"one/deep/deeper"_s));
        ready();
        QCOMPARE(folders(), (QList{path(u"one/deep/deeper"_s), path(u"two/deep"_s)}));
        run("pane.inStep");
        m_window->active()->goUp();
        ready();
        QCOMPARE(m_window->pane(1)->folder(), path(u"two/deep"_s));
    }

    void workspaceComesBack() {
        run("pane.add");
        run("pane.turn");
        m_window->active()->setTint(QColor(0x2E9E5B));
        m_store->settings.workspaces.append({u"Work"_s, m_window->view(false)});
        run("layout.two");
        m_window->showView(m_store->settings.workspaces.first().view);
        ready();
        QCOMPARE(folders(), (QList{path(u"one"_s), path(u"two"_s), path(u"one"_s)}));
        QCOMPARE(m_window->arrangement().outer(), Qt::Vertical);
        QCOMPARE(m_window->pane(2)->tint(), QColor(0x2E9E5B));
        QCOMPARE(m_window->active(), m_window->pane(2));
    }

    void everythingStandsAsBeforeAfterAStart() {
        run("pane.add");
        run("pane.turn");
        m_window->activate(1);
        m_store->settings.workspaces.append({u"Work"_s, m_window->view(false)});
        m_window->close();
        m_window.reset();
        m_store = std::make_unique<Store>();
        QCOMPARE(m_store->settings.workspaces.size(), 1);
        QCOMPARE(m_store->settings.workspaces.first().name, u"Work"_s);
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->resize(1200, 700);
        m_window->show();
        m_window->start({}, {});
        ready();
        QCOMPARE(folders(), (QList{path(u"one"_s), path(u"two"_s), path(u"one"_s)}));
        QCOMPARE(m_window->arrangement().outer(), Qt::Vertical);
        QCOMPARE(m_window->active(), m_window->pane(1));
    }

    void menuIsChosenWithTheKeys() {
        run("view.layouts");
        auto *menu = m_window->findChild<LayoutMenu *>();
        QVERIFY(menu && menu->hasFocus());
        // It starts on the two panes that are there; below them is the first one with three.
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        key(Qt::Key_Return);
        ready();
        QCOMPARE(m_window->paneCount(), 3);
        QVERIFY(m_window->arrangement().looksLike(Arrangement(Qt::Vertical, {1, 2})));
        QVERIFY(list()->hasFocus());
    }

    void bordersAreDraggedWithTheMouse() {
        run("layout.four");
        const QRect first = m_window->pane(0)->geometry();
        const QPoint below(first.center().x(), first.bottom() + 3);
        const QPoint to = below - QPoint(0, 120);
        QTest::mousePress(m_window.get(), Qt::LeftButton, {}, below);
        QTest::mouseMove(m_window.get(), to);
        QTest::mouseRelease(m_window.get(), Qt::LeftButton, {}, to);
        QVERIFY(qAbs(m_window->pane(0)->height() - (first.height() - 120)) <= 2);
        QCOMPARE(m_window->pane(0)->height(), m_window->pane(1)->height());
        QTest::mouseDClick(m_window.get(), Qt::LeftButton, {}, to);
        QVERIFY(qAbs(m_window->pane(0)->height() - first.height()) <= 2);
    }
};

QTEST_MAIN(PanesTest)
#include "panes_test.moc"
