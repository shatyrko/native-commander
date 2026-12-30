#include "apps.h"
#include "checksums_dialog.h"
#include "comparison_dialog.h"
#include "conversion.h"
#include "copy_dialog.h"
#include "dialog.h"
#include "eject_dialog.h"
#include "file_drag.h"
#include "job_panel.h"
#include "layout_menu.h"
#include "main_window.h"
#include "media_view.h"
#include "menu.h"
#include "obsidian_dialog.h"
#include "palette.h"
#include "pdf_dialog.h"
#include "permissions_dialog.h"
#include "pictures_dialog.h"
#include "quick_view.h"
#include "search_bar.h"
#include "server_dialogs.h"
#include "servers.h"
#include "sheet_view.h"
#include "shelf_edge.h"
#include "shelf_panel.h"
#include "shrink_dialog.h"
#include "terminal_panel.h"
#include "theme.h"
#include "toolbar_editor.h"

#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QDragEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QPainter>
#include <QProcess>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>

#include <csignal>
#include <cstdio>
#include <functional>
#include <type_traits>

using namespace Qt::StringLiterals;

/// Newer versions of Qt want the finer place of a drag.
using Place = std::conditional_t<
    std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions, const QMimeData *,
                            Qt::MouseButtons, Qt::KeyboardModifiers>,
    QPointF, QPoint>;

/// One connected server, which is the folder that is shown, and two others.
class PaintedServers : public ServerSystem {
public:
    QByteArray root;

    QList<ServerState> look(const QList<Server> &kept) override {
        QList<ServerState> states;
        for (const Server &server : kept)
            states.append({server, true, states.isEmpty() ? root : QByteArray(),
                           states.isEmpty() ? root : QByteArray()});
        return states;
    }
    ServerConnection *connectTo(const QString &, QObject *) override {
        qFatal("The pictures do not connect anything");
    }
    Ejection disconnect(const QByteArray &, bool) override { return {}; }
};

/// Programs with invented icons.
class PaintedPrograms : public AppSystem {
public:
    static App painted(const char *id, const QString &name, const QString &about, QRgb color) {
        QPixmap icon(64, 64);
        icon.fill(Qt::transparent);
        QPainter painter(&icon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(color));
        painter.drawRoundedRect(4, 4, 56, 56, 14, 14);
        return {id, name, about, QIcon(icon), {name}};
    }
    QList<App> all() override {
        return {painted("discord.desktop", u"Discord"_s, u"Messages"_s, 0x5865F2),
                painted("gimp.desktop", u"GIMP"_s, u"Image Editor"_s, 0x8C7A5B),
                painted("signal.desktop", u"Signal"_s, u"Messages"_s, 0x3A76F0),
                painted("telegram.desktop", u"Telegram"_s, u"Messages"_s, 0x2AABEE)};
    }
    QList<App> appsFor(const QByteArray &) override {
        return {painted("firefox.desktop", u"Firefox"_s, u"Web Browser"_s, 0xFF7139),
                painted("zed.desktop", u"Zed"_s, u"Text Editor"_s, 0x4A6CF7)};
    }
    App forScheme(const QByteArray &) override {
        return painted("thunderbird.desktop", u"Thunderbird"_s, u"Mail"_s, 0x1F6FD0);
    }
};

/// Draws the window in many states into picture files, to look at the design without using the
/// screen:
///   QT_QPA_PLATFORM=offscreen build/pictures FOLDER_TO_SHOW FOLDER_FOR_PICTURES [NAME ...]
int main(int argc, char *argv[]) {
    QTemporaryDir home;
    qputenv("NATIVE_COMMANDER_HOME", QFile::encodeName(home.path()));
    qputenv("XDG_DATA_HOME", QFile::encodeName(home.filePath(u"data"_s)));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.filePath(u"config"_s)));
    // Pictures are shown to others, so nothing of the real home folder may be in them.
    const QTemporaryDir person;
    for (const char *name : {"Desktop", "Documents", "Downloads", "Music", "Pictures"})
        QDir(person.path()).mkdir(QLatin1StringView(name));
    qputenv("HOME", QFile::encodeName(person.path()));
    const QApplication app(argc, argv);
    const QStringList arguments = QApplication::arguments();
    if (arguments.size() < 3) {
        std::fprintf(stderr, "pictures FOLDER_TO_SHOW FOLDER_FOR_PICTURES [NAME ...]\n");
        return 2;
    }
    const QString folder = QDir(arguments.at(1)).absolutePath();
    const QDir pictures(arguments.at(2));
    const QStringList wanted = arguments.sliced(3);

    auto system = std::make_unique<PaintedServers>();
    PaintedServers *servers = system.get();
    ServerSystem::set(std::move(system));
    AppSystem::set(std::make_unique<PaintedPrograms>());
    MediaView::setSilent();
    Store store;
    store.settings.mode = Theme::Mode::Dark;
    store.applyLooks();
    MainWindow window(store);
    window.show();
    window.start(QFile::encodeName(folder), QFile::encodeName(QDir::cleanPath(folder + "/.."_L1)));
    const auto wait = [&] {
        for (int i = 0; i < window.paneCount(); ++i)
            while (window.pane(i)->isReading())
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
    const auto search = [&](const QString &name, const QString &contents,
                            const std::function<void(SearchQuery &)> &narrow = {}) {
        window.active()->startSearch(!contents.isEmpty());
        SearchBar *bar = window.active()->searchBar();
        SearchQuery query = bar->query();
        query.name = name;
        query.contents = contents;
        if (narrow)
            narrow(query);
        bar->setQuery(query);
        emit bar->queryChanged(false);
        QTest::qWait(400);
    };
    window.active()->open(QFile::encodeName(folder));
    wait();
    picture(u"search-empty"_s, [&] { window.active()->startSearch(false); });
    picture(u"search"_s, [&] { search(u"list"_s, {}); });
    picture(u"search-text"_s, [&] {
        search({}, u"scroll"_s);
        window.list()->setFocus();
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_Insert);
    });
    picture(u"search-chips"_s, [&] {
        search(u"li"_s, {}, [](SearchQuery &query) {
            query.kinds = SearchQuery::Kinds::Files;
            query.changed = SearchQuery::Changed::Month;
            query.size = SearchQuery::Size::Small;
            query.hidden = true;
            query.caseSensitive = true;
        });
    });
    picture(u"search-wrong"_s,
            [&] { search(u"(li"_s, {}, [](SearchQuery &query) { query.regex = true; }); });
    picture(u"search-nothing"_s, [&] { search(u"no such file"_s, {}); });
    window.active()->closeSearch();
    store.settings.workspaces = {{u"Photos and backup"_s, window.view(false)},
                                 {u"Work"_s, window.view(false)}};
    picture(u"layouts"_s, [&] { window.commands().run(u"view.layouts"_s); });
    for (auto *menu : window.findChildren<LayoutMenu *>())
        menu->done();
    picture(u"three-panes"_s, [&] {
        window.addPane();
        window.pane(1)->setTint(QColor(0x2E9E5B));
        window.pane(2)->setTint(QColor(0xE0458B));
    });
    picture(u"four-panes"_s, [&] {
        window.startView(Arrangement(Qt::Horizontal, {1, 3}));
        for (int i = 0; i < 4; ++i)
            window.pane(i)->open(QFile::encodeName(folder));
        window.activate(2);
        window.activate(0);
    });
    window.startView(Arrangement());
    window.pane(0)->open(QFile::encodeName(folder));
    window.pane(1)->open(QFile::encodeName(QDir::cleanPath(folder + "/.."_L1)));
    wait();
    // With a folder of photos these two say more.
    picture(u"grid"_s, [&] {
        window.commands().run(u"view.grid"_s);
        key(Qt::Key_Right);
        key(Qt::Key_Right);
        key(Qt::Key_Right);
        key(Qt::Key_Insert);
        QTest::qWait(1500);
    });
    picture(u"grid-large"_s, [&] {
        window.setOnePane(true);
        window.list()->setTileSide(260);
        QTest::qWait(1500);
    });
    picture(u"columns"_s, [&] {
        window.commands().run(u"view.columns"_s);
        QTest::qWait(1500);
    });
    window.setOnePane(false);
    window.commands().run(u"view.list"_s);
    picture(u"preview"_s, [&] {
        window.setPreviewShown(true);
        key(Qt::Key_Down);
        QTest::qWait(1500);
    });
    window.setPreviewShown(false);
    picture(u"inspector"_s, [&] {
        window.commands().run(u"view.inspector"_s);
        key(Qt::Key_Down);
        QTest::qWait(1500);
    });
    store.settings.inspectorShown = false;
    // Copying, in folders of its own.
    const QTemporaryDir own;
    const auto put = [&own](const QString &name, qint64 size, int age) {
        QDir(own.path()).mkpath(QFileInfo(name).path());
        QFile file(own.filePath(name));
        if (file.open(QIODevice::WriteOnly) && file.resize(size))
            file.setFileTime(QDateTime::currentDateTime().addSecs(-age),
                             QFileDevice::FileModificationTime);
    };
    for (int i = 1; i <= 9; ++i)
        put(u"Photos/IMG_000%1.jpg"_s.arg(i), 2'400'000 + i * 81'000, 86400 * i);
    put(u"Photos/holiday/beach.jpg"_s, 3'100'000, 9000);
    put(u"Photos/notes.txt"_s, 1800, 60);
    put(u"Backup/IMG_0002.jpg"_s, 1'900'000, 86400 * 40);
    put(u"Backup/IMG_0005.jpg"_s, 2'805'000, 3600);
    put(u"Backup/notes.txt"_s, 900, 86400 * 3);
    put(u"Backup/holiday/city.jpg"_s, 2'000'000, 9000);
    {
        QFile film(own.filePath(u"Photos/film.mkv"_s));
        if (film.open(QIODevice::WriteOnly))
            film.write(QByteArray(200 << 20, 'x'));
    }
    // What a folder says about itself.
    const QTemporaryDir projects;
    const auto place = [&](const QString &name, qint64 megabytes, int age) {
        const QString path = projects.filePath(name);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.resize(megabytes * 1'000'000 + 34'000))
            file.setFileTime(QDateTime::currentDateTime().addSecs(-age),
                             QFileDevice::FileModificationTime);
    };
    place(u"Boats/film/regatta.mkv"_s, 3400, 86400 * 12);
    place(u"Boats/film/harbour in the morning.mp4"_s, 1250, 86400 * 11);
    for (int i = 1; i <= 40; ++i)
        place(u"Boats/photos/2026/IMG_%1.jpg"_s.arg(1200 + i), 28 + i % 7, 86400 * 9 + i * 60);
    place(u"Boats/photos/poster.psd"_s, 640, 4000);
    for (int i = 1; i <= 12; ++i)
        place(u"Boats/music/%1 Song of the Sea.flac"_s.arg(i), 31, 86400 * 30);
    place(u"Boats/letters/invitation.docx"_s, 1, 700);
    place(u"Boats/letters/harbour master.pdf"_s, 14, 86400);
    place(u"Boats/website/index.html"_s, 0, 90);
    place(u"Boats/website/assets/bundle.js"_s, 9, 200);
    place(u"Boats/backup.tar.zst"_s, 820, 86400 * 5);
    place(u"Boats/tools/converter.so"_s, 55, 86400 * 50);
    place(u"Boats/scans.raw3"_s, 210, 86400 * 60);
    place(u"Boats/plan.xlsx"_s, 0, 86400 * 2);
    place(u"Cars/one.jpg"_s, 2, 60);
    {
        QFile readme(projects.filePath(u"Boats/README.md"_s));
        if (readme.open(QIODevice::WriteOnly))
            readme.write("# Regatta 2026\n\nEverything for the **summer regatta**: films, photos "
                         "and the letters to the harbour.\n\n- `film` is cut, the sound is still "
                         "missing\n- the poster goes to print on Friday\n\n```sh\n./tools/convert "
                         "film/regatta.mkv --size 1080 --to website/assets\n```\n");
    }
    window.pane(0)->open(QFile::encodeName(projects.path()), "Boats");
    window.activate(0);
    wait();
    for (const auto &[name, mode] : {std::pair(u"folder"_s, Theme::Mode::Dark),
                                     std::pair(u"folder-light"_s, Theme::Mode::Light)}) {
        Theme::the().setMode(mode);
        picture(name, [&] {
            window.commands().run(u"file.view"_s);
            QTest::qWait(900);
        });
        for (auto *view : window.findChildren<QuickView *>())
            view->done();
        QTest::qWait(200);
    }
    Theme::the().setMode(Theme::Mode::Dark);
    window.pane(0)->open(QFile::encodeName(projects.filePath(u"Boats"_s)));
    wait();
    picture(u"readme"_s, [&] {
        window.commands().run(u"file.sizes"_s);
        QTest::qWait(300);
    });
    for (const auto &[name, mode] : {std::pair(u"edit-page"_s, Theme::Mode::Dark),
                                     std::pair(u"edit-page-light"_s, Theme::Mode::Light)}) {
        Theme::the().setMode(mode);
        window.pane(0)->list()->setCursorPath("README.md");
        QuickView *view = nullptr;
        picture(name, [&] {
            window.commands().run(u"file.editHere"_s);
            QTest::qWait(900);
            view = window.findChild<QuickView *>();
            for (int i = 0; i < 2; ++i)
                QTest::keyClick(window.focusWidget(), Qt::Key_Down);
            QTest::keyClicks(window.focusWidget(), u"Nearly "_s);
            QTest::qWait(100);
        });
        picture(name + u"-question"_s, [&] {
            if (view)
                view->done();
        });
        for (auto *dialog : window.findChildren<Dialog *>())
            dialog->done();
        if (view) {
            view->panel()->view()->endEditing();
            view->done();
        }
        QTest::qWait(300);
    }
    Theme::the().setMode(Theme::Mode::Dark);
    window.pane(0)->open(QFile::encodeName(projects.path()), "Boats");
    wait();
    picture(u"folder-beside"_s, [&] {
        window.commands().run(u"view.inspector"_s);
        window.setPreviewShown(true);
        QTest::qWait(900);
    });
    window.setPreviewShown(false);
    store.settings.inspectorShown = true;
    window.commands().run(u"view.inspector"_s);
    window.pane(0)->open(QFile::encodeName(own.filePath(u"Photos"_s)));
    window.pane(1)->open(QFile::encodeName(own.filePath(u"Backup"_s)));
    window.activate(0);
    wait();
    key(Qt::Key_A, Qt::ControlModifier);
    picture(u"copy"_s, [&] {
        key(Qt::Key_F5);
        QTest::qWait(300);
    });
    picture(u"copy-options"_s, [&] {
        window.list()->changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        window.pane(0)->open(QFile::encodeName(own.path()));
        wait();
        window.list()->setCursorPath("Backup");
        window.commands().run(u"file.copyHere"_s);
        QTest::qWait(300);
        for (auto *button : window.findChildren<Button *>())
            if (button->text() == u"Options"_s)
                emit button->clicked();
        for (auto *one : window.findChildren<CopyDialog *>()) {
            auto *leaveOut = one->findChildren<Switch *>().at(1);
            leaveOut->setOn(true);
            emit leaveOut->toggled(true);
        }
        QTest::qWait(500);
    });
    window.pane(0)->open(QFile::encodeName(own.filePath(u"Photos"_s)));
    wait();
    key(Qt::Key_A, Qt::ControlModifier);
    picture(u"taken"_s, [&] {
        key(Qt::Key_F5);
        QTest::qWait(300);
        key(Qt::Key_F5);
        key(Qt::Key_R);
    });
    picture(u"jobs"_s, [&] {
        store.settings.askBeforeCopy = false;
        // Small files take long enough to be seen on their way.
        QDir().mkpath(own.filePath(u"Photos/letters"_s));
        for (int i = 0; i < 200'000; ++i) {
            QFile letter(own.filePath(u"Photos/letters/%1.txt"_s.arg(i)));
            if (letter.open(QIODevice::WriteOnly))
                letter.write(QByteArray(i % 7 * 400 + 200, 'x'));
        }
        wait();
        window.list()->changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        for (int i = 0; i < 100 && window.list()->cursorPath() != "letters"; ++i) {
            window.list()->setCursorPath("letters");
            QTest::qWait(50);
        }
        key(Qt::Key_F5);
        for (int i = 0; i < 100 && window.operations().jobs().isEmpty(); ++i)
            QTest::qWait(5);
        if (window.operations().jobs().isEmpty())
            return;
        for (int i = 0; i < 2000; ++i) {
            const Operations::Job job = window.operations().jobs().last();
            if (job.isOver() || job.share().value_or(0) > 0.7)
                break;
            QTest::qWait(5);
        }
        window.operations().pause(window.operations().jobs().last().id);
        QTest::qWait(200);
        window.commands().run(u"view.jobs"_s);
    });
    for (const Operations::Job &job : QList(window.operations().jobs()))
        window.operations().cancel(job.id);
    QTest::qWait(300);
    for (auto *panel : window.findChildren<JobPanel *>())
        panel->done();
    picture(u"trash"_s, [&] {
        window.list()->setCursorPath("notes.txt");
        key(Qt::Key_Delete);
    });
    picture(u"notice"_s, [&] {
        window.list()->setCursorPath("notes.txt");
        store.settings.askBeforeTrash = false;
        key(Qt::Key_Delete);
        QTest::qWait(400);
    });
    // Archives, also a locked one.
    const auto pack = [&](const QString &name, const QString &password) {
        Operations::PackOrder order;
        for (const QFileInfo &one :
             QDir(folder).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot))
            order.sources.append(QFile::encodeName(one.filePath()));
        order.folder = QFile::encodeName(own.path());
        order.name = name.toUtf8();
        order.password = password;
        window.operations().pack(order);
        while (!QFile::exists(own.filePath(name)))
            QTest::qWait(20);
        QTest::qWait(300);
    };
    pack(u"Summer.zip"_s, {});
    pack(u"Private.zip"_s, u"secret"_s);
    store.settings.askBeforeCopy = true;
    window.pane(0)->open(QFile::encodeName(own.path()));
    window.pane(1)->open(QFile::encodeName(own.filePath(u"Backup"_s)));
    wait();
    picture(u"archive-create"_s, [&] {
        window.list()->setCursorPath("Photos");
        window.commands().run(u"archive.create"_s);
    });
    picture(u"archive-menu"_s, [&] {
        window.list()->setCursorPath("Summer.zip");
        const QPoint where = window.list()->mapToGlobal(QPoint(px(160), px(120)));
        emit window.list()->menuWanted(where, true);
    });
    picture(u"archive-extract"_s, [&] {
        window.commands().run(u"archive.extract"_s);
        QTest::qWait(300);
    });
    picture(u"archive"_s, [&] {
        window.pane(0)->open(QFile::encodeName(own.filePath(u"Summer.zip"_s)));
        wait();
        key(Qt::Key_Down);
        window.setPreviewShown(true);
        QTest::qWait(1000);
    });
    window.setPreviewShown(false);
    picture(u"archive-grid"_s, [&] {
        window.commands().run(u"view.grid"_s);
        QTest::qWait(1500);
    });
    window.commands().run(u"view.list"_s);
    window.pane(0)->open(QFile::encodeName(own.filePath(u"Private.zip"_s)));
    wait();
    key(Qt::Key_A, Qt::ControlModifier);
    picture(u"archive-locked"_s, [&] {
        key(Qt::Key_F5);
        QTest::qWait(300);
        key(Qt::Key_F5);
        QTest::qWait(100);
    });
    picture(u"archive-locked-view"_s, [&] {
        window.list()->changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
        window.setPreviewShown(true);
        window.list()->setCursorPath("notes.txt");
        QTest::qWait(500);
    });
    window.setPreviewShown(false);
    window.pane(0)->open(QFile::encodeName(folder));
    window.pane(1)->open(QFile::encodeName(folder));
    wait();

    // The same shell on every computer, and nothing of the person in its prompt.
    const QString shell = home.filePath(u"shell"_s);
    {
        QFile file(shell);
        if (file.open(QIODevice::WriteOnly))
            file.write("#!/bin/sh\nunset ENV\nPS1='\033[1;34m\\W\033[0m \033[32m❯\033[0m ' "
                       "exec bash --norc -i\n");
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    store.settings.terminalShell = shell;
    const auto run = [&](const QByteArray &command) {
        TerminalView *view = window.terminal()->current();
        for (const char letter : command)
            QTest::sendKeyEvent(QTest::Click, view, Qt::Key_unknown, QChar(QLatin1Char(letter)),
                                {});
        QTest::keyClick(view, Qt::Key_Return);
        QTest::qWait(500);
    };
    picture(u"terminal"_s, [&] {
        window.commands().run(u"terminal.toggle"_s);
        QTest::qWait(500);
        run("ls --color=always");
        run("clear; ls --color=always -l | head -7");
    });
    picture(u"terminal-colors"_s, [&] {
        window.commands().run(u"terminal.large"_s);
        const QString page = home.filePath(u"page"_s);
        QFile file(page);
        if (file.open(QIODevice::WriteOnly)) {
            for (int row = 0; row < 4; ++row) {
                for (int color = 0; color < 8; ++color)
                    file.write(
                        "\033["_ba +
                        QByteArray::number((row > 1 ? 90 : 30) + color + (row % 2 ? 10 : 0)) +
                        "m colour " + QByteArray::number(color) + " \033[0m ");
                file.write("\n");
            }
            file.write(
                "\n\033[1mbold\033[0m \033[3mitalic\033[0m \033[2mdim\033[0m \033[4msingle\033[0m "
                "\033[4:2mdouble\033[0m \033[4:3;58;5;196mcurly\033[0m \033[4:4mdotted\033[0m "
                "\033[4:5mdashed\033[0m \033[9mstruck out\033[0m \033[7minverse\033[0m\n\n");
            file.write("┌──┬──┐ ╔══╦══╗ ╓──╥──╖ ╒══╤══╕ ┏━━┳━━┓ ╭──╮ ┍━┑ ┎─┒ ╺━╸ ╶─╴\n"
                       "│  │  │ ║  ║  ║ ║  ║  ║ │  │  │ ┃  ┃  ┃ │  │ │ │ ┃ ┃\n"
                       "├──┼──┤ ╠══╬══╣ ╟──╫──╢ ╞══╪══╡ ┣━━╋━━┫ │  │ ├─┤ ┠─┨ ╽ ╿\n"
                       "│  │  │ ║  ║  ║ ║  ║  ║ │  │  │ ┃  ┃  ┃ │  │ │ │ ┃ ┃\n"
                       "└──┴──┘ ╚══╩══╝ ╙──╨──╜ ╘══╧══╛ ┗━━┻━━┛ ╰──╯ ┕━┙ ┖─┚\n\n"
                       "▁▂▃▄▅▆▇█ ▏▎▍▌▋▊▉█ ▖▗▘▙▚▛▜▝▞▟ ░░▒▒▓▓██ ▀▄▀▄ ▐▌▐▌\n\n"
                       "Ukrainian ґєії, Greek αβγ, 你好世界, 한국어, é e\xcc\x81, 🚀 😀 "
                       "👨‍👩‍👧 → ⇒ ✓ ✗ \n");
            for (int color = 16; color < 256; ++color)
                file.write("\033[48;5;"_ba + QByteArray::number(color) + "m " +
                           ((color - 15) % 60 == 0 ? "\033[0m\n"_ba : ""_ba));
        }
        file.close();
        run("clear; cat " + QFile::encodeName(page));
    });
    picture(u"terminal-link"_s, [&] {
        window.commands().run(u"terminal.large"_s);
        run("clear; ls; echo 'see https://example.org/a/long/address for more'");
        TerminalView *view = window.terminal()->current();
        const QStringList lines = view->text().split(u'\n');
        for (int row = static_cast<int>(lines.size()) - 1; row >= 0; --row) {
            if (!lines.at(row).startsWith(u"see https"_s))
                continue;
            const QPointF at(px(10) + 20 * view->cellSize().width(),
                             (row + 0.5) * view->cellSize().height());
            QMouseEvent move(QEvent::MouseMove, at, view->viewport()->mapToGlobal(at), Qt::NoButton,
                             Qt::NoButton, Qt::ControlModifier);
            QCoreApplication::sendEvent(view->viewport(), &move);
            break;
        }
        QTest::qWait(200);
    });
    picture(u"terminal-search"_s, [&] {
        window.commands().run(u"terminal.large"_s);
        run("clear; ls -l");
        window.terminal()->startSearch();
        QTest::keyClicks(window.focusWidget(), u"jpg"_s);
        QTest::qWait(100);
    });
    picture(u"terminal-light"_s, [&] {
        Theme::the().setMode(Theme::Mode::Light);
        run("clear; cat " + QFile::encodeName(home.filePath(u"page"_s)) + " | head -7");
    });
    picture(u"terminal-painted"_s, [&] { Theme::the().setPaneStyle(Theme::PaneStyle::Painted); });
    Theme::the().setPaneStyle(Theme::PaneStyle::Outline);
    Theme::the().setMode(Theme::Mode::Dark);
    picture(u"terminal-settings"_s, [&] {
        window.commands().run(u"app.settings"_s);
        for (int i = 0; i < 3; ++i)
            key(Qt::Key_Down);
    });
    picture(u"keyset"_s, [&] { window.askForKeys(); });
    picture(u"keys-page"_s, [&] { window.commands().run(u"app.keys"_s); });
    if (window.isTerminalShown()) {
        window.terminal()->takeKeys();
        window.commands().run(u"terminal.toggle"_s);
        QTest::qWait(250);
    }
    picture(u"permissions"_s, [&] {
        window.list()->setCursorPath("Family");
        window.commands().run(u"file.permissions"_s);
        QTest::qWait(200);
        auto *shown = window.findChild<PermissionsDialog *>();
        QTest::mouseClick(shown->findChild<Switch *>(), Qt::LeftButton);
        QTest::mouseClick(shown->grid(), Qt::LeftButton, {}, shown->grid()->box(1, 1).center());
    });
    picture(u"permissions-many"_s, [&] {
        window.commands().run(u"mark.all"_s);
        window.commands().run(u"file.permissions"_s);
        QTest::qWait(200);
        window.commands().run(u"mark.none"_s);
    });
    picture(u"compare"_s, [&] {
        const QDir work(home.filePath(u"work"_s));
        const auto keep = [&](const QString &path, int size, int days) {
            work.mkpath(QFileInfo(path).path());
            QFile file(work.filePath(path));
            if (!file.open(QIODevice::WriteOnly))
                qFatal("cannot write");
            file.write(QByteArray(size, 'x'));
            file.flush();
            file.setFileTime(QDateTime({2028, 12, 20}, {14, 30}).addDays(-days),
                             QFileDevice::FileModificationTime);
        };
        for (const QString &side : {u"Photos/"_s, u"Backup/Photos/"_s}) {
            for (int i = 0; i < 40; ++i)
                keep(side + u"2027/IMG_%1.jpg"_s.arg(4000 + i), 2'400'000 + i * 1000, 300 + i);
            keep(side + u"notes.md"_s, 1200, side.startsWith(u"Photos"_s) ? 1 : 30);
            keep(side + u"list.txt"_s, 900, side.startsWith(u"Photos"_s) ? 60 : 2);
            keep(side + u"plan.ods"_s, side.startsWith(u"Photos"_s) ? 5100 : 5000, 9);
        }
        for (int i = 0; i < 12; ++i)
            keep(u"Photos/2028/Carpathians/IMG_%1.jpg"_s.arg(5000 + i), 3'100'000, 20);
        keep(u"Photos/2027/IMG_4100.jpg"_s, 2'300'000, 200);
        keep(u"Photos/2027/a very long name of a picture that somebody has sent in a letter.jpg"_s,
             700'000, 201);
        keep(u"Backup/Photos/2025/old/scan.tif"_s, 9'000'000, 900);
        keep(u"Backup/Photos/tmp.part"_s, 80, 40);
        window.pane(0)->open(QFile::encodeName(work.filePath(u"Photos"_s)));
        window.pane(1)->open(QFile::encodeName(work.filePath(u"Backup/Photos"_s)));
        wait();
        window.commands().run(u"file.compare"_s);
        QTest::qWait(400);
        auto *shown = window.findChild<ComparisonDialog *>();
        QTest::mouseClick(shown->mirror(), Qt::LeftButton);
        shown->list()->moveTo(5, false);
        shown->list()->moveTo(6, true);
        QTest::qWait(200);
    });
    picture(u"history"_s, [&] {
        window.commands().run(u"edit.history"_s);
        QTest::qWait(150);
    });
    picture(u"toolbar-page"_s, [&] {
        window.commands().run(u"view.toolbar"_s);
        QTest::qWait(200);
        window.findChild<ToolbarStrip *>()->setFocus();
    });
    picture(u"toolbar-drag"_s, [&] {
        window.commands().run(u"view.toolbar"_s);
        QTest::qWait(200);
        auto *strip = window.findChild<ToolbarStrip *>();
        const QPoint from = strip->rectOf(12).center();
        const QPoint to = strip->rectOf(5).center() + QPoint(8, 4);
        QTest::mousePress(strip, Qt::LeftButton, {}, from);
        for (const QPoint &point : {from - QPoint(30, 0), to}) {
            QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(strip->mapToGlobal(point)),
                             Qt::NoButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(strip, &move);
        }
    });
    picture(u"toolbar-own"_s, [&] {
        window.toolbar()->setItems(
            u"view.places go.back go.forward title space sort.name sort.size line edit.copyPath "
            "file.newFolder file.trash space filter app.menu"_s.split(u' '));
        window.toolbar()->takeKeys();
        QTest::keyClick(window.toolbar(), Qt::Key_Right);
    });
    window.toolbar()->setItems({});
    window.list()->setFocus();
    const auto photo = [&](const char *name) { return QFile::encodeName(folder) + '/' + name; };
    for (const bool over : {false, true}) {
        picture(over ? u"shelf-edge-over"_s : u"shelf-edge"_s, [&] {
            const std::unique_ptr<QMimeData> files(
                draggedFiles({photo("notes.txt")}, DragFrom::Folder));
            const auto drag = [&](const QPoint &at) {
                QDragMoveEvent event(Place(at), Qt::CopyAction, files.get(), Qt::LeftButton, {});
                QCoreApplication::sendEvent(window.windowHandle(), &event);
            };
            QDragEnterEvent comes(Place(500, 300), Qt::CopyAction, files.get(), Qt::LeftButton, {});
            QCoreApplication::sendEvent(window.windowHandle(), &comes);
            QTest::qWait(300);
            if (over)
                drag(window.findChild<ShelfEdge *>()->geometry().center());
            QTest::qWait(300);
        });
        QDragLeaveEvent ends;
        QCoreApplication::sendEvent(window.windowHandle(), &ends);
    }
    picture(u"shelf-empty"_s, [&] { window.commands().run(u"view.shelf"_s); });
    Shelf *shelf = window.shelf();
    picture(u"shelf"_s, [&] {
        shelf->put({photo("Coast, the long walk to the lighthouse in the rain.jpg"),
                    photo("Green hills.jpg"), photo("Lake at dawn.jpg"), photo("Family"),
                    photo("gone.txt")},
                   {0, -1});
        shelf->addSection(u"For the report"_s);
        shelf->put({photo("costs.csv"), photo("notes.txt")}, {1, -1});
        window.shelfPanel()->view()->setCursor(photo("Lake at dawn.jpg"));
        window.commands().run(u"shelf.focus"_s);
        QTest::qWait(900);
    });
    picture(u"shelf-light"_s, [&] {
        Theme::the().setMode(Theme::Mode::Light);
        window.list()->setFocus();
    });
    Theme::the().setMode(Theme::Mode::Dark);
    window.commands().run(u"view.shelf"_s);
    picture(u"shelf-peek"_s, [&] {
        IconButton *button = window.toolbar()->buttonFor(u"view.shelf"_s);
        const QPointF middle = QRectF(button->rect()).center();
        QEnterEvent enter(middle, middle, button->mapToGlobal(middle));
        QCoreApplication::sendEvent(button, &enter);
        QTest::qWait(600);
    });
    window.shelfPeek()->close();
    shelf->clear();
    window.places()->setDisks(
        {{"/", u"File System"_s, 212'000'000'000, 1'000'000'000'000, false},
         {QFile::encodeName(folder), u"STICK"_s, 11'000'000'000, 64'000'000'000, true},
         {"/run/media/card", u"CAMERA"_s, 1'200'000'000, 32'000'000'000, true}});
    window.places()->setEjecting("/run/media/card", true);
    const auto withServers = [&](const std::function<void()> &prepare) {
        servers->root = QFile::encodeName(folder);
        store.settings.servers = {{u"sftp://me@attic"_s, {}},
                                  {u"smb://nas/music"_s, {}},
                                  {u"davs://cloud.example/files"_s, u"Cloud"_s}};
        window.places()->setServers(servers->look(store.settings.servers));
        prepare();
        wait();
    };
    picture(u"servers"_s, [&] {
        withServers([&] {
            window.places()->setConnecting(store.settings.servers.at(1), true);
            window.places()->verticalScrollBar()->setValue(10'000);
        });
    });
    picture(u"server-connect"_s, [&] { window.commands().run(u"go.server"_s); });
    picture(u"server-problem"_s, [&] {
        new ConnectDialog(&window, {u"smb://nas/music"_s, {}},
                          u"The computer is there, but nothing on it answers to this kind of "
                          "address."_s);
    });
    picture(u"server-password"_s, [&] {
        PasswordQuestion question;
        question.user = u"me"_s;
        question.domain = u"WORKGROUP"_s;
        question.wantsUser = question.wantsDomain = question.canBeKept = question.canBeGuest = true;
        question.isAgain = true;
        new ServerPasswordDialog(&window, u"music on nas"_s, question);
    });
    picture(u"server-choice"_s, [&] {
        new ServerChoiceDialog(
            &window, u"attic"_s,
            u"Identity Verification Failed\nVerifying the identity of “attic” failed, this happens "
            u"when "
            "you log in to a computer the first time.\nThe identity sent by the remote computer is "
            "“SHA256:Zm9vYmFyYmF6cXV4Zm9vYmFyYmF6cXV4Zm9vYmFy”. If you want to be absolutely sure "
            "it "
            "is safe to continue, contact the system administrator."_s,
            {u"Log In Anyway"_s, u"Cancel Login"_s});
    });
    window.places()->setServers({});

    picture(u"eject"_s, [&] {
        const QPoint at = window.places()->ejectRectOf(QFile::encodeName(folder)).center();
        QTest::mouseMove(window.places()->viewport(), at);
        qint64 number = 0;
        QProcess player;
        player.setProgram(u"tail"_s);
        player.setArguments(
            {u"-f"_s, QDir(folder).entryInfoList(QDir::Files).constFirst().filePath()});
        player.setStandardOutputFile(QProcess::nullDevice());
        player.startDetached(&number);
        QProcess worker;
        worker.setWorkingDirectory(folder);
        worker.start(u"sleep"_s, {u"20"_s});
        worker.waitForStarted();
        auto *dialog = new EjectDialog(&window, u"STICK"_s, QFile::encodeName(folder));
        dialog->open();
        QTest::qWait(1'500);
        ::kill(static_cast<pid_t>(number), SIGTERM);
        worker.kill();
        worker.waitForFinished();
    });
    if (auto *dialog = window.findChild<EjectDialog *>())
        dialog->done();

    // Documents of other programs.
    const auto document = [&](const QString &name, const QByteArray &text) {
        QFile file(person.filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(text);
    };
    document(u"Harbour report.html"_s,
             "<h1>The harbour</h1><p>There are <b>two boats</b> in the harbour, and "
             "<a href='https://example.org'>one of them</a> is for sale.</p><h2>Boats</h2><table>"
             "<tr><th>Boat</th><th>Length</th><th>Built</th></tr>"
             "<tr><td>Seagull</td><td>12.5 m</td><td>1998</td></tr>"
             "<tr><td>Wind and Wave</td><td>9 m</td><td>2004</td></tr></table>"
             "<h2>What to do</h2><ul><li>Paint the pier</li><li>Mend the crane<ul><li>Order the "
             "rope</li></ul></li></ul><blockquote><p>The sea is calm today.</p></blockquote>"
             "<pre>ahoy --all boats</pre>");
    QByteArray sheets = "<office:document xmlns:office='o' xmlns:table='t' xmlns:text='x'>"
                        "<office:body><office:spreadsheet>";
    for (const char *name : {"Boats", "Crew", "Costs of the year"}) {
        sheets += QByteArray("<table:table table:name='") + name + "'>";
        for (int row = 0; row < 60; ++row) {
            const QByteArray number = QByteArray::number(row);
            const QList<QByteArray> cells =
                row == 0 ? QList<QByteArray>{"Name", "Port", "Length", "Built", "Price", "Notes"}
                         : QList<QByteArray>{"Boat " + number,
                                             row % 3 ? "Hamburg" : "Odesa",
                                             QByteArray::number(5 + row % 9) + ".5",
                                             QByteArray::number(1960 + row),
                                             QByteArray::number(12'000 + 731 * row),
                                             row % 4 ? "" : "Needs new paint before the summer"};
            sheets += "<table:table-row>";
            for (const QByteArray &cell : cells)
                sheets += "<table:table-cell><text:p>" + cell + "</text:p></table:table-cell>";
            sheets += "</table:table-row>";
        }
        sheets += "</table:table>";
    }
    document(u"Fleet.fods"_s, sheets + "</office:spreadsheet></office:body></office:document>");
    window.activate(0);
    window.pane(0)->open(QFile::encodeName(person.path()));
    wait();
    const auto view = [&](const char *name) {
        window.list()->setCursorPath(name);
        window.setPreviewShown(true);
        QTest::qWait(400);
    };
    picture(u"document"_s, [&] { view("Harbour report.html"); });
    picture(u"sheet"_s, [&] {
        view("Fleet.fods");
        auto *sheet = window.preview()->findChild<SheetView *>();
        QTest::mousePress(sheet->viewport(), Qt::LeftButton, {}, {px(160), px(100)});
        QMouseEvent move(QEvent::MouseMove, QPointF(px(300), px(190)), QPointF(px(300), px(190)),
                         Qt::LeftButton, Qt::LeftButton, {});
        QApplication::sendEvent(sheet->viewport(), &move);
    });
    window.setPreviewShown(false);
    picture(u"reading"_s, [&] {
        (new ReadingDialog(&window, u"Reading the Text"_s))
            ->setState(u"Contract of 1998.pdf"_s, 2, 3, 4, 12);
    });
    picture(u"languages"_s, [&] {
        new LanguagesDialog(&window, {u"deu"_s, u"eng"_s, u"ukr"_s, u"chi_sim"_s}, u"eng+ukr"_s);
    });
    picture(u"share"_s, [&] {
        window.list()->setCursorPath("Harbour report.html");
        window.commands().run(u"file.share"_s);
    });
    picture(u"open-with"_s, [&] { window.commands().run(u"file.openWith"_s); });
    if (auto *palette = window.findChild<Palette *>())
        palette->done();
    picture(u"convert"_s, [&] {
        QList<QByteArray> files;
        for (int i = 1; i <= 4; ++i) {
            const QString name = person.filePath(u"IMG_000%1.png"_s.arg(i));
            QImage(4000, 3000, QImage::Format_RGB32).save(name);
            files << QFile::encodeName(name);
        }
        (new PicturesDialog(&window, store.settings, files, QFile::encodeName(person.path()),
                            QFile::encodeName(folder)))
            ->openHere();
        wait();
        for (int i = 0; i < 40; ++i)
            QTest::qWait(50);
    });
    // The same for Quick View: `SHOW` names files, and each gets a picture "show-NAME". `LIGHT`
    // makes them light.
    if (qEnvironmentVariableIsSet("LIGHT"))
        Theme::the().setMode(Theme::Mode::Light);
    for (const QString &one : qEnvironmentVariable("SHOW").split(u':', Qt::SkipEmptyParts)) {
        const QFileInfo file(one);
        picture(u"show-"_s + file.fileName(), [&] {
            window.pane(0)->open(QFile::encodeName(file.absolutePath()));
            wait();
            window.list()->setCursorPath(QFile::encodeName(file.fileName()));
            key(Qt::Key_Space);
            QTest::qWait(1800);
        });
        for (auto *opened : window.findChildren<QuickView *>())
            opened->done();
        QTest::qWait(300);
        // And in the narrow place beside the panes.
        picture(u"beside-"_s + file.fileName(), [&] {
            window.pane(0)->open(QFile::encodeName(file.absolutePath()));
            wait();
            if (!window.preview() || !window.preview()->isVisible())
                window.commands().run(u"view.preview"_s);
            window.list()->setCursorPath(QFile::encodeName(file.fileName()));
            QTest::qWait(1800);
        });
    }
    // Real pages are more telling than empty ones: `PDF` names some files.
    const QStringList books = qEnvironmentVariable("PDF").split(u':', Qt::SkipEmptyParts);
    const auto openBooks = [&](qsizetype count) {
        PdfFiles files;
        for (const QString &book : books.first(qMin(count, books.size())))
            if (const auto file = PdfFile::open(QFile::encodeName(book)).file)
                files << file;
        auto *dialog = new PdfDialog(&window, store.settings, files, {},
                                     QFile::encodeName(person.path()), QFile::encodeName(folder));
        dialog->openHere();
        wait();
        QTest::qWait(1500);
        return dialog->view();
    };
    if (!books.isEmpty()) {
        picture(u"pdf"_s, [&] {
            PagesView *pages = openBooks(1);
            pages->moveTo(1, false);
            pages->turn(1);
            pages->moveTo(4, false);
            pages->moveTo(6, true);
            pages->switchIn();
            QTest::qWait(300);
        });
        picture(u"pdf-merge"_s, [&] { openBooks(3); });
        picture(u"pdf-shrink"_s, [&] {
            PdfFiles files{PdfFile::open(QFile::encodeName(books.constFirst())).file};
            auto *dialog =
                new ShrinkDialog(&window, store.settings, files, {},
                                 QFile::encodeName(person.path()), QFile::encodeName(folder));
            dialog->openHere();
            wait();
            QTest::qWait(2500);
        });
    }
    {
        QTemporaryDir downloads;
        const QDir inside(downloads.path());
        const auto save = [&](const QString &name, const QByteArray &contents) {
            QFile file(inside.filePath(name));
            if (file.open(QIODevice::WriteOnly))
                file.write(contents);
        };
        const auto sum = [](const QByteArray &contents) {
            return QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex();
        };
        const QByteArray image(3'000'000, 'a');
        const QStringList names{u"debian-13.2.0-amd64-netinst.iso"_s,
                                u"debian-13.2.0-amd64-DVD-1.iso"_s,
                                u"debian-13.2.0-arm64-netinst.iso"_s, u"copy of netinst.iso"_s};
        save(names.at(0), image);
        save(names.at(1), image + "b");
        save(names.at(3), image);
        QList<Checksums::Claim> claims;
        QList<QByteArray> files;
        for (const QString &name : names) {
            claims.append({name.toUtf8(), {NC_CHECKSUM_SHA256, QByteArray::fromHex(sum(image))}});
            files << QFile::encodeName(inside.filePath(name));
        }
        const QByteArray here = QFile::encodeName(downloads.path());
        const auto show = [&](ChecksumsDialog *dialog) {
            dialog->openHere();
            wait();
            QTest::qWait(400);
        };
        picture(u"checksums"_s, [&] {
            QGuiApplication::clipboard()->setText(QString::fromLatin1(sum(image)));
            show(new ChecksumsDialog(&window, {files.constFirst()}, here));
        });
        picture(u"checksums-files"_s, [&] {
            show(new ChecksumsDialog(&window, {files.at(0), files.at(1), files.at(3)}, here));
        });
        picture(u"checksums-list"_s,
                [&] { show(new ChecksumsDialog(&window, files, here, claims)); });
    }
    picture(u"obsidian"_s, [&] {
        new ObsidianDialog(&window, store.settings, {"/home/me/Notes", "/home/me/Work"}, 3, 1);
    });
    window.pane(0)->open(QFile::encodeName(folder));
    wait();

    picture(u"pending"_s, [&] {
        window.other()->list()->setExpected(
            {{"holiday", true, 1}, {"IMG_0001.jpg", false, 0.6}, {"IMG_0002.jpg", false, 0}});
    });
    window.other()->list()->setExpected({});
    picture(u"painted"_s, [&] { Theme::the().setPaneStyle(Theme::PaneStyle::Painted); });
    picture(u"light"_s, [&] { Theme::the().setMode(Theme::Mode::Light); });
    picture(u"light-outline"_s, [&] { Theme::the().setPaneStyle(Theme::PaneStyle::Outline); });
    picture(u"light-inspector"_s, [&] {
        Theme::the().setMode(Theme::Mode::Light);
        window.pane(0)->open(QFile::encodeName(folder));
        wait();
        window.activate(0);
        window.commands().run(u"view.inspector"_s);
        window.pane(1)->setView(FileList::View::Grid);
        window.list()->setCursorPath("Lake at dawn.jpg");
        QTest::qWait(1500);
    });
    window.pane(1)->setView(FileList::View::List);
    store.settings.inspectorShown = false;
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
