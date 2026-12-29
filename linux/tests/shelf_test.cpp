#include "dialog.h"
#include "file_drag.h"
#include "notice.h"
#include "quick_view.h"
#include "shelf_edge.h"
#include "shelf_panel.h"
#include "window_fixture.h"

#include <QDropEvent>
#include <QMimeData>
#include <QWindow>

#include <type_traits>

/// The Drop Zone, with files from two folders.
class ShelfTest : public WindowFixture {
    Q_OBJECT

    Shelf *shelf() const { return m_window->shelf(); }
    ShelfView *view() const { return m_window->shelfPanel()->view(); }
    QByteArray path(const QString &name) const { return QFile::encodeName(at(name)); }

    QStringList items(int section = 0) const {
        QStringList names;
        for (const QByteArray &path : shelf()->sections().at(section).paths)
            names << readable(nameOf(path));
        return names;
    }
    QString said() const {
        return m_window->notice()->isVisible() ? m_window->notice()->text() : QString();
    }

    /// Newer versions of Qt want the finer place.
    using Place = std::conditional_t<
        std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions, const QMimeData *,
                                Qt::MouseButtons, Qt::KeyboardModifiers>,
        QPointF, QPoint>;

    /// Drags files over a widget and lets them go there, as Qt would tell it.
    bool drop(QWidget *onto, const QPoint &point, const QList<QByteArray> &paths,
              Qt::KeyboardModifiers held = {}, bool fromShelf = false) const {
        const auto actions = Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
        const std::unique_ptr<QMimeData> data(
            draggedFiles(paths, fromShelf ? DragFrom::Shelf : DragFrom::Folder));
        QDragEnterEvent comes(Place(point), actions, data.get(), Qt::LeftButton, held);
        QCoreApplication::sendEvent(onto, &comes);
        if (!comes.isAccepted())
            return false;
        QDragMoveEvent moves(Place(point), actions, data.get(), Qt::LeftButton, held);
        QCoreApplication::sendEvent(onto, &moves);
        QDropEvent drops(QPointF(point), actions, data.get(), Qt::LeftButton, held);
        QCoreApplication::sendEvent(onto, &drops);
        return drops.isAccepted();
    }

private slots:
    void init() {
        begin();
        fill(u"from/a.txt"_s, "a");
        fill(u"from/b.txt"_s, "b");
        fill(u"from/c.txt"_s, "c");
        fill(u"other/d.txt"_s, "d");
        m_store->settings.askBeforeCopy = false;
        openTwo();
    }
    void cleanup() { end(); }

    void filesAreTakenAlong() {
        list()->setCursorPath("a.txt");
        key(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(items(), QStringList{u"a.txt"_s});
        QVERIFY2(said().contains(u"a.txt"_s), qPrintable(said()));
        QVERIFY(!view()->isVisible());
        // The same once more changes nothing.
        key(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(shelf()->count(), 1);
        key(Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(view()->isVisible());
        QVERIFY(list()->hasFocus());
        m_window->active()->open(path(u"other"_s));
        ready();
        list()->setCursorPath("d.txt");
        key(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(items(), (QStringList{u"a.txt"_s, u"d.txt"_s}));

        // F5 brings all of them to the folder of the pane, and they stay on the shelf.
        m_window->active()->open(path(u"to"_s));
        ready();
        key(Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(view()->hasFocus());
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_F5);
        QTRY_VERIFY(exists(u"to/a.txt"_s) && exists(u"to/d.txt"_s));
        QTRY_VERIFY(quiet());
        QCOMPARE(shelf()->count(), 2);
        QVERIFY(exists(u"from/a.txt"_s));
        key(Qt::Key_Escape);
        QVERIFY(list()->hasFocus());
    }

    void whatIsMovedLeaves() {
        shelf()->put({path(u"from/a.txt"_s), path(u"from/b.txt"_s)}, {});
        m_window->active()->open(path(u"other"_s));
        ready();
        run("shelf.focus");
        QCOMPARE(view()->cursor(), path(u"from/a.txt"_s));
        key(Qt::Key_F6);
        QTRY_VERIFY(exists(u"other/a.txt"_s) && !exists(u"from/a.txt"_s));
        QTRY_COMPARE(items(), QStringList{u"b.txt"_s});
        QVERIFY(exists(u"from/b.txt"_s));
    }

    void takingOffLeavesTheFileAlone() {
        shelf()->put({path(u"from/a.txt"_s), path(u"from/b.txt"_s), path(u"from/c.txt"_s)}, {});
        run("shelf.focus");
        key(Qt::Key_Down);
        key(Qt::Key_Delete);
        QCOMPARE(items(), (QStringList{u"a.txt"_s, u"c.txt"_s}));
        QCOMPARE(view()->cursor(), path(u"from/c.txt"_s));
        QVERIFY(exists(u"from/b.txt"_s));
        QVERIFY(!dialog<Dialog>());
        shelf()->takeBack();
        QCOMPARE(items(), (QStringList{u"a.txt"_s, u"b.txt"_s, u"c.txt"_s}));
        // Several at once.
        view()->setCursor(path(u"from/a.txt"_s));
        key(Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(view()->chosen().size(), 2);
        key(Qt::Key_Delete);
        QCOMPARE(items(), QStringList{u"c.txt"_s});
    }

    void sectionsKeepThingsApart() {
        shelf()->put({path(u"from/a.txt"_s), path(u"from/b.txt"_s)}, {});
        QCOMPARE(shelf()->addSection(u"Report"_s), 1);
        // The next things go to the newest section.
        run("view.shelf");
        list()->setCursorPath("c.txt");
        run("shelf.add");
        QCOMPARE(items(1), QStringList{u"c.txt"_s});
        // Alt and the arrows carry an item over the border.
        run("shelf.focus");
        view()->setCursor(path(u"from/b.txt"_s));
        key(Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(items(0), QStringList{u"a.txt"_s});
        QCOMPARE(items(1), (QStringList{u"b.txt"_s, u"c.txt"_s}));
        key(Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(items(1), (QStringList{u"c.txt"_s, u"b.txt"_s}));
        key(Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(items(1), (QStringList{u"c.txt"_s, u"b.txt"_s}));
        key(Qt::Key_Up, Qt::AltModifier);
        key(Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(items(0), (QStringList{u"a.txt"_s, u"b.txt"_s}));
        // A click on the title folds a section away.
        const QRect first = view()->rectOf(path(u"from/a.txt"_s));
        QTest::mouseClick(view()->viewport(), Qt::LeftButton, {},
                          first.center() - QPoint(0, first.height()));
        QVERIFY(shelf()->sections().at(0).folded);
        QVERIFY(view()->rectOf(path(u"from/a.txt"_s)).isEmpty());
        QCOMPARE(view()->visibleCount(), 1);
        // The whole section goes, its files stay, and it can be brought back.
        shelf()->removeSection(0);
        QCOMPARE(shelf()->count(), 1);
        QVERIFY(exists(u"from/a.txt"_s));
        shelf()->takeBack();
        QCOMPARE(shelf()->count(), 3);
        for (int i = 0; i < 10; ++i)
            shelf()->addSection(u"more"_s);
        QCOMPARE(shelf()->sections().size(), Shelf::mostSections);
    }

    void filesAreDroppedInAndOut() {
        run("view.shelf");
        QVERIFY(
            drop(view()->viewport(), {40, 200}, {path(u"from/a.txt"_s), path(u"from/b.txt"_s)}));
        QCOMPARE(items(), (QStringList{u"a.txt"_s, u"b.txt"_s}));
        // Between two others, and then to another place.
        const QRect second = view()->rectOf(path(u"from/b.txt"_s));
        QVERIFY(drop(view()->viewport(), {40, second.top() + 3}, {path(u"from/c.txt"_s)}));
        QCOMPARE(items(), (QStringList{u"a.txt"_s, u"c.txt"_s, u"b.txt"_s}));
        QVERIFY(drop(view()->viewport(), {40, second.bottom() + second.height()},
                     {path(u"from/a.txt"_s)}, {}, true));
        QCOMPARE(items(), (QStringList{u"c.txt"_s, u"b.txt"_s, u"a.txt"_s}));
        QVERIFY(exists(u"from/a.txt"_s) && exists(u"from/b.txt"_s) && exists(u"from/c.txt"_s));

        // Out of it they are copied, and moved only with Shift.
        QWidget *target = m_window->pane(1)->list()->viewport();
        const QPoint empty(200, target->height() - 40);
        QVERIFY(drop(target, empty, {path(u"from/a.txt"_s)}, {}, true));
        QTRY_VERIFY(exists(u"to/a.txt"_s) && quiet());
        QVERIFY(exists(u"from/a.txt"_s));
        QCOMPARE(shelf()->count(), 3);
        QVERIFY(drop(target, empty, {path(u"from/b.txt"_s)}, Qt::ShiftModifier, true));
        QTRY_VERIFY(exists(u"to/b.txt"_s) && !exists(u"from/b.txt"_s));
        QTRY_COMPARE(items(), (QStringList{u"c.txt"_s, u"a.txt"_s}));
    }

    void namesAndDisappearances() {
        shelf()->put({path(u"from/a.txt"_s), path(u"from/b.txt"_s)}, {});
        // A name that is changed here is changed there, too.
        list()->setCursorPath("a.txt");
        key(Qt::Key_F2);
        key(Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(m_window->focusWidget(), u"new.txt"_s);
        key(Qt::Key_Return);
        QTRY_COMPARE(items(), (QStringList{u"new.txt"_s, u"b.txt"_s}));
        // What somebody else deletes stays, and is said to be missing.
        QVERIFY(QFile::remove(at(u"from/b.txt"_s)));
        shelf()->look();
        QTRY_COMPARE(shelf()->missing(), QList<QByteArray>{path(u"from/b.txt"_s)});
        QCOMPARE(shelf()->count(), 2);
    }

    void itIsKeptAndHasALimit() {
        QList<QByteArray> many;
        for (int i = 0; i < Shelf::mostItems + 20; ++i)
            many.append(path(u"from/%1"_s.arg(i)));
        QCOMPARE(shelf()->put(many, {}), Shelf::mostItems);
        shelf()->clear();
        QCOMPARE(shelf()->put({path(u"from/a.txt"_s), path(u"from/a.txt"_s)}, {}), 1);
        shelf()->addSection(u"Later"_s);
        shelf()->put({path(u"other/d.txt"_s)}, {1, -1});
        run("view.shelf");
        m_window->close();
        m_window.reset();
        m_store.reset();
        m_store = std::make_unique<Store>();
        open(at(u"from"_s));
        QVERIFY(view()->isVisible());
        QCOMPARE(items(0), QStringList{u"a.txt"_s});
        QCOMPARE(items(1), QStringList{u"d.txt"_s});
        QCOMPARE(shelf()->sections().at(1).name, u"Later"_s);
        QTRY_VERIFY(shelf()->fact(path(u"from/a.txt"_s)).exists);
    }

    void theButtonShowsWhatIsThere() {
        ShelfPeek *peek = m_window->shelfPeek();
        IconButton *button = m_window->toolbar()->buttonFor(u"view.shelf"_s);
        QVERIFY(button->isVisible());
        const QPointF middle = QRectF(button->rect()).center();
        const auto enter = [&] {
            QEnterEvent event(middle, middle, button->mapToGlobal(middle));
            QCoreApplication::sendEvent(button, &event);
        };
        const auto leave = [](QWidget *widget) {
            QEvent event(QEvent::Leave);
            QCoreApplication::sendEvent(widget, &event);
        };
        // Nothing is there, so nothing opens.
        enter();
        QTest::qWait(400);
        QVERIFY(!peek->isOpen());
        // Files that are dropped on the button are on the shelf.
        QVERIFY(drop(button, middle.toPoint(), {path(u"from/a.txt"_s)}));
        QCOMPARE(items(), QStringList{u"a.txt"_s});
        QVERIFY(peek->isOpen());
        const int small = peek->height();
        shelf()->put({path(u"from/b.txt"_s), path(u"from/c.txt"_s)}, {});
        QVERIFY(peek->height() > small);
        leave(button);
        QTRY_VERIFY(!peek->isOpen());
        enter();
        QTRY_VERIFY(peek->isOpen());
        // A click shows the panel instead.
        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(view()->isVisible() && !peek->isOpen());
        enter();
        QTest::qWait(400);
        QVERIFY(!peek->isOpen());
    }

    void quickViewGoesThroughTheShelf() {
        shelf()->put({path(u"from/a.txt"_s), path(u"other/d.txt"_s)}, {});
        run("shelf.focus");
        const QString before = current();
        key(Qt::Key_Space);
        QuickView *quick = nullptr;
        QTRY_VERIFY((quick = m_window->findChild<QuickView *>()) && quick->shown());
        QTRY_COMPARE(quick->shown()->text, u"a"_s);
        key(Qt::Key_Right);
        QTRY_COMPARE(quick->shown()->text, u"d"_s);
        QCOMPARE(view()->cursor(), path(u"other/d.txt"_s));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!m_window->findChild<QuickView *>());
        QVERIFY(view()->hasFocus());
        QCOMPARE(current(), before);
    }

    void whileFilesAreDraggedThereIsAWayIn() {
        auto *edge = m_window->findChild<ShelfEdge *>();
        QVERIFY(edge->isHidden());
        // The window of the system hears of a drag first, and passes it on.
        QWindow *window = m_window->windowHandle();
        const auto actions = Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
        const auto drag = [&](const QMimeData *data, const QPoint &point) {
            QDragEnterEvent comes(Place(point), actions, data, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &comes);
            QDragMoveEvent moves(Place(point), actions, data, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &moves);
            return moves.isAccepted();
        };
        const auto end = [&] {
            QDragLeaveEvent event;
            QCoreApplication::sendEvent(window, &event);
        };
        const QPoint files = list()->mapTo(m_window.get(), QPoint(px(100), px(300)));
        const std::unique_ptr<QMimeData> data(
            draggedFiles({path(u"from/a.txt"_s)}, DragFrom::Folder));
        drag(data.get(), files);
        QVERIFY(edge->isVisible());
        const QRect area = m_window->pane(0)->geometry() | m_window->pane(1)->geometry();
        QTRY_VERIFY(area.contains(edge->geometry()) &&
                    area.right() - edge->geometry().right() == px(8));
        const int narrow = edge->width();
        end();
        QTRY_VERIFY(edge->isHidden());

        // It opens under the pointer and takes the files, which stay in their folder.
        drag(data.get(), files);
        QTRY_VERIFY(area.right() - edge->geometry().right() == px(8));
        const QPoint middle = edge->geometry().center();
        QDragMoveEvent moves(Place(middle), actions, data.get(), Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &moves);
        QVERIFY(moves.isAccepted());
        QCOMPARE(moves.dropAction(), Qt::CopyAction);
        QTRY_VERIFY(edge->width() > 2 * narrow);
        QDropEvent drops(QPointF(middle), actions, data.get(), Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &drops);
        QCOMPARE(drops.dropAction(), Qt::CopyAction);
        QCOMPARE(items(), QStringList{u"a.txt"_s});
        QVERIFY(said().contains(u"a.txt"_s));
        QVERIFY(QFile::exists(QFile::decodeName(path(u"from/a.txt"_s))));
        QTRY_VERIFY(edge->isHidden());

        // Not for what comes from the Drop Zone, for a text, or when nobody wants it.
        const std::unique_ptr<QMimeData> own(
            draggedFiles({path(u"from/a.txt"_s)}, DragFrom::Shelf));
        drag(own.get(), files);
        QVERIFY(edge->isHidden());
        end();
        QMimeData text;
        text.setText(u"hello"_s);
        drag(&text, files);
        QVERIFY(edge->isHidden());
        end();
        run("view.shelf");
        drag(data.get(), files);
        QVERIFY(edge->isHidden());
        end();
        m_store->settings.shelfAtEdge = false;
        run("view.shelf");
        drag(data.get(), files);
        QVERIFY(edge->isHidden());
        end();
    }

    void aFolderOpensInThePane() {
        shelf()->put({path(u"other"_s)}, {});
        run("shelf.focus");
        key(Qt::Key_Return);
        QTRY_COMPARE(m_window->active()->folder(), path(u"other"_s));
        QVERIFY(list()->hasFocus());
    }
};

QTEST_MAIN(ShelfTest)
#include "shelf_test.moc"
