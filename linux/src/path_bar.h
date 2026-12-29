#pragma once

#include <QWidget>

class QLineEdit;

/// The path of a pane. It is only as wide as the path itself. A click on a part goes there, a click
/// on the last part or Ctrl+L turns it into a text field.
class PathBar : public QWidget {
    Q_OBJECT

public:
    explicit PathBar(QWidget *parent = nullptr);

    void setPath(const QByteArray &path);
    void startEditing();
    bool isEditing() const { return m_editor != nullptr; }
    void setOn(bool active);
    /// The colour of the pane, for the edge where the path goes on. Invalid: that of the theme.
    void setGround(const QColor &ground);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void folderWanted(const QByteArray &folder);
    void menuWanted(const QByteArray &path, const QPoint &globalPosition);
    /// The field is closed and the keys belong to the list again.
    void finished();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Part {
        QByteArray path;
        QString text;
        int left = 0;
        int width = 0;
    };

    void measure();
    int partAt(int x) const;
    void stopEditing();

    QByteArray m_path;
    QList<Part> m_parts;
    int m_length = 0;
    int m_scroll = 0;
    int m_hovered = -1;
    bool m_active = false;
    QColor m_ground;
    QLineEdit *m_editor = nullptr;
};
