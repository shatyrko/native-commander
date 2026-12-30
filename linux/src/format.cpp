#include "format.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QUrl>

#include <array>

#include <array>
#include <optional>
#include <sys/stat.h>

using namespace Qt::StringLiterals;

namespace {

QString &chosenDateFormat() {
    static QString format;
    return format;
}

QString translated(const char *text) {
    return QCoreApplication::translate("Format", text);
}

} // namespace

QString formatSize(quint64 bytes) {
    const QLocale locale;
    if (bytes < 1000)
        return translated("%1 bytes").arg(locale.toString(bytes));
    constexpr std::array units{"KB", "MB", "GB", "TB", "PB"};
    double value = static_cast<double>(bytes) / 1000;
    size_t unit = 0;
    // 999.95 would be shown as 1000.0.
    while (value >= 999.95 && unit + 1 < units.size()) {
        value /= 1000;
        ++unit;
    }
    const int decimals = value < 99.95 ? 1 : 0;
    QString number = locale.toString(value, 'f', decimals);
    const QString zero = locale.decimalPoint() + u'0';
    if (decimals == 1 && number.endsWith(zero))
        number.chop(zero.size());
    return number + u' ' + QLatin1StringView(units.at(unit));
}

QString formatCount(qint64 count) {
    return QLocale().toString(count);
}

QString formatFiles(quint64 count) {
    const auto text = [](const char *source) {
        return QCoreApplication::translate("Format", source);
    };
    return count == 1 ? text("1 file")
                      : text("%1 files").arg(formatCount(static_cast<qint64>(count)));
}

QString formatDate(qint64 secondsSinceEpoch) {
    const QDateTime time = QDateTime::fromSecsSinceEpoch(secondsSinceEpoch);
    const QString &format = chosenDateFormat();
    return format.isEmpty() ? QLocale().toString(time, QLocale::ShortFormat)
                            : QLocale().toString(time, format);
}

void setDateFormat(const QString &format) {
    chosenDateFormat() = format;
}

QString dateFormat() {
    return chosenDateFormat();
}

QString kindOf(const QString &name) {
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 && dot + 1 < name.size() ? name.sliced(dot + 1).toUpper() : translated("File");
}

QByteArray joined(const QByteArray &folder, const QByteArray &name) {
    if (name.isEmpty())
        return folder;
    return folder.endsWith('/') ? folder + name : folder + '/' + name;
}

QByteArray parentOf(const QByteArray &path) {
    const qsizetype slash = path.lastIndexOf('/');
    return slash <= 0 ? QByteArray("/") : path.first(slash);
}

QByteArray nameOf(const QByteArray &path) {
    return path.sliced(path.lastIndexOf('/') + 1);
}

QString readable(const QByteArray &path) {
    return QString::fromUtf8(path);
}

QString readableShort(const QByteArray &path) {
    const QByteArray home = homeFolder();
    if (path == home)
        return u"~"_s;
    return readable(path.startsWith(home + '/') ? '~' + path.sliced(home.size()) : path);
}

namespace {
QMap<QByteArray, QString> &serverNames() {
    static QMap<QByteArray, QString> names;
    return names;
}
} // namespace

void setServerNames(const QMap<QByteArray, QString> &names) {
    serverNames().clear();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        addServerName(it.key(), it.value());
}

void addServerName(const QByteArray &root, const QString &name) {
    auto &names = serverNames();
    names.remove(root);
    const QStringList taken = names.values();
    // A name that is typed into a field has to lead to one server only.
    QString free = name;
    free.replace(u'/', u'-');
    for (int number = 2; taken.contains(free); ++number)
        free = u"%1 (%2)"_s.arg(name).arg(number);
    names.insert(root, free);
}

QByteArray serverRootOf(const QByteArray &path) {
    const auto &names = serverNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (path.startsWith(it.key()) &&
            (path.size() == it.key().size() || path.at(it.key().size()) == '/'))
            return it.key();
    return {};
}

bool isTop(const QByteArray &folder) {
    return folder.size() <= 1 || serverNames().contains(folder);
}

QString folderTitle(const QByteArray &folder) {
    if (folder == homeFolder())
        return QCoreApplication::translate("format", "Home");
    if (folder.size() <= 1)
        return QCoreApplication::translate("format", "File System");
    return serverNames().value(folder, readable(nameOf(folder)));
}

QString shownPath(const QByteArray &path) {
    const QByteArray root = serverRootOf(path);
    if (root.isEmpty())
        return readableShort(path);
    const QByteArray below = path.sliced(root.size());
    return serverNames().value(root) + u':' + (below.isEmpty() ? u"/"_s : readable(below));
}

QString editablePath(const QByteArray &path) {
    return serverRootOf(path).isEmpty() ? readable(path) : shownPath(path);
}

QByteArray homeFolder() {
    static const QByteArray home = QFile::encodeName(QDir::homePath());
    return home;
}

QByteArray typedPath(const QString &text, const QByteArray &from) {
    QString path = text.trimmed();
    if (path.startsWith("file://"_L1))
        path = QUrl(path).toLocalFile();
    const auto &servers = serverNames();
    for (auto it = servers.cbegin(); it != servers.cend(); ++it)
        if (path.startsWith(it.value() + ":/"_L1))
            path = readable(it.key()) + path.sliced(it.value().size() + 1);
    QByteArray bytes = path.toUtf8();
    if (bytes.isEmpty())
        return {};
    if (bytes == "~" || bytes.startsWith("~/"))
        bytes = homeFolder() + bytes.sliced(1);
    else if (!bytes.startsWith('/'))
        bytes = joined(from, bytes);

    // Without asking the disk: "a/link/.." means a, as it reads.
    QList<QByteArray> parts;
    for (const QByteArray &part : bytes.split('/')) {
        if (part.isEmpty() || part == ".")
            continue;
        if (part != "..")
            parts.append(part);
        else if (!parts.isEmpty())
            parts.removeLast();
    }
    return '/' + parts.join('/');
}

bool onSameDisk(const QByteArray &one, const QByteArray &other) {
    static std::array<std::pair<QByteArray, std::optional<dev_t>>, 2> known;
    const auto disk = [](size_t place, const QByteArray &path) {
        auto &[knownPath, number] = known.at(place);
        if (knownPath != path) {
            struct stat info{};
            knownPath = path;
            number =
                ::lstat(path.constData(), &info) == 0 ? std::optional(info.st_dev) : std::nullopt;
        }
        return number;
    };
    const auto first = disk(0, one);
    return first && first == disk(1, other);
}
