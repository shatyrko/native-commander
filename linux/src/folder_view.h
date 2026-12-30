#pragma once

#include "folder_digest.h"
#include "preview.h"

#include <QAbstractScrollArea>
#include <QPointer>

#include <memory>

class PageDocument;

/// What a folder says about itself: how much there is, what fills it, its largest and latest files,
/// and its README. It counts while it is shown. A click on something goes there.
class FolderView : public QAbstractScrollArea {
    Q_OBJECT

public:
    enum class Part { Summary, Bar, Legend, Inside, Others, Largest, Latest, Readme };

    explicit FolderView(QWidget *parent = nullptr);
    ~FolderView() override;

    /// What was shown stays until `ready` says that there is something to see.
    void showFolder(std::shared_ptr<const Preview> folder);
    /// Ends the counting. What is shown stays.
    void leave();
    /// It was left before everything was counted.
    bool isInterrupted() const { return !m_digest && m_facts.isRunning; }
    void setReach(FolderDigest::Reach reach) { m_reach = reach; }
    void setZoom(int zoom);

    /// Only counted things; empty in an archive.
    const FolderFacts &facts() const { return m_facts; }
    int heightFor(int width) const;
    /// The line for a file or folder in the viewport, and what it says; for tests.
    QRect rectOf(Part part, const QByteArray &below = {}) const;
    QString textOf(Part part, const QByteArray &below = {}) const;

signals:
    /// Once for each folder.
    void ready();
    void counted();
    void wanted(const QByteArray &path);

protected:
    bool viewportEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    /// One thing on the page, at its place from the top of the page.
    struct Item {
        Part part = Part::Summary;
        QRect where;
        QByteArray below; ///< Where a click leads; empty for most things.
        bool isFolder = false;
        QString text;
        QString more;      ///< In paler ink after or below the text.
        QString value;     ///< At the right.
        double share = -1; ///< Of the whole folder; negative without a bar.
        int color = 0;     ///< Of one kind of files.
    };
    struct Page {
        QList<Item> items;
        int readmeTop = 0;
        int height = 0;
    };

    void sayReady();
    void count();
    void build();
    void applyLooks();
    Page pageFor(int width) const;
    void addFiles(Page &page, int width) const;
    const Item *itemAt(const QPoint &point) const;
    const Item *itemOf(Part part, const QByteArray &below) const;
    void draw(QPainter &painter, const Item &item, bool hovered) const;
    void drawBar(QPainter &painter, const QRect &where) const;
    static void drawRow(QPainter &painter, const Item &item);
    void drawFile(QPainter &painter, const Item &item) const;
    QString tipAt(const QPoint &point) const;

    std::shared_ptr<const Preview> m_folder;
    std::shared_ptr<const Preview> m_next; ///< Until it is ready.
    std::unique_ptr<FolderDigest> m_digest;
    FolderDigest::Reach m_reach = FolderDigest::Reach::Everywhere;
    FolderFacts m_facts;
    std::unique_ptr<PageDocument> m_readme;
    Page m_page;
    QTimer m_patience;
    int m_zoom = 0;
    QPoint m_pointer{-1, -1};
    QByteArray m_pressed;
};
