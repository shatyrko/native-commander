#pragma once

#include "controls.h"
#include "preview.h"

#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>

#include <memory>

class FileList;
class Highlighter;
class PictureView;
class QPdfDocument;
class QPdfView;
class QPlainTextEdit;
class QTextBrowser;

/// A big view of the file under the cursor, on top of the panes. The arrows go to the next file,
/// and the cursor of the pane goes with them. It deletes itself.
class QuickView : public QWidget {
    Q_OBJECT

public:
    QuickView(QWidget *window, FileList *list);
    ~QuickView() override;

    void open();
    void done();

    const Preview *shown() const { return m_shown.get(); }

signals:
    void openWanted(const QByteArray &path);
    void editWanted(const QByteArray &path);
    void closed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    using Loaded = std::shared_ptr<const Preview>;

    void go(int by, bool repeated);
    void look();
    void read(const QByteArray &path, bool whole, std::function<void(Loaded)> done);
    void present(const Loaded &preview);
    void presentText();
    void presentPdf();
    void readNeighbours();
    void showOnly(QWidget *widget);
    void styleMarkdown();
    void updateTitle();
    void updateFacts();
    void place();
    QRect cardRect() const;
    QSize wantedSize() const;
    void zoom(int by);
    void switchView();
    void setWide(bool wide);
    void applyLooks();
    void move(bool opening);

    QWidget *m_window;
    QPointer<FileList> m_list;
    QPointer<QWidget> m_before;
    int m_direction = 1;
    int m_request = 0;
    QTimer m_wait;
    QTimer m_slow;
    QByteArray m_path;
    Loaded m_shown;
    /// What was read lately and what probably comes next.
    QList<Loaded> m_kept;

    QWidget *m_card;
    Label *m_title;
    Label *m_count;
    Choice *m_views;
    IconButton *m_smaller;
    IconButton *m_larger;
    Button *m_openButton;
    IconButton *m_wideButton;
    IconButton *m_close;
    Label *m_facts;
    Label *m_hint;

    PictureView *m_picture;
    QPlainTextEdit *m_text;
    Highlighter *m_highlighter;
    QTextBrowser *m_page;
    Label *m_message;
    QPdfDocument *m_document = nullptr;
    QPdfView *m_pages = nullptr;
    QWidget *m_content = nullptr;

    bool m_asSource = false;
    bool m_wide = false;
    int m_textZoom = 0;
    QPoint m_moved;
    QPoint m_grabbedAt;
    bool m_grabbed = false;
    bool m_opened = false;
    bool m_closing = false;

    QVariantAnimation m_motion;
    QPixmap m_moving;
    QRect m_from;
};
