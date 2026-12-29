#pragma once

#include "commands.h"
#include "dialog.h"

/// Two cards side by side, each with a few keys of its set. Arrows choose, Enter takes.
class KeySetCards : public QWidget {
    Q_OBJECT

public:
    KeySetCards(const Commands &commands, KeySet current);

    KeySet current() const { return m_current; }
    void setCurrent(KeySet set);
    QSize sizeHint() const override;

signals:
    /// By a double click.
    void taken();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Card {
        KeySet set;
        QString title;
        QString known; ///< The programs whose keys these are.
        QList<std::pair<QString, QString>> keys;
    };

    QRect rectOf(int index) const;

    QList<Card> m_cards;
    KeySet m_current;
};

/// Asked once, when the program starts for the first time, and later from the list of all commands.
/// `chosen` also comes when the window is closed without a choice, with what was used before.
void askForKeySet(QWidget *window, const Commands &commands, std::function<void(KeySet)> chosen);
