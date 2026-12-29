#pragma once

#include "controls.h"

#include <QHash>

/// What a toolbar can consist of beside the commands, by the words in the settings file.
namespace ToolbarPart {
inline constexpr QLatin1StringView title("title");
inline constexpr QLatin1StringView filter("filter");
/// A thin line between groups.
inline constexpr QLatin1StringView line("line");
/// Takes the room that is left, so that what follows is at the right.
inline constexpr QLatin1StringView space("space");

/// Lines and spaces can be there more than once.
inline bool isRepeated(const QString &item) {
    return item == line || item == space;
}
} // namespace ToolbarPart

/// The row of buttons at the top. It is also what the window is moved by. What does not fit goes
/// into a menu at its end, the least important first.
class Toolbar : public QWidget {
    Q_OBJECT

public:
    explicit Toolbar(Commands &commands, QWidget *parent = nullptr);

    /// Commands by their names and the parts from above. Nothing at all means the usual ones.
    void setItems(const QStringList &items);
    static const QStringList &usualItems();
    /// The same for the settings file: nothing for the usual toolbar, and something for an empty
    /// one.
    static QStringList stored(const QStringList &items);

    void setTitle(const QString &title);
    TextField *filter() const { return m_filter; }
    /// Gives the filter the keys. If it is not in the toolbar, it comes for as long as it is
    /// needed.
    void openFilter();
    /// How many entries the filter leaves; nothing hides the text.
    void setFilterCount(const QString &text);
    /// The button of a command, which is hidden if it is not in the toolbar now. It stays the same
    /// one for as long as the toolbar exists.
    IconButton *buttonFor(const QString &command);
    /// Asks every command whether it is possible and on.
    void updateStates();
    /// The arrows go from button to button, Enter presses one.
    void takeKeys();

    QSize sizeHint() const override;

signals:
    void titleClicked(const QPoint &globalPosition);
    void closeWanted();
    /// `item` is what is below the pointer, or empty.
    void menuWanted(const QString &item, const QPoint &globalPosition);
    void keysTaken(bool taken);
    void keysReturned();

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Item {
        QString id;
        IconButton *button = nullptr; ///< Only for commands.
        QRect where;                  ///< Nothing if it is not shown.
    };
    /// Something that the keys can go to.
    struct Stop {
        QRect where;
        std::function<void()> press;
    };

    void place();
    int leastWidth(const Item &item, bool tight) const;
    bool isUseful(const Item &item) const;
    QList<Stop> stops() const;

    Commands &m_commands;
    QList<Item> m_items;
    QHash<QString, IconButton *> m_buttons;
    QList<const Command *> m_left;
    IconButton *m_more;
    IconButton *m_close;
    TextField *m_filter;
    Label *m_filterCount;
    QString m_title;
    QRect m_titleRect;
    QPoint m_pressedAt;
    bool m_pressed = false;
    bool m_placesMenuShown = false;
    bool m_filterWanted = false;
    int m_stop = 0;
};
