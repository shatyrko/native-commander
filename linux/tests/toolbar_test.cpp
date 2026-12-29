#include "settings_window.h"
#include "toolbar.h"
#include "toolbar_editor.h"
#include "window_fixture.h"

/// The toolbar and the page on which it is put together.
class ToolbarTest : public WindowFixture {
    Q_OBJECT

    Toolbar *bar() const { return m_window->toolbar(); }
    IconButton *button(const char *id) const { return bar()->buttonFor(QLatin1StringView(id)); }
    void run(const char *command) const { m_window->commands().run(QLatin1StringView(command)); }
    void set(const QString &items) {
        m_store->settings.toolbar = items.split(u' ');
        bar()->setItems(m_store->settings.toolbar);
    }
    ToolbarStrip *strip() const { return m_window->findChild<ToolbarStrip *>(); }
    ToolbarParts *parts() const { return m_window->findChild<ToolbarParts *>(); }
    void openPage() {
        run("view.toolbar");
        QTRY_VERIFY(strip() && strip()->isVisible() && strip()->rectOf(0).isValid());
        QCoreApplication::processEvents();
    }

    /// Drags with the left button from one point of the screen to another.
    static void drag(QWidget *from, const QPoint &start, const QPoint &globalEnd) {
        const QPoint end = from->mapFromGlobal(globalEnd);
        QTest::mousePress(from, Qt::LeftButton, {}, start);
        for (const QPoint &point : {start + QPoint(15, 0), (start + end) / 2, end}) {
            QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(from->mapToGlobal(point)),
                             Qt::NoButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(from, &move);
        }
        QTest::mouseRelease(from, Qt::LeftButton, {}, end);
    }

private slots:
    void init() {
        begin();
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.md"_s, "b");
        openTwo();
        m_window->resize(1500, 800);
    }
    void cleanup() { end(); }

    void anyCommandCanBeAButton() {
        QVERIFY(button("file.newFolder")->isVisible());
        set(u"edit.copyPath title space file.newFile filter nonsense file.newFile sort.size"_s);
        QVERIFY(!button("file.newFolder")->isVisible());
        QVERIFY(button("edit.copyPath")->isVisible());
        // The flexible space moves what is behind it to the right.
        QVERIFY(button("file.newFile")->x() > bar()->width() / 2);
        QVERIFY(m_window->filter()->geometry().right() < bar()->width());
        // Back to the usual one. The buttons are still the same.
        IconButton *folder = button("file.newFolder");
        bar()->setItems({});
        QCOMPARE(button("file.newFolder"), folder);
        QVERIFY(folder->isVisible() && !button("edit.copyPath")->isVisible());
    }

    void whatDoesNotFitGoesIntoTheMenu() {
        QStringList many = Toolbar::usualItems();
        many << u"file.newFile"_s << u"edit.copyPath"_s << u"space"_s << u"edit.copy"_s;
        bar()->setItems(many);
        for (const int width : {1500, 1100, 900, 700, 560}) {
            m_window->resize(width, 600);
            QCoreApplication::processEvents();
            QList<QRect> seen;
            for (const auto *child : bar()->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
                if (!child->isVisible() || qobject_cast<const Label *>(child))
                    continue;
                QVERIFY2(bar()->rect().contains(child->geometry()),
                         qPrintable(QString::number(width)));
                for (const QRect &other : std::as_const(seen))
                    QVERIFY2(!other.intersects(child->geometry()),
                             qPrintable(QString::number(width)));
                seen.append(child->geometry());
            }
        }
        QVERIFY(button("app.menu")->isVisible());
        QVERIFY(!button("go.refresh")->isVisible());
    }

    void theFilterComesWhenItIsNeeded() {
        set(u"title app.menu"_s);
        QVERIFY(!m_window->filter()->isVisible());
        key(Qt::Key_F, Qt::ControlModifier);
        QVERIFY(m_window->filter()->isVisible() && m_window->filter()->hasFocus());
        QTest::keyClicks(m_window->filter(), u"b"_s);
        key(Qt::Key_Return);
        QVERIFY(list()->hasFocus());
        QCoreApplication::processEvents();
        QVERIFY(m_window->filter()->isVisible());
        m_window->filter()->clear();
        QTRY_VERIFY(!m_window->filter()->isVisible());
    }

    void itIsUsedWithTheKeys() {
        set(u"view.places line view.hidden title"_s);
        const bool places = button("view.places")->isVisible();
        QVERIFY(places);
        key(Qt::Key_F10, Qt::ControlModifier);
        QVERIFY(bar()->hasFocus());
        key(Qt::Key_Right);
        QVERIFY(!m_store->settings.hiddenShown);
        key(Qt::Key_Return);
        QVERIFY(m_store->settings.hiddenShown);
        QVERIFY(list()->hasFocus());
        // Delete is nothing here, and above all nothing for the file in the list.
        list()->setCursorPath("a.txt");
        key(Qt::Key_F10, Qt::ControlModifier);
        key(Qt::Key_Delete);
        QVERIFY(!dialog<Dialog>());
        QVERIFY(exists(u"from/a.txt"_s));
        key(Qt::Key_Escape);
        QVERIFY(list()->hasFocus());
    }

    void partsAreDraggedAround() {
        openPage();
        QCOMPARE(strip()->items(), Toolbar::usualItems());
        // The first one behind the third.
        const QRect third = strip()->rectOf(3);
        drag(strip(), strip()->rectOf(0).center(),
             strip()->mapToGlobal(QPoint(third.right() - 2, third.center().y())));
        QCOMPARE(strip()->items().mid(0, 5),
                 u"go.placesMenu line go.back view.places go.forward"_s.split(u' '));
        QCOMPARE(m_store->settings.toolbar, strip()->items());
        QVERIFY(button("view.places")->x() > button("go.back")->x());
        // Out of it.
        drag(strip(), strip()->rectOf(3).center(),
             strip()->mapToGlobal(QPoint(100, strip()->height() + 150)));
        QVERIFY(!strip()->items().contains(u"view.places"_s));
        QVERIFY(!button("view.places")->isVisible());
        // From the list to the start.
        const QRect line = parts()->show(u"edit.copyPath"_s);
        drag(parts()->viewport(), line.center(),
             strip()->mapToGlobal(strip()->rectOf(0).topLeft() + QPoint(3, 10)));
        QCOMPARE(strip()->items().constFirst(), u"edit.copyPath"_s);
        QVERIFY(button("edit.copyPath")->isVisible());
        // Let go in the middle of nowhere, nothing changes.
        const QStringList before = strip()->items();
        drag(parts()->viewport(), parts()->show(u"file.newFile"_s).center(),
             parts()->mapToGlobal(QPoint(40, parts()->height() - 20)));
        QCOMPARE(strip()->items(), before);
    }

    void aDragEndsWithThePage() {
        const auto widgets = [&] {
            return m_window->findChildren<QWidget *>(Qt::FindDirectChildrenOnly).size();
        };
        const auto before = widgets();
        openPage();
        const QPoint start = strip()->rectOf(0).center();
        QTest::mousePress(strip(), Qt::LeftButton, {}, start);
        const QPoint there = start + QPoint(60, 0);
        QMouseEvent move(QEvent::MouseMove, QPointF(there), QPointF(strip()->mapToGlobal(there)),
                         Qt::NoButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(strip(), &move);
        QCOMPARE(widgets(), before + 2);
        dialog<Dialog>()->done();
        QTRY_VERIFY(!strip());
        QTRY_COMPARE(widgets(), before);
        QVERIFY(m_store->settings.toolbar.isEmpty());
    }

    void partsAreChosenInTheList() {
        openPage();
        const auto click = [&](const QString &item) {
            const QRect line = parts()->show(item);
            QTest::mouseClick(parts()->viewport(), Qt::LeftButton, {}, line.center());
        };
        click(u"file.newFile"_s);
        QVERIFY(strip()->items().contains(u"file.newFile"_s));
        click(u"file.newFile"_s);
        QCOMPARE(strip()->items(), Toolbar::usualItems());
        // The usual toolbar is not written down, so that it can grow with new versions.
        QVERIFY(m_store->settings.toolbar.isEmpty());
        const auto lines = strip()->items().count(u"line"_s);
        click(u"line"_s);
        click(u"line"_s);
        QCOMPARE(strip()->items().count(u"line"_s), lines + 2);
        parts()->setFilter(u"new f"_s);
        QVERIFY(parts()->show(u"file.newFolder"_s).isValid());
        QVERIFY(!parts()->show(u"go.back"_s).isValid());
    }

    void thePageWorksWithTheKeys() {
        openPage();
        strip()->setFocus();
        key(Qt::Key_Home);
        key(Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(strip()->items().at(1), u"view.places"_s);
        key(Qt::Key_Delete);
        QVERIFY(!strip()->items().contains(u"view.places"_s));
        QVERIFY(exists(u"from/a.txt"_s));
        parts()->takeKeys();
        parts()->show(u"file.newFile"_s);
        key(Qt::Key_Space);
        QVERIFY(strip()->items().contains(u"file.newFile"_s));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!strip());
    }

    void everythingCanGoAndComeBack() {
        openPage();
        strip()->setFocus();
        while (!strip()->items().isEmpty())
            key(Qt::Key_Delete);
        QVERIFY(!m_store->settings.toolbar.isEmpty());
        QVERIFY(!button("app.menu")->isVisible());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!strip());
        // An empty toolbar stays empty after a restart, and the way back is in the keys and below
        // the right button.
        m_window->close();
        m_window.reset();
        m_store.reset();
        m_store = std::make_unique<Store>();
        open(at(u"from"_s));
        QVERIFY(!button("app.menu")->isVisible());
        QContextMenuEvent asks(QContextMenuEvent::Mouse, {200, 20},
                               bar()->mapToGlobal(QPoint(200, 20)));
        QCoreApplication::sendEvent(bar(), &asks);
        QVERIFY(QApplication::activePopupWidget());
        QApplication::activePopupWidget()->close();
        openPage();
        const auto buttons = strip()->parentWidget()->findChildren<Button *>();
        QCOMPARE(buttons.size(), 1);
        QTest::mouseClick(buttons.constFirst(), Qt::LeftButton);
        QCOMPARE(strip()->items(), Toolbar::usualItems());
        QVERIFY(m_store->settings.toolbar.isEmpty());
        QVERIFY(button("app.menu")->isVisible());
    }
};

QTEST_MAIN(ToolbarTest)
#include "toolbar_test.moc"
