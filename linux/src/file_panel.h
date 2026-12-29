#pragma once

#include "controls.h"
#include "file_view.h"

class QHBoxLayout;

/// A file with its name above it, buttons beside the name and facts below it.
class FilePanel : public QWidget {
    Q_OBJECT

public:
    explicit FilePanel(QWidget *parent = nullptr);

    FileView *view() const { return m_view; }
    /// The name is changed at once; the file itself may need a moment.
    void setPath(const QByteArray &path, const QString &count = {});
    const QByteArray &path() const { return m_path; }
    /// A button before the one that closes.
    void addButton(QWidget *button);
    void setHint(const QString &hint);
    void switchView();
    /// What the panel needs around the file itself.
    QSize around() const;
    int titleHeight() const;
    bool isLocked() const;

signals:
    void openWanted();
    /// The file is in an archive and needs a password.
    void unlockWanted();
    void closeWanted();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateAll();
    void updateTitle();
    void updateFacts();

    QByteArray m_path;
    FileView *m_view;
    Label *m_title;
    Label *m_count;
    Choice *m_views;
    IconButton *m_smaller;
    IconButton *m_larger;
    Button *m_open;
    IconButton *m_close;
    Label *m_facts;
    Label *m_hint;
    QHBoxLayout *m_top;
};
