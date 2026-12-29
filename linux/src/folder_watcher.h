#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QTimer>

class QSocketNotifier;

/// Says when something changed in one of a few folders: new, gone, renamed or written files. Many
/// changes in a row become one signal.
class FolderWatcher : public QObject {
    Q_OBJECT

public:
    explicit FolderWatcher(QObject *parent = nullptr);
    ~FolderWatcher() override;

    /// `archives` are files whose contents are shown like a folder.
    void watch(const QSet<QByteArray> &folders, const QSet<QByteArray> &archives = {});

signals:
    /// A folder or an archive.
    void changed(const QByteArray &path);

private:
    void read();

    int m_handle;
    QSocketNotifier *m_notifier = nullptr;
    QHash<int, QByteArray> m_watched;
    QSet<QByteArray> m_changed;
    QTimer m_pause;
};
