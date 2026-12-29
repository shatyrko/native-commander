#pragma once

#include "arrangement.h"
#include "controls.h"

#include <QPointer>

struct Workspace;

/// How the panes stand, in small pictures, and the saved workspaces below them. It opens below the
/// toolbar and closes after a choice.
class LayoutMenu : public QWidget {
    Q_OBJECT

public:
    LayoutMenu(QWidget *window, const Arrangement &now, const QList<Workspace> &workspaces,
               bool canGoBack);

    void openBelow(const QWidget *button);
    void done();

signals:
    void chosen(const Arrangement &arrangement);
    void addWanted();
    void removeWanted();
    void turnWanted();
    void evenWanted();
    void backWanted();
    void saveWanted();
    void workspaceWanted(int index);
    void updateWanted(int index);
    void renameWanted(int index);
    void deleteWanted(int index);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /// Something that can be chosen, with its place in the window.
    struct Item {
        QRect where;
        QString text;
        Icon icon = Icon::None;
        std::optional<Arrangement> picture;
        int workspace = -1;
        std::function<void()> run;
    };

    void build();
    int itemAt(const QPoint &position) const;
    void go(int dx, int dy);
    void choose(int index);
    void showWorkspaceMenu(int index, const QPoint &at);

    QWidget *m_window;
    QPointer<QWidget> m_before; ///< What had the keys.
    Arrangement m_now;
    const QList<Workspace> &m_workspaces;
    bool m_canGoBack;
    QRect m_card;
    QPoint m_corner;
    QList<Item> m_items;
    QList<std::pair<QRect, QString>> m_captions;
    int m_current = -1;
};

/// Draws an arrangement as small panes.
void drawArrangement(QPainter &painter, const QRect &where, const Arrangement &arrangement,
                     const QColor &ink);
