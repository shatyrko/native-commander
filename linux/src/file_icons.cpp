#include "file_icons.h"

#include <QApplication>
#include <QStyle>

namespace {

/// A system without an icon theme still gets the simple icons that are part of Qt.
QIcon themed(const char *name, QStyle::StandardPixmap otherwise) {
    return QIcon::fromTheme(QLatin1StringView(name),
                            QApplication::style()->standardIcon(otherwise));
}

} // namespace

FileIcons::FileIcons(QObject *parent)
    : QObject(parent), m_folder(themed("folder", QStyle::SP_DirIcon)),
      m_file(themed("text-x-generic", QStyle::SP_FileIcon)),
      m_link(themed("emblem-symbolic-link", QStyle::SP_FileLinkIcon)) {
    connect(&m_idle, &QTimer::timeout, this, &FileIcons::loadNext);
}

QIcon FileIcons::icon(const NcRow &row, const QString &name) {
    if (isFolderLike(row))
        return m_folder;
    if (row.kind == NC_KIND_SYMLINK)
        return m_link;
    if (row.kind == NC_KIND_FILE)
        return iconForExtension(name);
    return m_file;
}

QIcon FileIcons::iconForExtension(const QString &name) {
    const qsizetype dot = name.lastIndexOf(u'.');
    if (dot <= 0)
        return m_file;
    const QString extension = name.sliced(dot + 1).toLower();
    if (const auto known = m_byExtension.constFind(extension); known != m_byExtension.cend())
        return *known;

    m_byExtension.insert(extension, m_file);
    m_missing.append(extension);
    m_idle.start(0);
    return m_file;
}

/// One type at a time: between two of them the window can draw and react.
void FileIcons::loadNext() {
    const QString extension = m_missing.takeFirst();
    if (m_missing.isEmpty())
        m_idle.stop();

    const QMimeType type =
        m_types.mimeTypeForFile(QStringLiteral("x.") + extension, QMimeDatabase::MatchExtension);
    QIcon icon = QIcon::fromTheme(type.iconName());
    if (icon.isNull())
        icon = QIcon::fromTheme(type.genericIconName());
    if (icon.isNull())
        return;
    // Draws it now, so that the paint event finds it in the cache.
    const int size = QApplication::style()->pixelMetric(QStyle::PM_SmallIconSize);
    icon.pixmap(QSize(size, size), qApp->devicePixelRatio());
    m_byExtension.insert(extension, icon);
    emit changed();
}
