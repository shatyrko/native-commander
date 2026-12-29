#pragma once

#include "controls.h"

/// The row of buttons at the top. It is also what the window is moved by. What does not fit goes
/// into a menu at its end, the least important first.
class Toolbar : public QWidget {
    Q_OBJECT

public:
    explicit Toolbar(Commands &commands, QWidget *parent = nullptr);

    void setTitle(const QString &title);
    TextField *filter() const { return m_filter; }
    /// How many entries the filter leaves; nothing hides the text.
    void setFilterCount(const QString &text);
    IconButton *buttonFor(const QString &command) const;
    /// Asks every command whether it is possible and on.
    void updateStates();

    QSize sizeHint() const override;

signals:
    void titleClicked(const QPoint &globalPosition);
    void closeWanted();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    struct Item {
        QWidget *widget = nullptr; ///< Nothing for a thin line between groups.
        const Command *command = nullptr;
        /// Items with a small number leave first.
        int rank = 0;
        int width = 0;
    };

    void place();
    int widthOf(const Item &item) const;
    bool placesMenuUseful() const;
    QRect titleRect() const { return m_titleRect; }

    Commands &m_commands;
    QList<Item> m_items;
    QList<const Command *> m_left;
    QList<int> m_lines;
    IconButton *m_more;
    IconButton *m_close;
    TextField *m_filter;
    Label *m_filterCount;
    QString m_title;
    QRect m_titleRect;
    QPoint m_pressedAt;
    bool m_pressed = false;
    bool m_placesMenuShown = false;
};
