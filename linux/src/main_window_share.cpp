/// What the window does to give files to other programs and other people.

#include "main_window.h"

#include "apps.h"
#include "format.h"
#include "notice.h"
#include "palette.h"
#include "share.h"
#include "share_dialog.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>

using namespace Qt::StringLiterals;
using Way = Receiver::Way;

void MainWindow::addShareCommands() {
    const QString file = tr("File");
    const auto chosen = [this] {
        const Listing *listing = list()->listing();
        return listing && (list()->cursor() || listing->marks().count > 0);
    };
    m_commands
        .add(u"file.openWith"_s, file, tr("Open With…"), Icon::Go, {},
             [this] { showOpenWith(chosenFiles()); })
        .possible = [this] { return !chosenFiles().isEmpty() && !list()->isChoicePacked(); };
    // Without a key: the person will choose one.
    m_commands.add(u"file.share"_s, file, tr("Share…"), Icon::Share, {}, [this] { showShare(); })
        .possible = chosen;
}

void MainWindow::openWith(const App &app, const QList<QByteArray> &files, bool always) {
    QString problem;
    if (!AppSystem::the().open(app, files, problem)) {
        showProblem(this, tr("%1 could not be started").arg(app.name), problem);
        return;
    }
    if (!always)
        return;
    if (AppSystem::the().makeUsual(app, files.constFirst(), problem))
        m_notice->show(tr("%1 opens such files from now on").arg(app.name));
    else
        showProblem(this, tr("Could not keep this choice"), problem);
}

/// Every program can be found by typing; those for this kind of file stand at the top.
void MainWindow::showOpenWith(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    const QList<App> suited = AppSystem::the().appsFor(files.constFirst());
    QList<App> others = AppSystem::the().all();
    others.removeIf([&](const App &app) {
        return std::any_of(suited.cbegin(), suited.cend(),
                           [&](const App &one) { return one.id == app.id; });
    });
    const auto search = [this, suited, others, files](const QString &typed) {
        QList<std::pair<int, Found>> found;
        const auto add = [&](const App &app, int extra) {
            const int score = matchScore(typed, app.name);
            if (score == 0)
                return;
            Found one;
            one.title = app.name;
            one.note = extra == 2 ? tr("opens it now") : app.about;
            one.icon = Icon::File;
            one.picture = app.icon;
            one.run = [this, app, files] { openWith(app, files, false); };
            one.runOther = [this, app, files] { openWith(app, files, true); };
            // Without anything typed the order stays as it is.
            found.append({typed.isEmpty() ? 0 : score + extra, one});
        };
        for (qsizetype i = 0; i < suited.size(); ++i)
            add(suited.at(i), i == 0 ? 2 : 1);
        for (const App &app : others)
            add(app, 0);
        std::stable_sort(found.begin(), found.end(),
                         [](const auto &one, const auto &two) { return one.first > two.first; });
        QList<Found> all;
        for (const auto &[score, one] : found)
            all.append(one);
        return all;
    };
    const QString what = files.size() == 1 ? u"“%1”"_s.arg(readable(nameOf(files.constFirst())))
                                           : tr("%1 files").arg(formatCount(files.size()));
    (new Palette(this, tr("Open %1 with…   Shift+Enter: always").arg(what), search))->open();
}

void MainWindow::showShare() {
    const QList<QByteArray> paths = list()->chosenPaths();
    if (paths.isEmpty())
        return;
    const QList<QByteArray> files = chosenFiles();
    const bool isPacked = list()->isChoicePacked();
    const NcMarks marks = list()->listing()->marks();
    const auto row = list()->cursor() ? list()->listing()->entry(*list()->cursor()) : std::nullopt;
    QString what = paths.size() == 1 ? readable(nameOf(paths.constFirst()))
                                     : tr("%1 items").arg(formatCount(paths.size()));
    if (const quint64 bytes = marks.count > 0 ? marks.bytes : row && row->has_size ? row->size : 0)
        what += u"   ·   "_s + formatSize(bytes);
    auto *dialog = new ShareDialog(this, what);

    const bool isPicture = files.size() == 1 && !isPacked &&
                           !QImageReader::imageFormat(readable(files.constFirst())).isEmpty();
    if (isPicture)
        dialog->addWay(u'I', tr("Copy as Picture"), {}, Icon::Image, [this, files] {
            QImageReader reader(readable(files.constFirst()));
            reader.setAutoTransform(true);
            const QImage picture = reader.read();
            if (picture.isNull()) {
                showProblem(this, tr("The picture could not be read"), reader.errorString());
                return;
            }
            QGuiApplication::clipboard()->setImage(picture);
            m_notice->show(tr("The picture is on the clipboard"));
        });
    if (!files.isEmpty())
        dialog->addWay(u'T', tr("Copy as Text"),
                       isPicture ? tr("the letters in the picture") : QString(), Icon::Text,
                       [this, files] { copyTextOf(files); });
    dialog->addWay(u'F', paths.size() == 1 ? tr("Copy as File") : tr("Copy as Files"), {},
                   Icon::Copy, [this, paths, isPacked] { putOnClipboard(paths, false, isPacked); });
    dialog->addWay(u'P', tr("Copy Path"), {}, Icon::Link, [this, paths] {
        QStringList texts;
        for (const QByteArray &path : paths)
            texts << readable(path);
        copyText(texts.join(u'\n'));
    });
    // A program cannot reach into an archive.
    if (!isPacked) {
        if (m_hasVaults)
            dialog->addWay(u'O', tr("Send to Obsidian…"), {}, Icon::Go,
                           [this, paths] { sendToObsidian(paths); });
        if (!files.isEmpty())
            dialog->addWay(u'W', tr("Open With…"), {}, Icon::Go,
                           [this, files] { showOpenWith(files); });
        const QList<Receiver> all = ::receivers(m_store.settings.shareOrder);
        QList<Found> programs;
        for (const Receiver &one : all) {
            Found found;
            found.title = one.app.name;
            found.note = one.way == Way::Clipboard ? tr("then paste it there") : QString();
            found.icon = Icon::Go;
            found.picture = one.app.icon;
            found.run = [this, one, paths] { sendTo(one, paths); };
            programs.append(found);
        }
        dialog->setPrograms(programs, [this, all](const QList<int> &order) {
            m_store.settings.shareOrder.clear();
            for (const int one : order)
                m_store.settings.shareOrder << QString::fromUtf8(all.at(one).app.id);
            m_store.save();
        });
    }
    dialog->openHere();
}

/// Folders are packed first, because people can only be sent files.
void MainWindow::sendTo(const Receiver &receiver, const QList<QByteArray> &paths) {
    const bool anyFolder = std::any_of(paths.cbegin(), paths.cend(), [](const QByteArray &path) {
        return QFileInfo(readable(path)).isDir();
    });
    if (anyFolder && receiver.needsFiles()) {
        const QString place = Store::folder() + "/shared"_L1;
        QDir().mkpath(place);
        Operations::PackOrder order;
        order.sources = paths;
        order.folder = place.toUtf8();
        order.name = Operations::proposedName(paths) + ".zip";
        QString problem;
        const Operations::JobId job = m_operations.pack(order, &problem);
        if (job == 0) {
            showProblem(this, tr("The folder could not be packed"), problem);
            return;
        }
        m_afterPacking.insert(
            job, [this, receiver](const QByteArray &archive) { sendTo(receiver, {archive}); });
        return;
    }
    QString problem;
    if (!::send(receiver, paths, problem))
        showProblem(this, tr("%1 could not be started").arg(receiver.app.name), problem);
    else if (receiver.way == Way::Clipboard)
        m_notice->show(tr("Paste it in %1 with Ctrl+V").arg(receiver.app.name));
}
