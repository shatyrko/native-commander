#pragma once

#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QThreadPool>

/// Small pictures of files, made on threads of their own. Only what a list shows at the moment is
/// waited for: a new wish of the same list replaces the older one, so nobody works for rows that
/// have been scrolled away.
class Thumbnails : public QObject {
    Q_OBJECT

public:
    struct Wish {
        QByteArray path;
        qint64 modified = 0;
        quint64 size = 0;
    };

    static Thumbnails &the();

    /// Whether a file with this name can have a picture at all.
    static bool isPossible(const QString &name);

    /// The picture of a file that fits into a square of `side` pixels of the screen. It may be one
    /// of another size until the right one is made, and null if there is none yet.
    QImage find(const Wish &wish) const;
    /// Whether `find` has it in this size, or never will.
    bool isDone(const Wish &wish, int side) const;
    /// Makes what is missing. `who` is the list that shows it; the first ones come first.
    void want(QObject *who, const QList<Wish> &wishes, int side);

    /// Forgets what could not be read, after an archive was unlocked.
    void tryAgain();
    /// Where pictures that take long are kept; empty for nowhere. Old ones are deleted when there
    /// are too many.
    void setFolder(const QString &folder);

signals:
    void ready(const QByteArray &path);

private:
    struct Kept {
        QImage picture;
        int side = 0;
    };
    struct Queue {
        QList<Wish> wishes;
        int side = 0;
    };

    Thumbnails();
    ~Thumbnails() override;
    void goOn();

    QCache<QByteArray, Kept> m_kept;
    QSet<QByteArray> m_impossible;
    QSet<QByteArray> m_running;
    QHash<QObject *, Queue> m_queues;
    QThreadPool m_pool;
    QString m_folder;
};
