#pragma once

#include "apps.h"
#include "format.h"
#include "main_window.h"
#include "media_view.h"
#include "servers.h"
#include "theme.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

/// No test ever reaches the servers of the person.
class NoServers : public ServerSystem {
public:
    QList<ServerState> look(const QList<Server> &kept) override {
        QList<ServerState> states;
        for (const Server &server : kept)
            states.append({server, true, {}, {}});
        return states;
    }
    ServerConnection *connectTo(const QString &, QObject *) override {
        qFatal("This test does not connect anything");
    }
    Ejection disconnect(const QByteArray &, bool) override { return {}; }
};

/// No test ever starts a program of the person.
class PaintedApps : public AppSystem {
public:
    struct Opened {
        QByteArray app;
        QStringList words;
    };
    QList<App> apps;
    QList<Opened> opened;
    QByteArray usual;

    static App named(const QByteArray &id, const QString &name) {
        return {id, name, {}, {}, {name.toLower()}};
    }
    QList<App> appsFor(const QByteArray &) override {
        return apps.first(qMin<qsizetype>(2, apps.size()));
    }
    QList<App> all() override { return apps; }
    App forScheme(const QByteArray &) override {
        return apps.isEmpty() ? App() : apps.constFirst();
    }
    bool open(const App &app, const QList<QByteArray> &files, QString &) override {
        QStringList names;
        for (const QByteArray &file : files)
            names << QFile::decodeName(file);
        opened.append({app.id, names});
        return true;
    }
    bool start(const App &app, const QStringList &arguments) override {
        opened.append({app.id, app.command + arguments});
        return true;
    }
    bool makeUsual(const App &app, const QByteArray &, QString &) override {
        usual = app.id;
        return true;
    }
};

/// The window with small folders, used by keys and by the mouse as a person does it.
class WindowFixture : public QObject {
    Q_OBJECT

protected:
    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<QTemporaryDir> m_files;
    std::unique_ptr<Store> m_store;
    std::unique_ptr<MainWindow> m_window;
    PaintedApps *m_apps = nullptr;

    QString at(const QString &name) const { return m_files->filePath(name); }

    void write(const QString &name, int size = 1) const {
        QFile file(at(name));
        QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
        QCOMPARE(file.write(QByteArray(size, 'x')), size);
    }

    void open(const QString &left = {}, const QString &right = {}) {
        m_window = std::make_unique<MainWindow>(*m_store);
        m_window->resize(1200, 700);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_window->start(QFile::encodeName(left.isEmpty() ? m_files->path() : left),
                        QFile::encodeName(right.isEmpty() ? m_files->path() : right));
        ready();
    }

    void ready() const {
        QTRY_VERIFY(!m_window->pane(0)->isReading() && !m_window->pane(1)->isReading());
    }

    FileList *list() const { return m_window->list(); }

    QStringList names(const FileList *list) const {
        QStringList names;
        if (!list->listing())
            return {u"(nothing was read)"_s};
        for (size_t row = 0; row < list->listing()->count(); ++row)
            names << displayName(*list->listing()->row(row));
        return names;
    }
    QStringList names() const { return names(list()); }

    QString current() const { return QFile::decodeName(list()->cursorPath()); }

    QStringList chosen() const {
        QStringList chosen;
        for (const QByteArray &path : list()->chosenPaths())
            chosen << QFile::decodeName(path).sliced(m_files->path().size() + 1);
        chosen.sort();
        return chosen;
    }

    qulonglong marked() const { return list()->listing()->marks().count; }

    void key(int key, Qt::KeyboardModifiers modifiers = {}) const {
        QTest::keyClick(m_window->focusWidget() ? m_window->focusWidget() : m_window.get(),
                        static_cast<Qt::Key>(key), modifiers);
    }
    void type(const QString &text) const {
        for (const QChar letter : text)
            QTest::sendKeyEvent(QTest::Click, m_window->focusWidget(), Qt::Key_unknown, letter, {});
    }

    /// The middle of the name in the line of this entry.
    QPoint pointOf(const QString &name) const {
        const int line = static_cast<int>(names().indexOf(name)) + 1;
        const int height = px(34);
        return {px(120), px(6) + line * height + height / 2 - list()->verticalScrollBar()->value()};
    }

    QByteArray read(const QString &name) const {
        QFile file(at(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(not there)");
    }
    void fill(const QString &name, const QByteArray &contents, int age = 0) const {
        QDir(m_files->path()).mkpath(QFileInfo(name).path());
        QFile file(at(name));
        QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
        QCOMPARE(file.write(contents), contents.size());
        QVERIFY(file.flush());
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(-age),
                                 QFileDevice::FileModificationTime));
    }
    bool exists(const QString &name) const { return QFileInfo::exists(at(name)); }

    /// Two folders, `from` at the left and `to` at the right.
    void openTwo() {
        QDir(m_files->path()).mkpath(u"from"_s);
        QDir(m_files->path()).mkpath(u"to"_s);
        open(at(u"from"_s), at(u"to"_s));
    }
    template<typename T> T *dialog() const {
        for (T *one : m_window->findChildren<T *>())
            if (one->isVisible())
                return one;
        return nullptr;
    }
    void put(const QString &name) const {
        list()->setCursorPath(QFile::encodeName(name));
        QCOMPARE(current(), name);
    }
    void run(const char *command) const { m_window->commands().run(QLatin1StringView(command)); }
    bool quiet() const {
        Operations &operations = m_window->operations();
        if (operations.isAnythingRunning())
            return false;
        // A job can begin and end between two looks of the window. Now it knows what can be undone.
        operations.look();
        return !operations.isAnythingRunning();
    }

    void begin() {
        // Once: the program asks for the home folder only one time.
        static const QTemporaryDir person;
        qputenv("HOME", QFile::encodeName(person.path()));
        m_home = std::make_unique<QTemporaryDir>();
        m_files = std::make_unique<QTemporaryDir>();
        qputenv("NATIVE_COMMANDER_HOME", QFile::encodeName(m_home->path()));
        // The trash of the person must stay out of this.
        qputenv("XDG_DATA_HOME", QFile::encodeName(m_home->filePath(u"data"_s)));
        // Neither do the notes of the person belong to a test.
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_home->filePath(u"config"_s)));
        ServerSystem::set(std::make_unique<NoServers>());
        auto apps = std::make_unique<PaintedApps>();
        m_apps = apps.get();
        AppSystem::set(std::move(apps));
        // Nobody shall hear a test.
        MediaView::setSilent();
        m_store = std::make_unique<Store>();
        m_store->applyLooks();
    }

    void end() {
        m_window.reset();
        m_store.reset();
    }
};
