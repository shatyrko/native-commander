#pragma once

#include "dialog.h"
#include "palette_list.h"

/// What can be done with files to get them to other people: one line for each way, with a key.
class ShareDialog : public Dialog {
    Q_OBJECT

public:
    ShareDialog(QWidget *window, const QString &what);

    /// `key` is a letter. The line closes the dialog and runs.
    void addWay(QChar key, const QString &title, const QString &note, Icon icon,
                std::function<void()> run);
    /// Programs get the digits. `moved` hears about their new order.
    void setPrograms(const QList<Found> &programs,
                     std::function<void(const QList<int> &order)> moved);

    void openHere();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void showAll();
    void choose();
    bool take(QKeyEvent *event);
    void moveProgram(int by);

    PaletteList *m_list;
    QList<Found> m_ways;
    QList<Found> m_programs;
    QList<int> m_order;
    std::function<void(const QList<int> &)> m_moved;
};
