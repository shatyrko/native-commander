#include "toolbar_editor.h"

#include "theme.h"
#include "thin_scroll_bar.h"
#include "toolbar.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyleHints>

using namespace Qt::StringLiterals;

namespace {

constexpr int tileHeight = 36;
constexpr int rowGap = 6;
constexpr int stripMargin = 10;
constexpr int partHeight = 38;

Icon iconOf(const Commands &commands, const QString &item) {
    if (item == ToolbarPart::title)
        return Icon::Text;
    if (item == ToolbarPart::filter)
        return Icon::Search;
    if (item == ToolbarPart::line)
        return Icon::Minus;
    if (item == ToolbarPart::space)
        return Icon::Swap;
    const Command *command = commands.find(item);
    return command ? command->icon : Icon::None;
}

/// Whether a part is shown with its name, because its picture alone would not be understood.
bool hasText(const Commands &commands, const QString &item) {
    return item == ToolbarPart::title || item == ToolbarPart::filter ||
           (!ToolbarPart::isRepeated(item) && iconOf(commands, item) == Icon::None);
}

int tileWidth(const Commands &commands, const QString &item) {
    if (item == ToolbarPart::line)
        return px(17);
    if (item == ToolbarPart::space)
        return px(48);
    if (!hasText(commands, item))
        return px(36);
    const int icon = item == ToolbarPart::filter ? px(24) : 0;
    return QFontMetrics(uiFont(13, Weight::Medium))
               .horizontalAdvance(toolbarItemTitle(commands, item)) +
           icon + px(22);
}

void paintTile(QPainter &painter, const Commands &commands, const QString &item,
               const QRect &where) {
    const Colors &colors = Theme::the().colors();
    painter.setRenderHint(QPainter::Antialiasing);
    if (item == ToolbarPart::line) {
        painter.fillRect(QRect(where.center().x(), where.center().y() - px(10), 1, px(20)),
                         colors.tint(0.30));
        return;
    }
    if (item == ToolbarPart::space) {
        painter.setPen(QPen(colors.tint(0.30), 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(where).adjusted(3.5, 3.5, -3.5, -3.5), px(7), px(7));
        drawIcon(painter, where, Icon::Swap, pxf(14), colors.second);
        return;
    }
    if (!hasText(commands, item)) {
        drawIcon(painter, where, iconOf(commands, item), pxf(20), colors.icon);
        return;
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.tint(0.08));
    painter.drawRoundedRect(QRectF(where).adjusted(1, 2, -1, -2), px(8), px(8));
    int left = px(11);
    if (item == ToolbarPart::filter) {
        drawIcon(painter, QRect(where.left() + px(8), where.top(), px(18), where.height()),
                 Icon::Search, pxf(15), colors.second);
        left += px(22);
    }
    painter.setFont(uiFont(13, Weight::Medium));
    painter.setPen(colors.text);
    painter.drawText(where.adjusted(left, 0, 0, 0), Qt::AlignVCenter,
                     toolbarItemTitle(commands, item));
}

/// What is dragged, below the pointer. Pale where it would be dropped into nothing.
class HeldTile : public QWidget {
public:
    HeldTile(QWidget *window, const Commands &commands, QString item)
        : QWidget(window), m_commands(commands), m_item(std::move(item)) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        resize(tileWidth(commands, m_item) + px(8), px(tileHeight) + px(4));
        show();
        raise();
    }
    void moveTo(const QPoint &globalPosition, bool stays) {
        move(parentWidget()->mapFromGlobal(globalPosition) - rect().center());
        if (stays != m_stays) {
            m_stays = stays;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(m_stays ? 1 : 0.5);
        painter.setPen(QPen(m_stays ? colors.accent : colors.tint(0.16), 1.5));
        painter.setBrush(colors.raised);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), px(9), px(9));
        paintTile(painter, m_commands, m_item, rect().adjusted(px(4), 0, -px(4), 0));
    }

private:
    const Commands &m_commands;
    QString m_item;
    bool m_stays = true;
};

bool isDragged(const QPoint &from, const QPoint &to) {
    return (to - from).manhattanLength() >= QGuiApplication::styleHints()->startDragDistance();
}

} // namespace

QString toolbarItemTitle(const Commands &commands, const QString &item) {
    if (item == ToolbarPart::title)
        return ToolbarStrip::tr("Folder Name");
    if (item == ToolbarPart::filter)
        return ToolbarStrip::tr("Filter");
    if (item == ToolbarPart::line)
        return ToolbarStrip::tr("Line");
    if (item == ToolbarPart::space)
        return ToolbarStrip::tr("Flexible Space");
    const Command *command = commands.find(item);
    return command ? command->title : item;
}

// ---- The strip ----

ToolbarStrip::ToolbarStrip(const Commands &commands, QWidget *parent)
    : QWidget(parent), m_commands(commands) {
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

/// The page can be closed with a key in the middle of a drag.
ToolbarStrip::~ToolbarStrip() {
    delete m_held;
}

void ToolbarStrip::setItems(const QStringList &items) {
    m_items = items;
    m_current = qBound(-1, m_current, static_cast<int>(m_items.size()) - 1);
    layOut();
}

QSize ToolbarStrip::sizeHint() const {
    return {px(300), m_height};
}

void ToolbarStrip::layOut() {
    m_places.clear();
    const int margin = px(stripMargin);
    QPoint at(margin, margin);
    for (const QString &item : std::as_const(m_items)) {
        const int wide = tileWidth(m_commands, item);
        if (at.x() > margin && at.x() + wide > width() - margin)
            at = {margin, at.y() + px(tileHeight + rowGap)};
        m_places.append(QRect(at, QSize(wide, px(tileHeight))));
        at.rx() += wide + px(2);
    }
    const int height = at.y() + px(tileHeight) + margin;
    if (height != m_height) {
        m_height = height;
        setFixedHeight(height);
    }
    update();
}

void ToolbarStrip::resizeEvent(QResizeEvent *event) {
    if (event->size().width() != event->oldSize().width())
        layOut();
}

int ToolbarStrip::indexAt(const QPoint &point) const {
    for (int i = 0; i < m_places.size(); ++i)
        if (m_places.at(i).adjusted(0, 0, px(2), 0).contains(point))
            return i;
    return -1;
}

int ToolbarStrip::gapAt(const QPoint &point) const {
    int last = 0;
    for (int i = 0; i < m_places.size(); ++i) {
        const QRect &where = m_places.at(i);
        if (point.y() < where.top() - px(rowGap) / 2)
            break;
        if (point.y() <= where.bottom() + px(rowGap) / 2 && point.x() < where.center().x())
            return i;
        last = i + 1;
    }
    return last;
}

void ToolbarStrip::insert(int index, const QString &item) {
    index = qBound(0, index, static_cast<int>(m_items.size()));
    if (const auto old = m_items.indexOf(item); old >= 0 && !ToolbarPart::isRepeated(item)) {
        m_items.removeAt(old);
        index -= old < index ? 1 : 0;
    }
    m_items.insert(index, item);
    m_current = index;
    layOut();
    emit changed();
}

void ToolbarStrip::removeAt(int index) {
    if (index < 0 || index >= m_items.size())
        return;
    m_items.removeAt(index);
    m_current = qMin(index, static_cast<int>(m_items.size()) - 1);
    layOut();
    emit changed();
}

void ToolbarStrip::toggle(const QString &item) {
    if (m_items.contains(item) && !ToolbarPart::isRepeated(item))
        removeAt(static_cast<int>(m_items.indexOf(item)));
    else
        insert(m_current < 0 ? static_cast<int>(m_items.size()) : m_current + 1, item);
}

bool ToolbarStrip::hover(const QPoint &globalPosition) {
    const QPoint point = mapFromGlobal(globalPosition);
    const bool inside = rect().adjusted(-px(6), -px(6), px(6), px(6)).contains(point);
    m_gap = inside ? gapAt(point) : -1;
    update();
    return inside;
}

void ToolbarStrip::endHover() {
    m_gap = -1;
    update();
}

bool ToolbarStrip::drop(const QString &item, const QPoint &globalPosition) {
    const bool inside = hover(globalPosition);
    const int gap = m_gap;
    endHover();
    if (inside)
        insert(gap, item);
    return inside;
}

void ToolbarStrip::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(m_gap >= 0 ? colors.accent : colors.tint(0.16), 1));
    painter.setBrush(colors.tint(0.03));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(10), px(10));
    for (int i = 0; i < m_items.size(); ++i) {
        const QRect &where = m_places.at(i);
        painter.setOpacity(m_held && i == m_pressed ? 0.25 : 1);
        if (i == m_current && !m_held) {
            painter.setPen(hasFocus() ? QPen(colors.accent, 2) : QPen(Qt::NoPen));
            painter.setBrush(colors.tint(0.10));
            painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -1, -1), px(8), px(8));
        }
        paintTile(painter, m_commands, m_items.at(i), where);
    }
    painter.setOpacity(1);
    if (m_gap >= 0) {
        // At the end of a row when the next part begins another one.
        const QRect mark = m_gap < m_places.size() ? m_places.at(m_gap)
                           : m_places.isEmpty()
                               ? QRect(px(stripMargin), px(stripMargin), 0, px(tileHeight))
                               : m_places.constLast().translated(m_places.constLast().width(), 0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.accent);
        painter.drawRoundedRect(QRectF(mark.left() - 2, mark.top() + 2, 3, mark.height() - 4), 1.5,
                                1.5);
    }
}

void ToolbarStrip::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    m_pressedAt = event->position().toPoint();
    m_pressed = m_current = indexAt(m_pressedAt);
    update();
}

void ToolbarStrip::mouseMoveEvent(QMouseEvent *event) {
    if (m_pressed < 0 || !(event->buttons() & Qt::LeftButton))
        return;
    if (!m_held) {
        if (!isDragged(m_pressedAt, event->position().toPoint()))
            return;
        m_held = new HeldTile(window(), m_commands, m_items.at(m_pressed));
    }
    const QPoint point = event->globalPosition().toPoint();
    static_cast<HeldTile *>(m_held.data())->moveTo(point, hover(point));
}

void ToolbarStrip::stopDrag() {
    delete m_held;
    m_pressed = -1;
    endHover();
}

void ToolbarStrip::mouseReleaseEvent(QMouseEvent *event) {
    const int from = m_pressed;
    const bool dragged = m_held;
    const QPoint point = event->globalPosition().toPoint();
    const int gap = dragged && hover(point) ? m_gap : -1;
    stopDrag();
    if (!dragged || from < 0)
        return;
    if (gap < 0) {
        removeAt(from);
        return;
    }
    if (gap == from || gap == from + 1)
        return;
    const QString item = m_items.takeAt(from);
    m_current = gap - (from < gap ? 1 : 0);
    m_items.insert(m_current, item);
    layOut();
    emit changed();
}

bool ToolbarStrip::event(QEvent *event) {
    if (event->type() == QEvent::ToolTip) {
        const int index = indexAt(static_cast<QHelpEvent *>(event)->pos());
        setToolTip(index < 0 ? QString() : toolbarItemTitle(m_commands, m_items.at(index)));
    }
    return QWidget::event(event);
}

void ToolbarStrip::keyPressEvent(QKeyEvent *event) {
    const int last = static_cast<int>(m_items.size()) - 1;
    const bool carries = event->modifiers() & Qt::AltModifier;
    const int key = event->key();
    if (key == Qt::Key_Escape && m_held) {
        stopDrag();
        return;
    }
    if (key == Qt::Key_Left || key == Qt::Key_Right) {
        const int wanted = m_current + (key == Qt::Key_Left ? -1 : 1);
        if (wanted < 0 || wanted > last)
            return;
        if (carries && m_current >= 0) {
            m_items.swapItemsAt(m_current, wanted);
            m_current = wanted;
            layOut();
            emit changed();
        }
        m_current = wanted;
    } else if (key == Qt::Key_Home || key == Qt::Key_End) {
        m_current = key == Qt::Key_Home ? qMin(0, last) : last;
    } else if (key == Qt::Key_Delete || key == Qt::Key_Backspace) {
        removeAt(m_current);
    } else {
        event->ignore();
        return;
    }
    update();
}

void ToolbarStrip::focusInEvent(QFocusEvent *) {
    if (m_current < 0 && !m_items.isEmpty())
        m_current = 0;
    update();
}

void ToolbarStrip::focusOutEvent(QFocusEvent *) {
    update();
}

// ---- What there is ----

ToolbarParts::ToolbarParts(const Commands &commands, ToolbarStrip &strip, QWidget *parent)
    : QAbstractScrollArea(parent), m_commands(commands), m_strip(strip) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&strip, &ToolbarStrip::changed, viewport(), qOverload<>(&QWidget::update));
    setFilter({});
}

ToolbarParts::~ToolbarParts() {
    delete m_held;
}

void ToolbarParts::setFilter(const QString &text) {
    m_lines.clear();
    QString section;
    const auto add = [&](const QString &group, const QString &item) {
        if (!text.isEmpty() && !group.contains(text, Qt::CaseInsensitive) &&
            !toolbarItemTitle(m_commands, item).contains(text, Qt::CaseInsensitive))
            return;
        if (group != section) {
            section = group;
            m_lines.append({section, {}});
        }
        m_lines.append({{}, item});
    };
    for (const auto part :
         {ToolbarPart::title, ToolbarPart::filter, ToolbarPart::line, ToolbarPart::space})
        add(tr("Parts of the Toolbar"), part);
    for (const Command *command : m_commands.all())
        add(command->group, command->id);
    m_current = m_hovered = -1;
    updateScrollBar();
    verticalScrollBar()->setValue(0);
    viewport()->update();
}

void ToolbarParts::updateScrollBar() {
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(partHeight));
    verticalScrollBar()->setRange(
        0, qMax(0, static_cast<int>(m_lines.size()) * px(partHeight) - viewport()->height()));
}

void ToolbarParts::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

QRect ToolbarParts::rectOf(int line) const {
    return {0, line * px(partHeight) - verticalScrollBar()->value(), viewport()->width() - px(12),
            px(partHeight)};
}

int ToolbarParts::lineAt(const QPoint &point) const {
    const int line = (point.y() + verticalScrollBar()->value()) / px(partHeight);
    return viewport()->rect().contains(point) && line < m_lines.size() &&
                   !m_lines.at(line).item.isEmpty()
               ? line
               : -1;
}

QRect ToolbarParts::show(const QString &item) {
    for (int i = 0; i < m_lines.size(); ++i)
        if (m_lines.at(i).item == item) {
            setCurrent(i);
            return rectOf(i);
        }
    return {};
}

void ToolbarParts::setCurrent(int line) {
    m_current = line;
    const int top = line * px(partHeight);
    // The title of a section comes along with its first line.
    const int above = line > 0 && m_lines.at(line - 1).item.isEmpty() ? px(partHeight) : 0;
    QScrollBar *bar = verticalScrollBar();
    bar->setValue(qBound(top + px(partHeight) - viewport()->height(), bar->value(), top - above));
    viewport()->update();
}

void ToolbarParts::takeKeys() {
    setFocus();
    for (int i = 0; i < m_lines.size() && m_current < 0; ++i)
        if (!m_lines.at(i).item.isEmpty())
            setCurrent(i);
}

void ToolbarParts::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const int first = (event->rect().top() + verticalScrollBar()->value()) / px(partHeight);
    for (int i = qMax(0, first); i < m_lines.size(); ++i) {
        const QRect where = rectOf(i);
        if (where.top() > event->rect().bottom())
            break;
        const Line &line = m_lines.at(i);
        if (line.item.isEmpty()) {
            painter.setFont(uiFont(13, Weight::Bold));
            painter.setPen(colors.second);
            painter.drawText(where.adjusted(px(8), px(8), 0, 0), Qt::AlignVCenter, line.section);
            continue;
        }
        const bool current = i == m_current && hasFocus();
        if (current || i == m_hovered) {
            painter.setPen(current ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
            painter.setBrush(colors.tint(0.05));
            painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -1, -1), px(8), px(8));
        }
        drawIcon(painter, QRect(px(8), where.top(), px(24), where.height()),
                 iconOf(m_commands, line.item), pxf(17), colors.icon);
        painter.setFont(uiFont(14));
        painter.setPen(colors.text);
        painter.drawText(where.adjusted(px(42), 0, 0, 0), Qt::AlignVCenter,
                         toolbarItemTitle(m_commands, line.item));
        const QRect mark(where.right() - px(34), where.top(), px(24), where.height());
        if (ToolbarPart::isRepeated(line.item))
            drawIcon(painter, mark, Icon::Plus, pxf(16), colors.second);
        else if (m_strip.items().contains(line.item))
            drawIcon(painter, mark, Icon::Check, pxf(17), colors.accent);
        else if (current || i == m_hovered)
            drawIcon(painter, mark, Icon::Plus, pxf(16), colors.second);
    }
}

bool ToolbarParts::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_hovered = -1;
        viewport()->update();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void ToolbarParts::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    m_pressedAt = event->position().toPoint();
    m_pressed = lineAt(m_pressedAt);
}

void ToolbarParts::mouseMoveEvent(QMouseEvent *event) {
    const QPoint point = event->position().toPoint();
    m_hovered = m_held ? -1 : lineAt(point);
    viewport()->update();
    if (m_pressed < 0 || !(event->buttons() & Qt::LeftButton))
        return;
    if (!m_held) {
        if (!isDragged(m_pressedAt, point))
            return;
        m_held = new HeldTile(window(), m_commands, m_lines.at(m_pressed).item);
    }
    const QPoint global = event->globalPosition().toPoint();
    static_cast<HeldTile *>(m_held.data())->moveTo(global, m_strip.hover(global));
}

void ToolbarParts::mouseReleaseEvent(QMouseEvent *event) {
    const int line = m_pressed;
    m_pressed = -1;
    if (line < 0)
        return;
    const QString item = m_lines.at(line).item;
    if (m_held) {
        delete m_held;
        m_strip.drop(item, event->globalPosition().toPoint());
    } else if (lineAt(event->position().toPoint()) == line) {
        m_current = line;
        m_strip.toggle(item);
    }
}

void ToolbarParts::keyPressEvent(QKeyEvent *event) {
    const int key = event->key();
    if (key == Qt::Key_Up || key == Qt::Key_Down) {
        const int by = key == Qt::Key_Up ? -1 : 1;
        int line = m_current + by;
        while (line >= 0 && line < m_lines.size() && m_lines.at(line).item.isEmpty())
            line += by;
        if (line < 0)
            emit keysReturned();
        else if (line < m_lines.size())
            setCurrent(line);
        return;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) {
        if (m_current >= 0)
            m_strip.toggle(m_lines.at(m_current).item);
        return;
    }
    event->ignore();
}

void ToolbarParts::focusInEvent(QFocusEvent *) {
    takeKeys();
    viewport()->update();
}

void ToolbarParts::focusOutEvent(QFocusEvent *) {
    viewport()->update();
}
