#include "file_work.h"

#include "conversion.h"
#include "format.h"

#include <QCoreApplication>
#include <QFile>

using namespace Qt::StringLiterals;

namespace {
/// What takes longer than this gets a window.
constexpr int slowWork = 500;
/// A file system takes no longer names.
constexpr qsizetype longestName = 255;
} // namespace

QString stemOf(const QByteArray &path) {
    const QString name = readable(nameOf(path));
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? name.first(dot) : name;
}

QString numberedName(const QString &stem, const QString &ending, int number) {
    const QString end = (number > 1 ? u" (%1)"_s.arg(number) : QString()) + ending;
    QString start = stem;
    while (start.toUtf8().size() + end.toUtf8().size() > longestName)
        start.chop(1);
    return start + end;
}

QByteArray writeNewFile(const QByteArray &folder, const QString &stem, const QString &ending,
                        const QByteArray &contents, const QDateTime &modified, QString &problem) {
    for (int number = 1; number < 10'000; ++number) {
        const QByteArray path = joined(folder, numberedName(stem, ending, number).toUtf8());
        QFile file(readable(path));
        // Fails if there is anything with this name.
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (QFile::exists(file.fileName()) || QFile::symLinkTarget(file.fileName()).size() > 0)
                continue;
            problem = file.errorString();
            return {};
        }
        if (file.write(contents) != contents.size() || !file.flush()) {
            problem = file.errorString();
            file.remove();
            return {};
        }
        if (modified.isValid())
            file.setFileTime(modified, QFileDevice::FileModificationTime);
        return path;
    }
    problem = QCoreApplication::translate("FileWork", "There are too many files with this name.");
    return {};
}

FileWork::FileWork(QWidget *window, const QString &title, QList<Task> tasks, int atOnce)
    : QObject(window), m_window(window), m_title(title),
      m_goOn(std::make_shared<std::atomic<bool>>(true)), m_count(static_cast<int>(tasks.size())) {
    m_pool.setMaxThreadCount(qMax(1, atOnce));
    m_slow.setSingleShot(true);
    m_slow.setInterval(slowWork);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        m_dialog = new ReadingDialog(m_window, m_title);
        connect(m_dialog, &ReadingDialog::stopped, this, [this] { *m_goOn = false; });
        m_dialog->setState(readable(nameOf(m_order.at(qMin(m_done, m_count - 1)))), m_done + 1,
                           m_count, 0, 0);
    });
    m_slow.start();
    const QPointer<FileWork> self(this);
    for (const Task &task : std::as_const(tasks)) {
        m_order.append(task.source);
        m_pool.start([self, task, goOn = m_goOn, application = qApp] {
            Made made;
            if (goOn->load())
                made = task.step(goOn);
            made.source = task.source;
            QMetaObject::invokeMethod(
                application,
                [self, made] {
                    if (self)
                        self->take(made);
                },
                Qt::QueuedConnection);
        });
    }
}

FileWork::~FileWork() {
    // The pool waits for what is running.
    *m_goOn = false;
}

void FileWork::take(const Made &made) {
    if (!made.files.isEmpty())
        m_made.append(made);
    else if (!made.problem.isEmpty())
        m_failed.append(made);
    if (++m_done < m_count) {
        if (m_dialog)
            m_dialog->setState(readable(nameOf(m_order.at(m_done))), m_done + 1, m_count, 0, 0);
        return;
    }
    m_slow.stop();
    if (m_dialog)
        m_dialog->done();
    // Several work at once, but the person expects the order of the files.
    std::sort(m_made.begin(), m_made.end(), [this](const Made &one, const Made &two) {
        return m_order.indexOf(one.source) < m_order.indexOf(two.source);
    });
    if (!m_failed.isEmpty()) {
        const Made &first = m_failed.constFirst();
        QString text = readable(nameOf(first.source)) + u": "_s + first.problem;
        if (m_failed.size() > 1)
            text += u'\n' + tr("And %1 more.").arg(formatCount(m_failed.size() - 1));
        showProblem(m_window,
                    m_count == 1 ? tr("This did not work")
                                 : tr("%1 of %2 files did not work")
                                       .arg(formatCount(m_failed.size()), formatCount(m_count)),
                    text);
    }
    emit finished(m_made);
    deleteLater();
}
