#pragma once

#include "archives.h"

#include <QList>
#include <QObject>

#include <future>

class QMimeData;

/// Files from archives on their way to another program, by dragging or over the clipboard. Such a
/// program can only read what is on the disk. It gets the paths of copies, and the copies are made
/// at the moment when it asks for these paths, or a little earlier.
class FilesOutside : public QObject {
    Q_OBJECT

public:
    enum class Way { Drag, Clipboard };

    /// Some of the files may be ordinary ones.
    FilesOutside(const QList<QByteArray> &paths, Way way, QObject *parent = nullptr);
    ~FilesOutside() override;

    /// Where the copies are as soon as they are complete.
    const QList<QByteArray> &places() const { return m_places; }

    /// Another program is likely to ask soon.
    void expectQuestion();
    /// Another program asks. Waits until the copies are there; `false` if that does not work or
    /// takes longer than such a program has patience.
    bool answer();
    /// Nobody has taken the files.
    void giveUp();
    /// The drag or the clipboard has ended. It deletes itself, but not before it could say that the
    /// files are ready after all.
    void letGo();

signals:
    /// Why the other program gets nothing.
    void refused(NcErrorCode code, const QString &problem);
    /// The copies are there, but the program had no patience.
    void readyTooLate();

private:
    void begin(quint64 largest);
    void finished(int run, const Archives::Taken &result);

    QList<QByteArray> m_paths;
    QList<QByteArray> m_places;
    Way m_way;
    std::shared_future<Archives::Taken> m_result;
    Archives::GoOn m_goOn;
    quint64 m_largest = 0;
    int m_run = 0;
    int m_finished = 0;
    bool m_asked = false;
    bool m_late = false;
    bool m_free = false;
};

/// The addresses in the forms of other programs, and the paths in the archives for this one. Lets
/// go of `files` at its end.
QMimeData *dataOutside(FilesOutside *files, const QList<QByteArray> &paths);
/// Whether something dragged or copied comes from an archive, so that only a copy of it can be had.
bool isFromArchive(const QMimeData *data);
