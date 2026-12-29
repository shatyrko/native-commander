#include "path_bar.h"

#include "format.h"
#include "icons.h"
#include "theme.h"

#include <QContextMenuEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {
constexpr int separatorWidth = 18;
constexpr int partPadding = 5;
} // namespace

PathBar::PathBar(QWidget *parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(&Theme::the(), &Theme::changed, this, &PathBar::measure);
}

void PathBar::setPath(const QByteArray &path) {
    m_path = path;
    m_hovered = -1;
    stopEditing();
    measure();
}

void PathBar::setOn(bool active) {
    m_active = active;
    update();
}

void PathBar::setGround(const QColor &ground) {
    m_ground = ground;
    update();
}

void PathBar::measure() {
    m_parts.clear();
    QList<QByteArray> folders{m_path};
    while (folders.constFirst().size() > 1)
        folders.prepend(parentOf(folders.constFirst()));

    const QFontMetrics metrics(uiFont(14, Weight::Medium));
    const QByteArray home = homeFolder();
    int left = 0;
    for (const QByteArray &folder : std::as_const(folders)) {
        Part part;
        part.path = folder;
        // The home folder is a place of its own: the way to it says nothing.
        if (folder == home) {
            m_parts.clear();
            left = 0;
        }
        part.text = folder == home       ? u"~"_s
                    : folder.size() == 1 ? u"/"_s
                                         : readable(nameOf(folder));
        if (folder.isEmpty())
            continue;
        part.left = left;
        part.width = metrics.horizontalAdvance(part.text) + 2 * px(partPadding);
        left += part.width + px(separatorWidth);
        m_parts.append(part);
    }
    m_length = m_parts.isEmpty() ? 0 : m_parts.constLast().left + m_parts.constLast().width;
    m_scroll = qMax(0, m_length - width());
    updateGeometry();
    update();
}

QSize PathBar::sizeHint() const {
    return {m_editor ? qMax(m_length + px(40), px(280)) : m_length, px(28)};
}

QSize PathBar::minimumSizeHint() const {
    return {px(40), px(28)};
}

void PathBar::resizeEvent(QResizeEvent *) {
    // The end of a path says where one is.
    m_scroll = qMax(0, m_length - width());
    if (m_editor)
        m_editor->setGeometry(rect());
}

int PathBar::partAt(int x) const {
    for (qsizetype i = 0; i < m_parts.size(); ++i) {
        const int left = m_parts.at(i).left - m_scroll;
        if (x >= left && x < left + m_parts.at(i).width)
            return static_cast<int>(i);
    }
    return -1;
}

void PathBar::paintEvent(QPaintEvent *) {
    if (m_editor)
        return;
    const Colors &colors = Theme::the().colors();
    const bool painted = m_active && Theme::the().paneStyle() == Theme::PaneStyle::Painted;
    const QColor strong = painted ? colors.onAccent : colors.text;
    const QColor weak = painted ? withAlpha(colors.onAccent, 0.8) : colors.second;

    QPixmap picture;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    for (qsizetype i = 0; i < m_parts.size(); ++i) {
        const Part &part = m_parts.at(i);
        const bool last = i + 1 == m_parts.size();
        const QRect where(part.left - m_scroll, 0, part.width, height());
        if (m_hovered == i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(strong, 0.09));
            painter.drawRoundedRect(where.adjusted(0, px(2), 0, -px(2)), px(6), px(6));
        }
        painter.setFont(uiFont(14, last ? Weight::Bold : Weight::Medium));
        painter.setPen(last || m_hovered == i ? strong : weak);
        painter.drawText(where, Qt::AlignCenter, part.text);
        if (!last)
            drawIcon(painter, QRect(where.right() + 1, 0, px(separatorWidth), height()),
                     Icon::ChevronRight, pxf(12), withAlpha(strong, 0.45));
    }

    // The edge fades where the path goes on.
    const QColor ground = painted              ? colors.accent
                          : m_ground.isValid() ? m_ground
                                               : colors.pane;
    const int fade = px(26);
    const auto fadeOut = [&](const QRect &where, bool toRight) {
        QLinearGradient gradient(where.topLeft(), where.topRight());
        gradient.setColorAt(toRight ? 1 : 0, ground);
        gradient.setColorAt(toRight ? 0 : 1, withAlpha(ground, 0));
        painter.fillRect(where, gradient);
    };
    if (m_scroll > 0)
        fadeOut(QRect(0, 0, fade, height()), false);
    if (m_scroll + width() < m_length)
        fadeOut(QRect(width() - fade, 0, fade, height()), true);
}

void PathBar::mousePressEvent(QMouseEvent *event) {
    event->accept();
}

void PathBar::mouseReleaseEvent(QMouseEvent *event) {
    const int part = partAt(event->position().toPoint().x());
    if (event->button() != Qt::LeftButton || part < 0)
        return;
    if (part + 1 == m_parts.size())
        startEditing();
    else
        emit folderWanted(m_parts.at(part).path);
}

void PathBar::mouseMoveEvent(QMouseEvent *event) {
    const int part = partAt(event->position().toPoint().x());
    if (part != m_hovered) {
        m_hovered = part;
        update();
    }
}

void PathBar::leaveEvent(QEvent *) {
    m_hovered = -1;
    update();
}

void PathBar::wheelEvent(QWheelEvent *event) {
    const QPoint delta =
        event->pixelDelta().isNull() ? event->angleDelta() / 2 : event->pixelDelta();
    const int by = delta.x() != 0 ? delta.x() : delta.y();
    m_scroll = qBound(0, m_scroll - by, qMax(0, m_length - width()));
    event->accept();
    update();
}

void PathBar::contextMenuEvent(QContextMenuEvent *event) {
    const int part = partAt(event->pos().x());
    if (part >= 0)
        emit menuWanted(m_parts.at(part).path, event->globalPos());
}

void PathBar::startEditing() {
    if (m_editor) {
        m_editor->selectAll();
        return;
    }
    const Colors &colors = Theme::the().colors();
    m_editor = new QLineEdit(readable(m_path), this);
    m_editor->setFrame(false);
    m_editor->setFont(uiFont(14));
    m_editor->setStyleSheet(
        u"QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: %4px; "
        "padding: 0 %4px; selection-background-color: %3; selection-color: %5; }"_s
            .arg(colors.raised.name(), colors.text.name(QColor::HexArgb), colors.accent.name())
            .arg(px(6))
            .arg(colors.onAccent.name()));
    m_editor->installEventFilter(this);
    m_editor->setGeometry(rect());
    m_editor->show();
    m_editor->setFocus();
    m_editor->selectAll();
    updateGeometry();
    update();
}

void PathBar::stopEditing() {
    if (!m_editor)
        return;
    QLineEdit *editor = m_editor;
    m_editor = nullptr;
    editor->hide();
    editor->deleteLater();
    updateGeometry();
    update();
}

bool PathBar::eventFilter(QObject *watched, QEvent *event) {
    if (!m_editor || watched != m_editor)
        return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::FocusOut &&
        static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) {
        QMetaObject::invokeMethod(this, &PathBar::stopEditing, Qt::QueuedConnection);
    } else if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            const QByteArray folder = typedPath(m_editor->text(), m_path);
            stopEditing();
            emit finished();
            if (!folder.isEmpty())
                emit folderWanted(folder);
            return true;
        }
        if (key == Qt::Key_Escape) {
            stopEditing();
            emit finished();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
