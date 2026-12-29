#pragma once

#include <native_commander.h>

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>

/// The folders the person goes to, kept by the core.
class Visits {
public:
    explicit Visits(const QByteArray &file);

    void add(const QByteArray &folder);
    void forget(const QByteArray &folder);
    QList<QByteArray> search(const QString &text, int most) const;
    void save() const;

private:
    struct Free {
        void operator()(NcVisits *handle) const { nc_visits_free(handle); }
    };
    std::unique_ptr<NcVisits, Free> m_handle;
};
