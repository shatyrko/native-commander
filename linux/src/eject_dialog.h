#pragma once

#include "dialog.h"
#include "disks.h"

#include <QTimer>

/// Says which programs keep a disk from being taken out. It looks again every second, and as soon
/// as nobody uses the disk any more it asks for the next try by itself.
class EjectDialog : public Dialog {
    Q_OBJECT

public:
    EjectDialog(QWidget *window, const QString &name, const QByteArray &mounted);

    /// The next try did not work either; the disk may be another part of the same stick.
    void stillInUse(const QByteArray &mounted);
    const QList<DiskUser> &users() const { return m_users; }

signals:
    void tryWanted();

private:
    void look();
    void present(const QList<DiskUser> &users);

    QByteArray m_mounted;
    QList<DiskUser> m_users;
    Label *m_text;
    QVBoxLayout *m_list;
    QTimer m_timer;
    bool m_looking = false;
    bool m_trying = false;
    bool m_seen = false; ///< Whether anybody was found since the last try.
};
