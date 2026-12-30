#pragma once

#include "commands.h"
#include "theme.h"

#include <QLabel>
#include <QLineEdit>
#include <QWidget>

/// A button with an icon, for the toolbar and other bars. It never takes the keyboard.
class IconButton : public QWidget {
    Q_OBJECT

public:
    explicit IconButton(Icon icon, const QString &tip, QWidget *parent = nullptr);
    /// Runs a command and shows whether that is possible and on.
    explicit IconButton(const Command *command, QWidget *parent = nullptr);

    void setIcon(Icon icon);
    void setOn(bool on);
    /// Red below the pointer, for closing.
    void setDanger(bool danger) { m_danger = danger; }
    void setRound(bool round) { m_round = round; }
    void setBadge(const QString &text);
    const Command *command() const { return m_command; }
    void updateState();

    QSize sizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool event(QEvent *event) override;

private:
    Icon m_icon;
    const Command *m_command = nullptr;
    QString m_badge;
    bool m_on = false;
    bool m_danger = false;
    bool m_round = false;
    bool m_hovered = false;
    bool m_pressed = false;
};

/// A button with a text, for dialogs.
class Button : public QWidget {
    Q_OBJECT

public:
    enum class Kind { Usual, Main, Danger };

    explicit Button(const QString &text, Kind kind = Kind::Usual, QWidget *parent = nullptr);

    void setText(const QString &text);
    const QString &text() const { return m_text; }
    void setIcon(Icon icon);
    QSize sizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    QString m_text;
    Icon m_icon = Icon::None;
    Kind m_kind;
    bool m_hovered = false;
    bool m_pressed = false;
};

/// On or off, with its text on the left.
class Switch : public QWidget {
    Q_OBJECT

public:
    Switch(const QString &text, bool on, QWidget *parent = nullptr);

    bool isOn() const { return m_on; }
    void setOn(bool on);
    void setNote(const QString &note);
    QSize sizeHint() const override;

signals:
    void toggled(bool on);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    QString m_text;
    QString m_note;
    bool m_on;
};

/// One of a few choices, side by side.
class Choice : public QWidget {
    Q_OBJECT

public:
    Choice(const QStringList &titles, int current, QWidget *parent = nullptr);

    int current() const { return m_current; }
    void setCurrent(int index);
    /// As many as before.
    void setTitles(const QStringList &titles);
    QSize sizeHint() const override;

signals:
    void chosen(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    int widthOf(int index) const;

    QStringList m_titles;
    int m_current;
};

/// A text field in the look of the program.
class TextField : public QLineEdit {
    Q_OBJECT

public:
    explicit TextField(const QString &text = {}, QWidget *parent = nullptr);
    /// An icon at the left end.
    void setIcon(Icon icon);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void updateLooks();

    Icon m_icon = Icon::None;
};

enum class Ink { Text, Second, Quiet, Good, Danger, Warning };

/// A text that follows the theme.
class Label : public QLabel {
    Q_OBJECT

public:
    explicit Label(const QString &text = {}, int size = 14, Weight weight = Weight::Normal,
                   Ink ink = Ink::Text, QWidget *parent = nullptr);
    void setInk(Ink ink);

private:
    void updateLooks();

    int m_size;
    Weight m_weight;
    Ink m_ink;
};

/// The ring around a control that has the keyboard, but only if it came there by a key.
void drawFocusRing(QPainter &painter, const QWidget *widget, double radius);
