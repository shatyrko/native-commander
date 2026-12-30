#include "shelf_panel.h"

#include "clipboard.h"
#include "files_outside.h"
#include "format.h"
#include "theme.h"

#include <QDropEvent>
#include <QMimeData>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {
constexpr int barHeight = 40;
constexpr int footHeight = 52;
constexpr int peekWidth = 290;
/// So long the pointer rests on the button before something opens, or stays away before it closes.
constexpr int patience = 260;
} // namespace

// ---- The panel ----

ShelfPanel::ShelfPanel(Shelf &shelf, QWidget *parent)
    : QWidget(parent), m_shelf(shelf), m_view(new ShelfView(shelf, this)),
      m_section(new IconButton(Icon::Plus, tr("New Section"), this)),
      m_more(new IconButton(Icon::Menu, tr("More"), this)),
      m_hide(new IconButton(Icon::X, tr("Hide the Drop Zone"), this)),
      m_copy(new Button(tr("Copy to"), Button::Kind::Usual, this)),
      m_move(new Button(tr("Move to"), Button::Kind::Usual, this)) {
    m_copy->setIcon(Icon::Copy);
    m_move->setIcon(Icon::Move);
    m_copy->setFocusPolicy(Qt::NoFocus);
    m_move->setFocusPolicy(Qt::NoFocus);
    connect(m_section, &IconButton::clicked, this, &ShelfPanel::sectionWanted);
    connect(m_more, &IconButton::clicked, this,
            [this] { emit menuWanted(m_more->mapToGlobal(QPoint(0, m_more->height() + px(4)))); });
    connect(m_hide, &IconButton::clicked, this, &ShelfPanel::hideWanted);
    connect(m_copy, &Button::clicked, this, [this] { emit whereToWanted(false, m_copy); });
    connect(m_move, &Button::clicked, this, [this] { emit whereToWanted(true, m_move); });
    connect(&shelf, &Shelf::changed, this, &ShelfPanel::update);
    connect(&Theme::the(), &Theme::changed, this, &ShelfPanel::place);
    update();
}

void ShelfPanel::update() {
    m_section->setEnabled(m_shelf.sections().size() < Shelf::mostSections);
    place();
    QWidget::update();
}

void ShelfPanel::resizeEvent(QResizeEvent *) {
    place();
}

void ShelfPanel::place() {
    const int bar = px(barHeight);
    int right = width() - px(8);
    for (IconButton *button : {m_hide, m_more, m_section}) {
        const QSize size = button->sizeHint();
        right -= size.width();
        button->setGeometry(right, (bar - size.height()) / 2 - px(2), size.width(), size.height());
        right -= px(2);
    }
    const bool any = m_shelf.count() > 0;
    m_copy->setVisible(any);
    m_move->setVisible(any);
    const int foot = any ? px(footHeight) : 0;
    m_view->setGeometry(0, bar, width(), height() - bar - foot);
    if (!any)
        return;
    const int tall = m_copy->sizeHint().height();
    const int top = height() - foot + (foot - tall) / 2 + px(2);
    const int half = (width() - px(28) - px(8)) / 2;
    m_copy->setGeometry(px(14), top, half, tall);
    m_move->setGeometry(px(14) + half + px(8), top, half, tall);
}

void ShelfPanel::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRect bar(0, -px(2), width(), px(barHeight));
    drawIcon(painter, QRect(px(14), bar.top(), px(22), bar.height()), Icon::Shelf, pxf(18),
             colors.icon);
    const QRect text(px(44), bar.top(), m_section->x() - px(50), bar.height());
    painter.setFont(uiFont(14, Weight::Bold));
    painter.setPen(colors.text);
    const QString title = tr("Drop Zone");
    painter.drawText(text, Qt::AlignVCenter,
                     painter.fontMetrics().elidedText(title, Qt::ElideRight, text.width()));
    const int left = painter.fontMetrics().horizontalAdvance(title) + px(8);
    const QString count = m_shelf.count() > 0 ? formatCount(m_shelf.count()) : QString();
    painter.setFont(uiFont(12));
    if (left + painter.fontMetrics().horizontalAdvance(count) <= text.width()) {
        painter.setPen(colors.second);
        painter.drawText(text.adjusted(left, px(1), 0, 0), Qt::AlignVCenter, count);
    }
    if (m_shelf.count() > 0)
        painter.fillRect(QRectF(px(14), height() - px(footHeight), width() - px(28), 1),
                         colors.tint(0.09));
}

// ---- The look below the button ----

ShelfPeek::ShelfPeek(Shelf &shelf, IconButton *button, QWidget *window)
    : QWidget(window), m_shelf(shelf), m_button(button), m_view(new ShelfView(shelf, this)) {
    hide();
    button->setAcceptDrops(true);
    button->installEventFilter(this);
    m_view->viewport()->installEventFilter(this);
    m_wait.setSingleShot(true);
    m_wait.setInterval(patience);
    connect(&m_wait, &QTimer::timeout, this, [this] {
        if (m_here && isHidden())
            open(false);
        else if (!m_here)
            close();
    });
    connect(&shelf, &Shelf::changed, this, [this] {
        if (!isOpen())
            return;
        if (m_shelf.count() == 0 && !m_dragging)
            close();
        else
            place();
    });
}

void ShelfPeek::setUseful(bool useful) {
    m_useful = useful;
    if (!useful)
        close();
}

void ShelfPeek::open(bool dragging) {
    if (!m_useful || (m_shelf.count() == 0 && !dragging))
        return;
    m_dragging = dragging;
    m_shelf.look();
    place();
    show();
    raise();
}

void ShelfPeek::close() {
    m_wait.stop();
    m_here = m_dragging = false;
    hide();
}

void ShelfPeek::place() {
    const QWidget *window = parentWidget();
    const QPoint below = m_button->mapTo(window, QPoint(m_button->width() / 2, m_button->height()));
    const int wide = qMin(px(peekWidth), window->width() - px(16));
    const int least = m_shelf.count() == 0 ? px(86) : 0;
    const int tall =
        qMin(qMax(least, m_view->contentHeight()) + px(6), qMax(px(120), window->height() * 3 / 5));
    const int left = qBound(px(8), below.x() - wide / 2, window->width() - wide - px(8));
    setGeometry(left, below.y() + px(4), wide, tall);
    m_view->setGeometry(rect().adjusted(px(2), px(3), -px(2), -px(3)));
}

/// Leaving the button on the way to the files must not close them at once.
void ShelfPeek::pointerIs(bool here) {
    m_here = here;
    m_wait.start();
}

void ShelfPeek::enterEvent(QEnterEvent *) {
    pointerIs(true);
}

void ShelfPeek::leaveEvent(QEvent *) {
    pointerIs(false);
}

bool ShelfPeek::eventFilter(QObject *watched, QEvent *event) {
    const bool button = watched == m_button;
    switch (event->type()) {
    case QEvent::Enter:
    case QEvent::Leave:
        if (button)
            pointerIs(event->type() == QEvent::Enter);
        break;
    case QEvent::MouseButtonPress:
        // The click opens the panel.
        if (button)
            close();
        break;
    case QEvent::ToolTip:
        if (button && isOpen())
            return true;
        break;
    case QEvent::DragEnter: {
        auto *drag = static_cast<QDragEnterEvent *>(event);
        if (!button) {
            pointerIs(true);
            break;
        }
        if (!drag->mimeData()->hasUrls() || isFromArchive(drag->mimeData()) ||
            pathsIn(drag->mimeData()).isEmpty())
            return true;
        drag->setDropAction(Qt::CopyAction);
        drag->accept();
        pointerIs(true);
        open(true);
        return true;
    }
    case QEvent::DragMove:
        if (!button)
            break;
        static_cast<QDragMoveEvent *>(event)->setDropAction(Qt::CopyAction);
        event->accept();
        return true;
    case QEvent::DragLeave:
        pointerIs(false);
        return button;
    case QEvent::Drop: {
        m_dragging = false;
        pointerIs(true);
        if (!button)
            break;
        auto *drop = static_cast<QDropEvent *>(event);
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        m_shelf.put(pathsIn(drop->mimeData()), {m_shelf.latest(), -1});
        return true;
    }
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void ShelfPeek::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(colors.tint(0.16), 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(12), px(12));
}
