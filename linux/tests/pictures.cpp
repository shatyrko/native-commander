#include "dialog.h"
#include "main_window.h"
#include "menu.h"
#include "quick_view.h"
#include "theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>
#include <functional>

using namespace Qt::StringLiterals;

/// Draws the window in many states into picture files, to look at the design without using the
/// screen:
///   QT_QPA_PLATFORM=offscreen build/pictures FOLDER_TO_SHOW FOLDER_FOR_PICTURES [NAME ...]
int main(int argc, char *argv[]) {
    QTemporaryDir home;
    qputenv("NATIVE_COMMANDER_HOME", QFile::encodeName(home.path()));
    const QApplication app(argc, argv);
    const QStringList arguments = QApplication::arguments();
    if (arguments.size() < 3) {
        std::fprintf(stderr, "pictures FOLDER_TO_SHOW FOLDER_FOR_PICTURES [NAME ...]\n");
        return 2;
    }
    const QString folder = QDir(arguments.at(1)).absolutePath();
    const QDir pictures(arguments.at(2));
    const QStringList wanted = arguments.sliced(3);

    Store store;
    store.settings.mode = Theme::Mode::Dark;
    store.applyLooks();
    MainWindow window(store);
    window.show();
    window.start(QFile::encodeName(folder), QFile::encodeName(QDir::cleanPath(folder + "/.."_L1)));
    const auto wait = [&] {
        while (window.pane(0)->isReading() || window.pane(1)->isReading())
            QTest::qWait(5);
        QTest::qWait(60);
    };
    wait();

    const auto picture = [&](const QString &name, const std::function<void()> &prepare) {
        if (!wanted.isEmpty() && !wanted.contains(name))
            return;
        prepare();
        wait();
        QPixmap all = window.grab();
        // Menus are windows of their own.
        for (QWidget *menu : QApplication::topLevelWidgets()) {
            if (!qobject_cast<QMenu *>(menu) || !menu->isVisible())
                continue;
            QPainter(&all).drawPixmap(window.mapFromGlobal(menu->pos()), menu->grab());
        }
        all.save(pictures.filePath(name + ".png"_L1));
        while (QWidget *popup = QApplication::activePopupWidget())
            popup->close();
        for (auto *dialog : window.findChildren<Dialog *>())
            dialog->done();
        QTest::qWait(1);
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QTest::keyClick(window.focusWidget(), static_cast<Qt::Key>(code), modifiers);
    };

    picture(u"window"_s, [&] {
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        wait();
    });
    picture(u"marks"_s, [&] {
        for (int i = 0; i < 9; ++i)
            key(i % 3 == 0 ? Qt::Key_Down : Qt::Key_Insert);
    });
    picture(u"menu"_s, [&] {
        const QPoint where = window.list()->mapToGlobal(QPoint(px(160), px(260)));
        emit window.list()->menuWanted(where, true);
    });
    picture(u"menu-app"_s, [&] { window.commands().run(u"app.menu"_s); });
    picture(u"palette"_s, [&] { window.commands().run(u"app.palette"_s); });
    if (QWidget *focus = window.focusWidget())
        QTest::keyClick(focus, Qt::Key_Escape);
    picture(u"go"_s, [&] { window.commands().run(u"go.folder"_s); });
    if (QWidget *focus = window.focusWidget())
        QTest::keyClick(focus, Qt::Key_Escape);
    for (const QString &name : QDir(folder).entryList(QDir::Files)) {
        picture(u"view-"_s + name, [&] {
            window.list()->setCursorPath(QFile::encodeName(name));
            window.commands().run(u"file.view"_s);
            QTest::qWait(700);
        });
        for (auto *view : window.findChildren<QuickView *>())
            view->done();
        QTest::qWait(200);
    }
    for (int page = 0; page < 5; ++page)
        picture(u"settings-%1"_s.arg(page), [&] {
            window.commands().run(u"app.settings"_s);
            for (int i = 0; i < page; ++i)
                key(Qt::Key_Down);
        });
    picture(u"dialog"_s, [&] { window.commands().run(u"mark.pattern"_s); });
    picture(u"rename"_s, [&] { window.list()->startRename(); });
    key(Qt::Key_Escape);
    picture(u"tabs"_s, [&] {
        window.active()->newTab("/usr");
        wait();
        window.active()->newTab("/");
    });
    picture(u"pending"_s, [&] {
        window.other()->list()->setExpected({{u"holiday"_s, true, 1},
                                             {u"IMG_0001.jpg"_s, false, 0.6},
                                             {u"IMG_0002.jpg"_s, false, 0}});
    });
    window.other()->list()->setExpected({});
    picture(u"painted"_s, [&] { Theme::the().setPaneStyle(Theme::PaneStyle::Painted); });
    picture(u"light"_s, [&] { Theme::the().setMode(Theme::Mode::Light); });
    picture(u"light-outline"_s, [&] { Theme::the().setPaneStyle(Theme::PaneStyle::Outline); });
    picture(u"one-pane"_s, [&] { window.setOnePane(true); });
    window.setOnePane(false);
    picture(u"narrow"_s, [&] { window.resize(700, 600); });
    picture(u"zoomed"_s, [&] {
        window.resize(1280, 800);
        window.setZoom(140);
    });
    window.setZoom(100);
    Theme::the().setMode(Theme::Mode::Dark);
    for (const QString &name : Theme::names())
        picture(u"theme-"_s + name, [&] { Theme::the().setName(name); });
    return 0;
}
