#pragma once

#include "listing.h"

#include <QHash>
#include <QIcon>
#include <QMimeDatabase>
#include <QObject>
#include <QStringList>
#include <QTimer>

/// Icons from the desktop's theme, chosen by the name alone: the file is never opened.
///
/// Finding and drawing a theme icon takes 5 to 10 ms, and a fast scroll meets dozens of new types
/// at once. So a new type gets the icon of a plain file first, and its own a moment later.
class FileIcons : public QObject {
    Q_OBJECT

public:
    explicit FileIcons(QObject *parent = nullptr);

    QIcon icon(const NcRow &row, const QString &name);

signals:
    /// Rows drawn before now look different.
    void changed();

private:
    QIcon iconForExtension(const QString &name);
    void loadNext();

    QIcon m_folder;
    QIcon m_file;
    QIcon m_link;
    QMimeDatabase m_types;
    QHash<QString, QIcon> m_byExtension;
    QStringList m_missing;
    QTimer m_idle;
};
