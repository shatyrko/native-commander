#include "controls.h"

#include "theme.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {

/// A click with the mouse shows no ring: the person knows where the pointer is.
bool cameByKey(const QWidget *widget) {
    return widget->property("nc-key").toBool();
}

void rememberReason(QWidget *widget, const QFocusEvent *event) {
    const Qt::FocusReason reason = event->reason();
    widget->setProperty("nc-key", event->gotFocus() && reason != Qt::MouseFocusReason &&
                                      reason != Qt::OtherFocusReason);
    widget->update();
}

} // namespace

void drawFocusRing(QPainter &painter, const QWidget *widget, double radius) {
    if (!widget->hasFocus() || !cameByKey(widget))
        return;
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(Theme::the().colors().accent, 2));
    painter.drawRoundedRect(QRectF(widget->rect()).adjusted(1, 1, -1, -1), radius, radius);
}

// ---- IconButton ----

IconButton::IconButton(Icon icon, const QString &tip, QWidget *parent)
    : QWidget(parent), m_icon(icon) {
    setToolTip(tip);
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

IconButton::IconButton(const Command *command, QWidget *parent)
    : IconButton(command->icon, Commands::tip(*command), parent) {
    m_command = command;
    connect(this, &IconButton::clicked, this, [command] {
        if (command->isPossible())
            command->run();
    });
}

QSize IconButton::sizeHint() const {
    // A few commands have no picture that would tell what they do.
    if (m_icon == Icon::None && m_command)
        return {QFontMetrics(uiFont(13, Weight::Medium)).horizontalAdvance(m_command->title) +
                    px(20),
                px(36)};
    return {px(34), px(m_round ? 34 : 36)};
}

void IconButton::setIcon(Icon icon) {
    m_icon = icon;
    update();
}

void IconButton::setOn(bool on) {
    if (on != m_on) {
        m_on = on;
        update();
    }
}

void IconButton::setBadge(const QString &text) {
    if (text != m_badge) {
        m_badge = text;
        update();
    }
}

void IconButton::updateState() {
    if (!m_command)
        return;
    setEnabled(m_command->isPossible());
    setOn(m_command->isOn());
}

bool IconButton::event(QEvent *event) {
    // The keys may have changed since the button was made.
    if (event->type() == QEvent::ToolTip && m_command)
        setToolTip(Commands::tip(*m_command));
    return QWidget::event(event);
}

void IconButton::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool red = m_danger && m_hovered;
    const double strength = m_pressed ? 0.16 : m_on ? 0.12 : m_hovered ? 0.08 : m_round ? 0.06 : 0;
    const QRectF plate = QRectF(rect()).adjusted(1, 1, -1, -1);
    const double radius = m_round ? plate.height() / 2 : pxf(9);
    if (isEnabled() && (strength > 0 || red)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(red ? colors.danger : colors.tint(strength));
        painter.drawRoundedRect(plate, radius, radius);
    }
    QColor ink = red ? QColor(Qt::white) : colors.icon;
    if (!isEnabled())
        ink = colors.tint(0.28);
    drawIcon(painter, rect(), m_icon, pxf(20), ink);
    if (m_icon == Icon::None && m_command) {
        painter.setFont(uiFont(13, Weight::Medium));
        painter.setPen(isEnabled() ? colors.text : ink);
        painter.drawText(rect(), Qt::AlignCenter, m_command->title);
    }
    if (!m_badge.isEmpty()) {
        painter.setFont(uiFont(12, Weight::Bold));
        const double width =
            qMax(pxf(16), painter.fontMetrics().horizontalAdvance(m_badge) + pxf(8));
        const QRectF badge(this->width() - width, 0, width, pxf(16));
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(badge, pxf(8), pxf(8));
        painter.setPen(colors.onAccent);
        painter.drawText(badge, Qt::AlignCenter, m_badge);
    }
}

void IconButton::enterEvent(QEnterEvent *) {
    m_hovered = true;
    update();
}

void IconButton::leaveEvent(QEvent *) {
    m_hovered = m_pressed = false;
    update();
}

void IconButton::mousePressEvent(QMouseEvent *event) {
    m_pressed = event->button() == Qt::LeftButton;
    update();
}

void IconButton::mouseReleaseEvent(QMouseEvent *event) {
    const bool click = m_pressed && rect().contains(event->position().toPoint());
    m_pressed = false;
    update();
    if (click)
        emit clicked();
}

// ---- Button ----

Button::Button(const QString &text, Kind kind, QWidget *parent)
    : QWidget(parent), m_text(text), m_kind(kind) {
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Button::setText(const QString &text) {
    m_text = text;
    updateGeometry();
    update();
}

void Button::setIcon(Icon icon) {
    m_icon = icon;
    updateGeometry();
    update();
}

QSize Button::sizeHint() const {
    const int text = QFontMetrics(uiFont(14, Weight::Medium)).horizontalAdvance(m_text);
    return {qMax(px(84), text + px(m_icon == Icon::None ? 32 : 54)), px(36)};
}

void Button::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(isEnabled() ? 1 : 0.4);
    QColor ground = colors.tint(m_pressed ? 0.17 : m_hovered ? 0.13 : 0.09);
    QColor ink = colors.text;
    if (m_kind != Kind::Usual) {
        ground = m_kind == Kind::Main ? colors.accent : colors.danger;
        ink = m_kind == Kind::Main ? colors.onAccent : QColor(Qt::white);
        if (m_hovered || m_pressed)
            ground = mixed(ground, m_pressed ? QColor(Qt::black) : ink, m_pressed ? 0.14 : 0.10);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(ground);
    painter.drawRoundedRect(QRectF(rect()), pxf(9), pxf(9));
    painter.setFont(uiFont(14, Weight::Medium));
    painter.setPen(ink);
    const int text = painter.fontMetrics().horizontalAdvance(m_text);
    const int icon = m_icon == Icon::None ? 0 : px(24);
    const int left = (width() - text - icon) / 2;
    if (icon)
        drawIcon(painter, QRect(left, 0, px(18), height()), m_icon, pxf(16), ink);
    painter.drawText(QRect(left + icon, 0, text + 2, height()), Qt::AlignVCenter, m_text);
    drawFocusRing(painter, this, pxf(9));
}

void Button::enterEvent(QEnterEvent *) {
    m_hovered = true;
    update();
}

void Button::leaveEvent(QEvent *) {
    m_hovered = m_pressed = false;
    update();
}

void Button::mousePressEvent(QMouseEvent *event) {
    m_pressed = event->button() == Qt::LeftButton;
    update();
}

void Button::mouseReleaseEvent(QMouseEvent *event) {
    const bool click = m_pressed && rect().contains(event->position().toPoint());
    m_pressed = false;
    update();
    if (click)
        emit clicked();
}

void Button::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
        event->key() == Qt::Key_Space)
        emit clicked();
    else
        QWidget::keyPressEvent(event);
}

void Button::focusInEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

void Button::focusOutEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

void Button::changeEvent(QEvent *event) {
    if (event->type() == QEvent::EnabledChange)
        update();
    QWidget::changeEvent(event);
}

// ---- Switch ----

Switch::Switch(const QString &text, bool on, QWidget *parent)
    : QWidget(parent), m_text(text), m_on(on) {
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Switch::setOn(bool on) {
    m_on = on;
    update();
}

void Switch::setNote(const QString &note) {
    m_note = note;
    updateGeometry();
    update();
}

QSize Switch::sizeHint() const {
    const int text = QFontMetrics(uiFont(14)).horizontalAdvance(m_text);
    const int note = QFontMetrics(uiFont(12)).horizontalAdvance(m_note);
    return {qMax(text, note) + px(76), px(m_note.isEmpty() ? 38 : 54)};
}

void Switch::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(isEnabled() ? 1 : 0.4);
    const int room = width() - px(56);
    painter.setFont(uiFont(14));
    painter.setPen(colors.text);
    const QRect text(px(4), m_note.isEmpty() ? 0 : px(7), room,
                     m_note.isEmpty() ? height() : px(20));
    painter.drawText(text, Qt::AlignVCenter, m_text);
    if (!m_note.isEmpty()) {
        painter.setFont(uiFont(12));
        painter.setPen(colors.second);
        painter.drawText(QRect(px(4), px(28), room, px(18)), Qt::AlignVCenter,
                         painter.fontMetrics().elidedText(m_note, Qt::ElideRight, room));
    }
    const QRectF track(width() - pxf(42), (height() - pxf(22)) / 2, pxf(38), pxf(22));
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_on ? colors.accent : colors.tint(0.20));
    painter.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const double side = track.height() - pxf(6);
    painter.setBrush(m_on ? colors.onAccent : QColor(Qt::white));
    painter.drawEllipse(QRectF(m_on ? track.right() - side - pxf(3) : track.left() + pxf(3),
                               track.top() + pxf(3), side, side));
    drawFocusRing(painter, this, pxf(9));
}

void Switch::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || !rect().contains(event->position().toPoint()))
        return;
    setOn(!m_on);
    emit toggled(m_on);
}

void Switch::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Space) {
        setOn(!m_on);
        emit toggled(m_on);
    } else {
        QWidget::keyPressEvent(event);
    }
}

void Switch::focusInEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

void Switch::focusOutEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

// ---- Choice ----

Choice::Choice(const QStringList &titles, int current, QWidget *parent)
    : QWidget(parent), m_titles(titles), m_current(current) {
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Choice::setCurrent(int index) {
    m_current = index;
    update();
}

void Choice::setTitles(const QStringList &titles) {
    m_titles = titles;
    updateGeometry();
    update();
}

int Choice::widthOf(int index) const {
    return QFontMetrics(uiFont(13, Weight::Medium)).horizontalAdvance(m_titles.at(index)) + px(28);
}

QSize Choice::sizeHint() const {
    int width = px(6);
    for (int index = 0; index < m_titles.size(); ++index)
        width += widthOf(index);
    return {width, px(36)};
}

void Choice::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.tint(0.07));
    painter.drawRoundedRect(rect(), pxf(9), pxf(9));
    painter.setFont(uiFont(13, Weight::Medium));
    int left = px(3);
    for (int index = 0; index < m_titles.size(); ++index) {
        const QRect where(left, px(3), widthOf(index), height() - 2 * px(3));
        const bool current = index == m_current;
        if (current) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.accent);
            painter.drawRoundedRect(where, pxf(7), pxf(7));
        }
        painter.setPen(current ? colors.onAccent : colors.text);
        painter.drawText(where, Qt::AlignCenter, m_titles.at(index));
        left += where.width();
    }
    drawFocusRing(painter, this, pxf(9));
}

void Choice::mousePressEvent(QMouseEvent *event) {
    int left = px(3);
    for (int index = 0; index < m_titles.size(); ++index) {
        left += widthOf(index);
        if (event->position().x() < left) {
            setCurrent(index);
            emit chosen(index);
            return;
        }
    }
}

void Choice::keyPressEvent(QKeyEvent *event) {
    const int by = event->key() == Qt::Key_Left ? -1 : event->key() == Qt::Key_Right ? 1 : 0;
    const int wanted = m_current + by;
    if (by == 0 || wanted < 0 || wanted >= m_titles.size()) {
        QWidget::keyPressEvent(event);
        return;
    }
    setCurrent(wanted);
    emit chosen(wanted);
}

void Choice::focusInEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

void Choice::focusOutEvent(QFocusEvent *event) {
    rememberReason(this, event);
}

// ---- TextField ----

TextField::TextField(const QString &text, QWidget *parent) : QLineEdit(text, parent) {
    setFrame(false);
    connect(&Theme::the(), &Theme::changed, this, &TextField::updateLooks);
    updateLooks();
}

void TextField::setIcon(Icon icon) {
    m_icon = icon;
    updateLooks();
}

QSize TextField::sizeHint() const {
    return {px(220), px(36)};
}

void TextField::updateLooks() {
    const Colors &colors = Theme::the().colors();
    setFont(uiFont(14));
    setFixedHeight(px(36));
    setTextMargins(px(m_icon == Icon::None ? 8 : 30), 0, px(8), 0);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Text, colors.text);
    palette.setColor(QPalette::PlaceholderText, colors.quiet);
    palette.setColor(QPalette::Highlight, colors.accent);
    palette.setColor(QPalette::HighlightedText, colors.onAccent);
    palette.setColor(QPalette::Base, Qt::transparent);
    setPalette(palette);
}

void TextField::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(colors.tint(0.06));
        painter.setPen(hasFocus() ? QPen(colors.accent, 1.5) : QPen(colors.tint(0.12), 1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), pxf(9), pxf(9));
        drawIcon(painter, QRect(px(8), 0, px(24), height()), m_icon, pxf(16), colors.icon);
    }
    QLineEdit::paintEvent(event);
}

// ---- Label ----

Label::Label(const QString &text, int size, Weight weight, Ink ink, QWidget *parent)
    : QLabel(text, parent), m_size(size), m_weight(weight), m_ink(ink) {
    setTextFormat(Qt::PlainText);
    connect(&Theme::the(), &Theme::changed, this, &Label::updateLooks);
    updateLooks();
}

void Label::setInk(Ink ink) {
    m_ink = ink;
    updateLooks();
}

void Label::updateLooks() {
    const Colors &colors = Theme::the().colors();
    setFont(uiFont(m_size, m_weight));
    QPalette palette = this->palette();
    palette.setColor(QPalette::WindowText, m_ink == Ink::Text     ? colors.text
                                           : m_ink == Ink::Second ? colors.second
                                           : m_ink == Ink::Quiet  ? colors.quiet
                                           : m_ink == Ink::Good   ? colors.good
                                           : m_ink == Ink::Danger ? colors.danger
                                                                  : colors.warning);
    setPalette(palette);
}
