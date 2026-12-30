#include "palette.h"

#include "controls.h"
#include "palette_list.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>

namespace {
constexpr int lineHeight = 40;
constexpr int cardWidth = 640;
} // namespace

int matchScore(const QString &typed, const QString &text) {
    if (typed.isEmpty())
        return 1;
    const QString wanted = typed.toCaseFolded();
    const QString all = text.toCaseFolded();
    const qsizetype whole = all.indexOf(wanted);
    if (whole >= 0) {
        const bool atWord = whole == 0 || !all.at(whole - 1).isLetterOrNumber();
        return 1000 + (atWord ? 500 : 0) - static_cast<int>(qMin<qsizetype>(all.size(), 200));
    }
    int score = 0;
    qsizetype at = 0;
    bool inRow = false;
    for (const QChar letter : wanted) {
        if (letter.isSpace()) {
            inRow = false;
            continue;
        }
        const qsizetype found = all.indexOf(letter, at);
        if (found < 0)
            return 0;
        const bool atWord = found == 0 || !all.at(found - 1).isLetterOrNumber();
        score += atWord ? 30 : inRow && found == at ? 15 : 1;
        inRow = true;
        at = found + 1;
    }
    // Letters that are spread over a long text are chance.
    return score >= 10 * wanted.size() ? score : 0;
}

// ---- PaletteList ----

PaletteList::PaletteList(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
}

void PaletteList::setFound(QList<Found> found) {
    m_found = std::move(found);
    m_current = 0;
    m_lastPointer = QCursor::pos();
    updateScrollBar();
    verticalScrollBar()->setValue(0);
    viewport()->update();
}

void PaletteList::updateScrollBar() {
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(lineHeight));
    const int length = static_cast<int>(m_found.size()) * px(lineHeight);
    verticalScrollBar()->setRange(0, qMax(0, length - viewport()->height()));
}

int PaletteList::wantedHeight(int most) const {
    return qMin(most, qMax(1, static_cast<int>(m_found.size())) * px(lineHeight));
}

void PaletteList::move(int by) {
    if (m_found.isEmpty())
        return;
    const int count = static_cast<int>(m_found.size());
    m_current =
        qAbs(by) == 1 ? (m_current + by + count) % count : qBound(0, m_current + by, count - 1);
    QScrollBar *bar = verticalScrollBar();
    const int top = m_current * px(lineHeight);
    if (top < bar->value())
        bar->setValue(top);
    else if (top + px(lineHeight) > bar->value() + viewport()->height())
        bar->setValue(top + px(lineHeight) - viewport()->height());
    viewport()->update();
}

const Found *PaletteList::current() const {
    return m_current < m_found.size() ? &m_found.at(m_current) : nullptr;
}

int PaletteList::lineAt(int y) const {
    const int line = (y + verticalScrollBar()->value()) / px(lineHeight);
    return line < m_found.size() ? line : -1;
}

void PaletteList::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

void PaletteList::mouseMoveEvent(QMouseEvent *event) {
    // The list moving below a resting pointer must not change what was chosen by a key.
    const QPoint pointer = event->globalPosition().toPoint();
    if (pointer == m_lastPointer)
        return;
    m_lastPointer = pointer;
    const int line = lineAt(event->position().toPoint().y());
    if (line >= 0 && line != m_current) {
        m_current = line;
        viewport()->update();
    }
}

void PaletteList::mouseReleaseEvent(QMouseEvent *event) {
    const int line = lineAt(event->position().toPoint().y());
    if (line < 0 || event->button() != Qt::LeftButton)
        return;
    m_current = line;
    emit chosen();
}

void PaletteList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_found.isEmpty()) {
        painter.setFont(uiFont(14));
        painter.setPen(colors.second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter, tr("Nothing found"));
        return;
    }
    const int height = px(lineHeight);
    const int first = qMax(0, (event->rect().top() + verticalScrollBar()->value()) / height);
    for (int line = first; line < m_found.size(); ++line) {
        const QRect where(0, line * height - verticalScrollBar()->value(), viewport()->width(),
                          height);
        if (where.top() > event->rect().bottom())
            break;
        const Found &found = m_found.at(line);
        const bool current = line == m_current;
        if (current) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.accent);
            painter.drawRoundedRect(where.adjusted(px(8), 1, -px(8), -1), px(8), px(8));
        }
        const QColor text = current ? colors.onAccent : colors.text;
        const QColor second = current ? withAlpha(colors.onAccent, 0.85) : colors.second;
        const QRect sign(px(18), where.top(), px(24), height);
        if (found.picture.isNull())
            drawIcon(painter, sign, found.icon, pxf(18), current ? text : colors.icon);
        else
            found.picture.paint(&painter, sign);
        int right = where.right() - px(20);
        painter.setFont(uiFont(12));
        painter.setPen(second);
        if (!found.keys.isEmpty()) {
            painter.drawText(QRect(0, where.top(), right, height),
                             Qt::AlignVCenter | Qt::AlignRight, found.keys);
            right -= painter.fontMetrics().horizontalAdvance(found.keys) + px(16);
        }
        const QFont titleFont = uiFont(14, Weight::Medium);
        const int left = px(52);
        const int wanted = QFontMetrics(titleFont).horizontalAdvance(found.title) + px(2);
        const int titleWidth = qMin(wanted, right - left);
        painter.setFont(titleFont);
        painter.setPen(text);
        painter.drawText(
            QRect(left, where.top(), titleWidth, height), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(found.title, Qt::ElideMiddle, titleWidth));
        const int noteLeft = left + titleWidth + px(12);
        if (right - noteLeft > px(40)) {
            painter.setFont(uiFont(13));
            painter.setPen(second);
            painter.drawText(
                QRect(noteLeft, where.top(), right - noteLeft, height), Qt::AlignVCenter,
                painter.fontMetrics().elidedText(found.note, Qt::ElideMiddle, right - noteLeft));
        }
    }
}

// ---- Palette ----

Palette::Palette(QWidget *window, const QString &hint, Search search)
    : QWidget(window), m_window(window), m_card(new QWidget(this)),
      m_field(new TextField({}, m_card)), m_list(new PaletteList(m_card)),
      m_search(std::move(search)) {
    m_field->setPlaceholderText(hint);
    m_field->setIcon(Icon::Search);
    m_field->installEventFilter(this);
    m_card->installEventFilter(this);
    window->installEventFilter(this);
    connect(m_field, &QLineEdit::textChanged, this, &Palette::look);
    connect(m_list, &PaletteList::chosen, this, [this] { choose(); });
}

Palette::~Palette() = default;

bool Palette::event(QEvent *event) {
    // The keys of the commands do nothing while this is open.
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void Palette::open() {
    m_before = m_window->focusWidget();
    setGeometry(m_window->rect());
    show();
    raise();
    look({});
    m_field->setFocus();
}

void Palette::done() {
    if (m_before)
        m_before->setFocus();
    hide();
    deleteLater();
    emit closed();
}

void Palette::look(const QString &text) {
    m_list->setFound(m_search(text.trimmed()));
    place();
}

void Palette::choose(bool other) {
    const Found *found = m_list->current();
    if (!found)
        return;
    const auto run = other && found->runOther ? found->runOther : found->run;
    done();
    run();
}

void Palette::place() {
    const int width = qMin(px(cardWidth), this->width() - px(40));
    const int margin = px(12);
    const int field = m_field->height();
    const int list = m_list->wantedHeight(qMin(px(lineHeight) * 11, height() * 6 / 10));
    m_card->setGeometry((this->width() - width) / 2, px(84), width, field + list + 3 * margin);
    m_field->setGeometry(margin, margin, width - 2 * margin, field);
    m_list->setGeometry(1, field + 2 * margin, width - 2, list);
}

void Palette::paintEvent(QPaintEvent *) {
    QPainter(this).fillRect(rect(), QColor(0, 0, 0, Theme::the().colors().dark ? 90 : 50));
}

void Palette::mousePressEvent(QMouseEvent *) {
    done();
}

bool Palette::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        place();
    } else if (watched == m_card && event->type() == QEvent::Paint) {
        const Colors &colors = Theme::the().colors();
        QPainter painter(m_card);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(colors.raised);
        painter.setPen(QPen(colors.tint(0.14), 1));
        painter.drawRoundedRect(QRectF(m_card->rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(16),
                                px(16));
        return true;
    } else if (watched == m_card && event->type() == QEvent::MouseButtonPress) {
        return true;
    } else if (watched == m_field && event->type() == QEvent::KeyPress) {
        switch (static_cast<QKeyEvent *>(event)->key()) {
        case Qt::Key_Escape:
            done();
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            choose(static_cast<QKeyEvent *>(event)->modifiers() & Qt::ShiftModifier);
            return true;
        case Qt::Key_Down:
        case Qt::Key_Tab:
            m_list->move(1);
            return true;
        case Qt::Key_Up:
        case Qt::Key_Backtab:
            m_list->move(-1);
            return true;
        case Qt::Key_PageDown:
            m_list->move(10);
            return true;
        case Qt::Key_PageUp:
            m_list->move(-10);
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}
