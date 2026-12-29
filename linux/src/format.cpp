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

QByteArray homeFolder() {
    static const QByteArray home = QFile::encodeName(QDir::homePath());
    return home;
}

QByteArray typedPath(const QString &text, const QByteArray &from) {
    QString path = text.trimmed();
    if (path.startsWith("file://"_L1))
        path = QUrl(path).toLocalFile();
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
