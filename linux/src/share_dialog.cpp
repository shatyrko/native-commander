#include "share_dialog.h"

#include "latin_key.h"
#include "theme.h"

#include <QKeyEvent>

using namespace Qt::StringLiterals;

ShareDialog::ShareDialog(QWidget *window, const QString &what)
    : Dialog(window, tr("Share"), 480), m_list(new PaletteList(this)) {
    auto *label = new Label(what, 13, Weight::Normal, Ink::Second);
    label->setWordWrap(true);
    body()->addWidget(label);
    body()->addWidget(m_list);
    m_list->setFocusPolicy(Qt::StrongFocus);
    m_list->installEventFilter(this);
    connect(m_list, &PaletteList::chosen, this, &ShareDialog::choose);
}

void ShareDialog::addWay(QChar key, const QString &title, const QString &note, Icon icon,
                         std::function<void()> run) {
    m_ways.append({title, note, QString(key), icon, std::move(run)});
}

void ShareDialog::setPrograms(const QList<Found> &programs,
                              std::function<void(const QList<int> &)> moved) {
    m_programs = programs;
    m_moved = std::move(moved);
    m_order.clear();
    for (int i = 0; i < m_programs.size(); ++i)
        m_order.append(i);
}

void ShareDialog::showAll() {
    QList<Found> all = m_ways;
    for (qsizetype i = 0; i < m_order.size(); ++i) {
        Found program = m_programs.at(m_order.at(i));
        program.keys = i < 9 ? QString::number(i + 1) : QString();
        all.append(program);
    }
    m_list->setFound(all);
    m_list->setFixedHeight(m_list->wantedHeight(px(40 * 11)));
}

void ShareDialog::openHere() {
    showAll();
    open(m_list);
}

void ShareDialog::choose() {
    if (const Found *found = m_list->current()) {
        const auto run = found->run;
        done();
        run();
    }
}

void ShareDialog::moveProgram(int by) {
    const qsizetype at = m_list->line() - m_ways.size();
    const qsizetype to = at + by;
    if (at < 0 || to < 0 || to >= m_order.size())
        return;
    m_order.swapItemsAt(at, to);
    showAll();
    m_list->move(static_cast<int>(m_ways.size() + to));
    m_moved(m_order);
}

bool ShareDialog::take(QKeyEvent *event) {
    const int key = latinKey(event);
    if (key == Qt::Key_Up || key == Qt::Key_Down) {
        const int by = key == Qt::Key_Up ? -1 : 1;
        if (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier))
            moveProgram(by);
        else
            m_list->move(by);
        return true;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        choose();
        return true;
    }
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    for (const Found &one : m_list->all())
        if (one.keys.size() == 1 && one.keys.at(0).unicode() == key) {
            const auto run = one.run;
            done();
            run();
            return true;
        }
    return false;
}

void ShareDialog::keyPressEvent(QKeyEvent *event) {
    if (!take(event))
        Dialog::keyPressEvent(event);
}

bool ShareDialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_list && event->type() == QEvent::KeyPress &&
        take(static_cast<QKeyEvent *>(event)))
        return true;
    return Dialog::eventFilter(watched, event);
}
