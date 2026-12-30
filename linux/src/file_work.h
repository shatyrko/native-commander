#pragma once

#include "archives.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <functional>

class ReadingDialog;

/// What became of one file.
struct Made {
    QByteArray source;
    QList<QByteArray> files; ///< The new ones. Empty if it did not work.
    QString problem;         ///< Why it did not work. Empty if somebody has stopped it.
};

/// Makes new files out of old ones in the background. What takes longer gets a window with a bar.
/// Deletes itself.
class FileWork : public QObject {
    Q_OBJECT

public:
    /// Works on a thread of its own and must not touch the window.
    using Step = std::function<Made(const Archives::GoOn &goOn)>;
    struct Task {
        QByteArray source;
        Step step;
    };

    /// `atOnce` of the tasks run next to each other.
    FileWork(QWidget *window, const QString &title, QList<Task> tasks, int atOnce = 1);
    ~FileWork() override;

signals:
    /// Those that worked. The others were told to the person already.
    void finished(const QList<Made> &made);

private:
    void take(const Made &made);

    QWidget *m_window;
    QString m_title;
    Archives::GoOn m_goOn;
    QThreadPool m_pool;
    QTimer m_slow;
    QPointer<ReadingDialog> m_dialog;
    QList<QByteArray> m_order;
    QList<Made> m_made;
    QList<Made> m_failed;
    int m_count;
    int m_done = 0;
};

/// Writes a new file with this name, or with a number behind it if the name is taken. Never
/// touches a file that is there. Returns its path, or nothing with a `problem`.
QByteArray writeNewFile(const QByteArray &folder, const QString &stem, const QString &ending,
                        const QByteArray &contents, const QDateTime &modified, QString &problem);
/// "name (2).jpg". The first number is 2.
QString numberedName(const QString &stem, const QString &ending, int number);
/// The name of a file without its extension.
QString stemOf(const QByteArray &path);
