#include "keys_list.h"

#include "theme.h"
#include "thin_scroll_bar.h"

#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {
constexpr int commandHeight = 40;
}

KeysList::KeysList(Commands &commands, QWidget *parent)
    : QAbstractScrollArea(parent), m_commands(commands) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::ClickFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    setFilter({});
}

int KeysList::lineHeight() const {
    return px(commandHeight);
}

/// Finds a command by its name or by its keys.
void KeysList::setFilter(const QString &text) {
    m_lines.clear();
    m_waiting = -1;
    QString section;
    for (Command *command : m_commands.all()) {
        bool fits = text.isEmpty() || command->title.contains(text, Qt::CaseInsensitive) ||
                    command->group.contains(text, Qt::CaseInsensitive);
        for (const QKeySequence &key : command->keys())
            fits = fits || keyText(key).contains(text, Qt::CaseInsensitive);
        if (!fits)
            continue;
        if (command->group != section) {
            section = command->group;
            m_lines.append({section, nullptr});
        }
        m_lines.append({QString(), command});
    }
    updateScrollBar();
    verticalScrollBar()->setValue(0);
    viewport()->update();
}

void KeysList::updateScrollBar() {
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(lineHeight());
    verticalScrollBar()->setRange(
        0, qMax(0, static_cast<int>(m_lines.size()) * lineHeight() - viewport()->height()));
}

void KeysList::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

QList<KeysList::Spot> KeysList::spots(int line) const {
    QList<Spot> spots;
    if (line < 0 || line >= m_lines.size() || !m_lines.at(line).command)
        return spots;
    const Command &command = *m_lines.at(line).command;
    const int top = line * lineHeight() - verticalScrollBar()->value() + px(7);
    int right = viewport()->width() - px(20);
    const auto add = [&](Spot::What what, int key, int width) {
        spots.append({what, key, QRect(right - width, top, width, lineHeight() - px(14))});
        right -= width + px(6);
    };
    if (line == m_hovered || line == m_waiting) {
        add(Spot::What::Add, -1, px(26));
        if (command.keys() != command.usualKeys)
            add(Spot::What::Reset, -1, px(26));
    }
    const QFontMetrics metrics(uiFont(12, Weight::Medium));
    const auto keys = command.keys();
    for (qsizetype i = keys.size() - 1; i >= 0; --i)
        add(Spot::What::Key, static_cast<int>(i),
            metrics.horizontalAdvance(keyText(keys.at(i))) + px(18));
    return spots;
}

void KeysList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const int first = qMax(0, (event->rect().top() + verticalScrollBar()->value()) / lineHeight());
    for (int line = first; line < m_lines.size(); ++line) {
        const QRect where(0, line * lineHeight() - verticalScrollBar()->value(),
                          viewport()->width(), lineHeight());
        if (where.top() > event->rect().bottom())
            break;
        const Line &one = m_lines.at(line);
        if (!one.command) {
            painter.setFont(uiFont(13, Weight::Bold));
            painter.setPen(colors.second);
            painter.drawText(where.adjusted(px(8), px(8), 0, 0), Qt::AlignVCenter, one.section);
            continue;
        }
        const bool waiting = line == m_waiting;
        if (waiting || line == m_hovered) {
            painter.setPen(waiting ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
            painter.setBrush(colors.tint(0.05));
            painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -px(12), -1), px(8), px(8));
        }
        drawIcon(painter, QRect(px(8), where.top(), px(24), where.height()), one.command->icon,
                 pxf(16), colors.icon);
        painter.setFont(uiFont(14));
        painter.setPen(colors.text);
        painter.drawText(where.adjusted(px(42), 0, 0, 0), Qt::AlignVCenter, one.command->title);
        const auto keys = one.command->keys();
        for (const Spot &spot : spots(line)) {
            const bool over = spot.where.contains(m_pointer) && line == m_hovered;
            const bool replaced =
                waiting && spot.what == (m_waitingKey < 0 ? Spot::What::Add : Spot::What::Key) &&
                spot.key == m_waitingKey;
            painter.setPen(Qt::NoPen);
            painter.setBrush(replaced ? colors.accent : colors.tint(over ? 0.18 : 0.10));
            painter.drawRoundedRect(spot.where, px(6), px(6));
            const QColor ink = replaced ? colors.onAccent : colors.text;
            if (spot.what == Spot::What::Key) {
                painter.setFont(uiFont(12, Weight::Medium));
                painter.setPen(ink);
                painter.drawText(spot.where, Qt::AlignCenter, keyText(keys.at(spot.key)));
            } else {
                drawIcon(painter, spot.where,
                         spot.what == Spot::What::Add ? Icon::Plus : Icon::Undo, pxf(14), ink);
            }
        }
    }
}

bool KeysList::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_hovered = -1;
        viewport()->update();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void KeysList::mouseMoveEvent(QMouseEvent *event) {
    m_pointer = event->position().toPoint();
    m_hovered = (m_pointer.y() + verticalScrollBar()->value()) / lineHeight();
    viewport()->update();
}

void KeysList::mouseReleaseEvent(QMouseEvent *event) {
    mouseMoveEvent(event);
    for (const Spot &spot : spots(m_hovered)) {
        if (!spot.where.contains(m_pointer))
            continue;
        Command *command = m_lines.at(m_hovered).command;
        if (spot.what == Spot::What::Reset) {
            m_commands.setKeys(command->id, command->usualKeys);
            m_waiting = -1;
            emit changed();
            emit told(tr("“%1” is back to its default shortcuts.").arg(command->title));
        } else {
            wait(m_hovered, spot.key);
        }
        viewport()->update();
        return;
    }
    m_waiting = -1;
    emit told({});
    viewport()->update();
}

void KeysList::wait(int line, int key) {
    m_waiting = line;
    m_waitingKey = key;
    m_taken = {};
    setFocus();
    emit told(key < 0 ? tr("Press another shortcut for “%1”, or Esc to cancel.")
                            .arg(m_lines.at(line).command->title)
                      : tr("Press a new shortcut for “%1”. Delete removes it, Esc cancels.")
                            .arg(m_lines.at(line).command->title));
}

bool KeysList::event(QEvent *event) {
    // Every key belongs to this list while it waits, also Tab and those of the commands.
    if (m_waiting >= 0 && (event->type() == QEvent::ShortcutOverride)) {
        event->accept();
        return true;
    }
    if (m_waiting >= 0 && event->type() == QEvent::KeyPress) {
        keyPressEvent(static_cast<QKeyEvent *>(event));
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void KeysList::keyPressEvent(QKeyEvent *event) {
    if (m_waiting < 0) {
        event->ignore();
        return;
    }
    event->accept();
    const int key = event->key();
    if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt ||
        key == Qt::Key_Meta || key == Qt::Key_AltGr || key == Qt::Key_unknown)
        return;
    const bool plain = !(event->modifiers() & ~Qt::KeypadModifier);
    if (plain && key == Qt::Key_Escape) {
        m_waiting = -1;
        emit told({});
        viewport()->update();
        return;
    }
    Command *command = m_lines.at(m_waiting).command;
    if (plain && (key == Qt::Key_Delete || key == Qt::Key_Backspace) && m_waitingKey >= 0) {
        auto keys = command->keys();
        keys.removeAt(m_waitingKey);
        m_commands.setKeys(command->id, keys);
        m_waiting = -1;
        emit changed();
        emit told({});
        viewport()->update();
        return;
    }
    const QString text = event->text();
    if (!(event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier)) && !text.isEmpty() &&
        text.front().isLetterOrNumber() && !(event->modifiers() & Qt::KeypadModifier)) {
        emit told(tr("Plain letters search in the list. Use a letter with Ctrl or Alt."));
        return;
    }
    accept(QKeySequence(event->keyCombination()));
}

void KeysList::accept(const QKeySequence &keys) {
    Command *command = m_lines.at(m_waiting).command;
    const Command *owner = m_commands.ownerOf(keys);
    if (owner && owner != command && m_taken != keys) {
        m_taken = keys;
        emit told(tr("%1 is used by “%2”. Press it again to reassign it, or press another one.")
                      .arg(keyText(keys), owner->title));
        return;
    }
    auto all = command->keys();
    all.removeAll(keys);
    if (m_waitingKey >= 0 && m_waitingKey < all.size())
        all[m_waitingKey] = keys;
    else
        all.append(keys);
    m_commands.setKeys(command->id, all);
    m_waiting = -1;
    emit changed();
    emit told(tr("%1 is now assigned to “%2”.").arg(keyText(keys), command->title));
    viewport()->update();
}

void KeysList::focusOutEvent(QFocusEvent *) {
    m_waiting = -1;
    viewport()->update();
}
