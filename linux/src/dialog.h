#pragma once

#include "controls.h"

#include <QBoxLayout>
#include <QHash>
#include <QPointer>

/// A window inside of the window. It darkens what is behind it, takes the keys until it is closed,
/// and can be moved by its title. It deletes itself.
class Dialog : public QWidget {
    Q_OBJECT

public:
    /// `width` is a length of the design.
    Dialog(QWidget *window, const QString &title, int width);
    ~Dialog() override;

    QVBoxLayout *body() const { return m_body; }
    /// The first one of the kind Main or Danger is what Enter does, wherever the keys are.
    Button *addButton(const QString &text, Button::Kind kind, std::function<void()> run);
    /// Something at the left end of the row of buttons.
    void addBesideButtons(QWidget *widget);
    /// A key for the whole dialog, such as F5 in the window for copying.
    void setExtraKey(int key, std::function<void()> run);
    void setTitle(const QString &title);
    void setDefault(Button *button) { m_default = button; }

    void open(QWidget *focus = nullptr);
    void done();
    static bool isAnyOpen();

signals:
    void closed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool focusNextPrevChild(bool next) override;

    /// After something in it was shown or hidden.
    void place();

private:
    void leave();

    QWidget *m_window;
    QPointer<QWidget> m_before; ///< What had the keys.
    bool m_open = true;
    QWidget *m_card;
    Label *m_title;
    IconButton *m_close;
    QVBoxLayout *m_body;
    QHBoxLayout *m_buttons;
    Button *m_default = nullptr;
    QHash<int, std::function<void()>> m_extraKeys;
    QPoint m_moved;
    QPoint m_grabbedAt;
    bool m_grabbed = false;
};

/// Asks for one line of text. `check` returns what is wrong with it, or nothing.
void askForText(QWidget *window, const QString &title, const QString &label, const QString &text,
                const QString &button, std::function<QString(const QString &)> check,
                std::function<void(const QString &)> accepted, const QString &hint = {});

/// Asks before something that matters. Enter on Cancel, which has the keys at first if `careful`,
/// does nothing.
void askToConfirm(QWidget *window, const QString &title, const QString &text,
                  const QStringList &items, const QString &button, Button::Kind kind,
                  std::function<void()> accepted);

void showProblem(QWidget *window, const QString &title, const QString &text);
