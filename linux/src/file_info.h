#pragma once

#include "controls.h"
#include "file_facts.h"
#include "file_view.h"
#include "folder_digest.h"

#include <QHash>
#include <QScrollArea>

class QGridLayout;
class QVBoxLayout;

/// A file with everything there is to know about it, from top to bottom: what is in it, its name
/// and its facts. For the last column and for the inspector.
class FileInfo : public QScrollArea {
    Q_OBJECT

public:
    explicit FileInfo(QWidget *parent = nullptr);

    /// The file stays on the screen until the next one was read. Asking for the same one again
    /// reads it again.
    void showFile(const QByteArray &path);
    /// For several files at once, or for none: only these words, the first ones larger.
    void showWords(const QString &title, const QStringList &lines, Icon icon);
    const QByteArray &path() const { return m_path; }
    FileView *view() const { return m_view; }
    /// Whether what is in the file is shown too.
    void setContentsShown(bool shown);
    void setGround(const QColor &ground);

    /// What the lines say, for tests.
    QString factNamed(const QString &name) const;

signals:
    void permissionsWanted(const QByteArray &path);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    class Sign;

    void present();
    void clearFacts();
    Label *addFact(const QString &name, const QString &value);
    void place();
    void count();
    void sayCount();

    QByteArray m_path;
    FileFacts m_facts;
    int m_request = 0;
    bool m_contentsShown = true;

    QWidget *m_body;
    FileView *m_view;
    Sign *m_sign;
    Label *m_name;
    Label *m_kind;
    Label *m_inside = nullptr; ///< How much is in a folder.
    QVBoxLayout *m_all;
    QGridLayout *m_rows;
    int m_rowCount = 0;
    std::unique_ptr<FolderDigest> m_digest;
    std::unique_ptr<FolderDigest> m_newDigest; ///< Of the same folder, until it is through.
    QHash<QString, QString> m_values;
};
