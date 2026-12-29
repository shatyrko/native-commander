#pragma once

#include "icons.h"

#include <QPointer>
#include <QWidget>

#include <functional>

class TextField;
class PaletteList;

/// One line that can be found by typing.
struct Found {
    QString title;
    QString note; ///< Pale, at the right end or behind the title.
    QString keys;
    Icon icon = Icon::None;
    std::function<void()> run;
};

/// A field with a list below it: all commands, or all folders.
class Palette : public QWidget {
    Q_OBJECT

public:
    using Search = std::function<QList<Found>(const QString &)>;

    Palette(QWidget *window, const QString &hint, Search search);
    ~Palette() override;

    void open();
    void done();

signals:
    void closed();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void place();
    void look(const QString &text);
    void choose();

    QWidget *m_window;
    QPointer<QWidget> m_before; ///< What had the keys.
    QWidget *m_card;
    TextField *m_field;
    PaletteList *m_list;
    Search m_search;
};

/// How well a text fits what was typed: 0 for not at all. The letters must come in the same order,
/// and those at the start of words count more.
int matchScore(const QString &typed, const QString &text);
