#pragma once

#include "package.h"

#include <QScrollArea>

#include <memory>

class Label;
class QGridLayout;
class QVBoxLayout;

/// What an archive or a package is: its name, who has made it, what it needs and what lies in it.
/// A click on something inside goes there, if it can be opened like a folder.
class PackageView : public QScrollArea {
    Q_OBJECT

public:
    explicit PackageView(QWidget *parent = nullptr);

    void setPackage(const QByteArray &path, std::shared_ptr<const Package> package);
    int heightFor(int width) const;
    /// For tests.
    QString title() const;
    QString factNamed(const QString &name) const { return m_values.value(name); }
    QStringList rows() const;

signals:
    void wanted(const QByteArray &path);

private:
    class Rows;

    void addFact(const QString &name, const QString &value);

    QByteArray m_path;
    std::shared_ptr<const Package> m_package;
    QWidget *m_body;
    Label *m_title;
    Label *m_more;
    Label *m_summary;
    Label *m_note;
    QGridLayout *m_facts;
    Label *m_description;
    Label *m_caption;
    Rows *m_rows;
    QHash<QString, QString> m_values;
};
