#include "visits.h"

#include <QDateTime>

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

uint64_t now() {
    return static_cast<uint64_t>(QDateTime::currentSecsSinceEpoch());
}

} // namespace

Visits::Visits(const QByteArray &file) : m_handle(nc_visits_open(bytes(file), length(file))) {}

void Visits::add(const QByteArray &folder) {
    nc_visits_add(m_handle.get(), bytes(folder), length(folder), now());
}

void Visits::forget(const QByteArray &folder) {
    nc_visits_forget(m_handle.get(), bytes(folder), length(folder));
}

QList<QByteArray> Visits::search(const QString &text, int most) const {
    const QByteArray utf8 = text.toUtf8();
    const NcBytes found = nc_visits_search(m_handle.get(), bytes(utf8), length(utf8), now(),
                                           static_cast<size_t>(most));
    const QByteArray all(reinterpret_cast<const char *>(found.data),
                         static_cast<qsizetype>(found.length));
    nc_bytes_free(found);
    QList<QByteArray> folders;
    for (const QByteArray &folder : all.split('\0'))
        if (!folder.isEmpty())
            folders.append(folder);
    return folders;
}

void Visits::save() const {
    nc_visits_save(m_handle.get());
}
