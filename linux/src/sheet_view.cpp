#include "sheet_view.h"

#include "latin_key.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {

constexpr int widestColumn = 340;
constexpr int narrowestColumn = 44;
/// So many cells say enough about how wide a column has to be.
constexpr qsizetype mostMeasured = 20'000;

/// The cells of a row of Markdown: `| a | b\|c |`.
QStringList cellsOf(QStringView line) {
    QStringList cells;
    QString cell;
    for (qsizetype at = line.startsWith(u'|') ? 1 : 0; at < line.size(); ++at) {
        const QChar letter = line.at(at);
        if (letter == u'\\' && at + 1 < line.size() && line.at(at + 1).unicode() < 128 &&
            line.at(at + 1).isPrint() && !line.at(at + 1).isLetterOrNumber()) {
            cell += line.at(++at);
        } else if (letter == u'|') {
            cells << cell.trimmed();
            cell.clear();
        } else if (letter == u'<' && line.sliced(at).startsWith("<br>"_L1)) {
            cell += u' ';
            at += 3;
        } else {
            cell += letter;
        }
    }
    return cells;
}

bool isNumber(QStringView text) {
    bool any = false;
    for (const QChar letter : text) {
        any = any || letter.isDigit();
        if (!letter.isDigit() && !u"+-−.,' \u00A0\u202F%()€$£¥Ee"_s.contains(letter))
            return false;
    }
    return any;
}

} // namespace

QList<Sheet> sheetsIn(const QString &markdown) {
    QList<Sheet> sheets;
    QString name;
    int inTable = 0; // How many lines of it there were.
    for (const QStringView line : QStringView(markdown).split(u'\n')) {
        if (line.startsWith(u'|')) {
            if (inTable == 0)
                sheets.append({std::exchange(name, {}), {}, false});
            // The line below the head has only dashes.
            if (inTable != 1)
                sheets.last().rows.append(cellsOf(line));
            ++inTable;
            continue;
        }
        inTable = 0;
        if (line.startsWith("## "_L1))
            name = cellsOf(QString(line.sliced(3).toString() + u'|')).value(0);
        else if (line.startsWith(u'…') && !sheets.isEmpty())
            sheets.last().isCut = true;
    }
    return sheets;
}

SheetView::SheetView(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&Theme::the(), &Theme::changed, this, [this] {
        measure();
        viewport()->update();
    });
}

void SheetView::setSheets(const QList<Sheet> &sheets) {
    m_sheets = sheets;
    m_current = -1;
    setCurrent(0);
}

void SheetView::setZoom(int zoom) {
    m_zoom = zoom;
    measure();
}

void SheetView::setCurrent(int sheet) {
    if (m_sheets.isEmpty() || sheet == m_current)
        return;
    m_current = qBound(0, sheet, static_cast<int>(m_sheets.size()) - 1);
    m_from = m_to = {};
    measure();
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(0);
}

int SheetView::rowHeight() const {
    return px(28 + 2 * qMax(-4, m_zoom));
}

int SheetView::tabsHeight() const {
    return m_sheets.size() > 1 ? px(38) : 0;
}

int SheetView::numbersWidth() const {
    const QString last = QString::number(m_sheets.isEmpty() ? 1 : sheet().rows.size());
    return QFontMetrics(uiFont(11 + m_zoom)).horizontalAdvance(last) + px(20);
}

void SheetView::measure() {
    m_lefts = {0};
    m_isNumber.clear();
    if (m_sheets.isEmpty())
        return;
    const QList<QStringList> &rows = sheet().rows;
    const qsizetype columns = rows.value(0).size();
    const qsizetype measured =
        qMin(rows.size(), qMax<qsizetype>(20, mostMeasured / qMax<qsizetype>(1, columns)));
    const QFontMetrics metrics(uiFont(13 + m_zoom));
    const QFontMetrics bold(uiFont(13 + m_zoom, Weight::Bold));
    const int most = px(widestColumn + 20 * m_zoom);
    for (qsizetype column = 0; column < columns; ++column) {
        int width = bold.horizontalAdvance(rows.constFirst().at(column));
        int numbers = 0;
        int filled = 0;
        for (qsizetype row = 1; row < measured; ++row) {
            const QString text = rows.at(row).value(column);
            if (text.isEmpty())
                continue;
            ++filled;
            numbers += isNumber(text);
            // A long text is as wide as possible anyway.
            width = qMax(width, text.size() > 200 ? most : metrics.horizontalAdvance(text));
        }
        m_isNumber.append(filled > 0 && numbers * 10 >= filled * 8);
        m_lefts.append(m_lefts.constLast() + qBound(px(narrowestColumn), width + px(24), most));
    }
    updateScrollBars();
    viewport()->update();
}

QSize SheetView::contentSize() const {
    if (m_sheets.isEmpty())
        return {};
    return {
        numbersWidth() + m_lefts.constLast() + px(8),
        static_cast<int>(qMin<qsizetype>(sheet().rows.size() + (sheet().isCut ? 1 : 0), 10'000)) *
                rowHeight() +
            tabsHeight() + px(8)};
}

void SheetView::updateScrollBars() {
    const QSize content = contentSize();
    verticalScrollBar()->setPageStep(viewport()->height() - rowHeight() - tabsHeight());
    verticalScrollBar()->setSingleStep(rowHeight());
    verticalScrollBar()->setRange(0, qMax(0, content.height() - viewport()->height()));
    horizontalScrollBar()->setPageStep(viewport()->width() - numbersWidth());
    horizontalScrollBar()->setSingleStep(px(40));
    horizontalScrollBar()->setRange(0, qMax(0, content.width() - viewport()->width()));
}

void SheetView::resizeEvent(QResizeEvent *) {
    updateScrollBars();
}

void SheetView::changeEvent(QEvent *event) {
    QAbstractScrollArea::changeEvent(event);
    if (event->type() == QEvent::FontChange)
        measure();
}

QRect SheetView::chosen() const {
    if (m_from.row < 0 || m_to.row < 0)
        return {};
    return QRect(QPoint(qMin(m_from.column, m_to.column), qMin(m_from.row, m_to.row)),
                 QPoint(qMax(m_from.column, m_to.column), qMax(m_from.row, m_to.row)));
}

QList<QRect> SheetView::tabs() const {
    QList<QRect> tabs;
    if (tabsHeight() == 0)
        return tabs;
    const QFontMetrics metrics(uiFont(13, Weight::Medium));
    int left = px(8);
    for (const Sheet &one : m_sheets) {
        const int width = qMin(px(200), metrics.horizontalAdvance(one.name) + px(24));
        tabs.append({left, viewport()->height() - tabsHeight() + px(5), width, px(28)});
        left += width + px(4);
    }
    // The current one can always be seen.
    const int over = tabs.at(m_current).right() + px(8) - viewport()->width();
    if (over > 0)
        for (QRect &tab : tabs)
            tab.translate(-over, 0);
    return tabs;
}

void SheetView::paintEvent(QPaintEvent *) {
    if (m_sheets.isEmpty())
        return;
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    const QList<QStringList> &rows = sheet().rows;
    const int high = rowHeight();
    const int numbers = numbersWidth();
    const int bottom = viewport()->height() - tabsHeight();
    const int away = horizontalScrollBar()->value();
    const auto firstColumn = static_cast<int>(qMax<qsizetype>(
        0, std::upper_bound(m_lefts.cbegin(), m_lefts.cend(), away) - m_lefts.cbegin() - 1));
    const QRect chosenCells = chosen();
    const QFont usual = uiFont(13 + m_zoom);
    const QFont head = uiFont(13 + m_zoom, Weight::Bold);
    const QFont number = uiFont(11 + m_zoom);
    const QFontMetrics metrics(usual);

    const auto drawRow = [&](int row, int top) {
        const QStringList &cells = rows.at(row);
        painter.setClipRect(QRect(numbers, 0, viewport()->width() - numbers, bottom));
        if (row > 0 && row % 2 == 0)
            painter.fillRect(QRect(numbers, top, viewport()->width(), high), colors.tint(0.03));
        painter.setFont(row == 0 ? head : usual);
        for (int column = firstColumn; column + 1 < m_lefts.size(); ++column) {
            const QRect cell(numbers + m_lefts.at(column) - away, top,
                             m_lefts.at(column + 1) - m_lefts.at(column), high);
            if (cell.left() >= viewport()->width())
                break;
            const bool isChosen = chosenCells.contains(column, row);
            if (isChosen)
                painter.fillRect(cell, mixed(colors.pane, colors.accent, 0.35));
            painter.setPen(colors.text);
            QString text = cells.value(column);
            // To cut a very long text would take longer than to draw all others.
            if (text.size() > 300)
                text.truncate(300);
            const QRect inside = cell.adjusted(px(10), 0, -px(10), 0);
            painter.drawText(inside,
                             Qt::AlignVCenter | Qt::TextSingleLine |
                                 (m_isNumber.at(column) ? Qt::AlignRight : Qt::AlignLeft),
                             (row == 0 ? QFontMetrics(head) : metrics)
                                 .elidedText(text, Qt::ElideRight, inside.width()));
        }
        painter.setClipRect(QRect(0, 0, numbers, bottom));
        painter.setFont(number);
        painter.setPen(colors.second);
        painter.drawText(QRect(0, top, numbers - px(8), high), Qt::AlignVCenter | Qt::AlignRight,
                         QString::number(row + 1));
    };

    const int start = 1 + verticalScrollBar()->value() / high;
    int top = high - verticalScrollBar()->value() % high;
    int row = start;
    for (; row < rows.size() && top < bottom; ++row, top += high)
        drawRow(row, top);
    if (row >= rows.size() && sheet().isCut) {
        painter.setClipRect(QRect(0, 0, viewport()->width(), bottom));
        painter.setFont(usual);
        painter.setPen(colors.second);
        painter.drawText(QRect(numbers + px(10), top, viewport()->width(), high), Qt::AlignVCenter,
                         tr("There are more rows"));
    }
    // The head lies above the rows that go below it.
    painter.setClipping(false);
    painter.fillRect(QRect(0, 0, viewport()->width(), high), colors.pane);
    painter.fillRect(QRect(0, 0, viewport()->width(), high), colors.tint(0.05));
    drawRow(0, 0);
    painter.setClipping(false);
    painter.fillRect(QRect(0, high - 1, viewport()->width(), 1), colors.tint(0.12));

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(uiFont(13, Weight::Medium));
    const QList<QRect> places = tabs();
    for (qsizetype i = 0; i < places.size(); ++i) {
        const QRect tab = places.at(i);
        const bool isCurrent = i == m_current;
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(isCurrent ? 0.14 : 0.05));
        painter.drawRoundedRect(tab, px(7), px(7));
        painter.setPen(isCurrent ? colors.text : colors.second);
        painter.drawText(
            tab, Qt::AlignCenter,
            QFontMetrics(painter.font())
                .elidedText(m_sheets.at(i).name, Qt::ElideRight, tab.width() - px(16)));
    }
}

SheetView::Cell SheetView::cellAt(const QPoint &position) const {
    if (m_lefts.size() < 2)
        return {};
    const int across = position.x() - numbersWidth() + horizontalScrollBar()->value();
    const auto column = static_cast<int>(
        std::upper_bound(m_lefts.cbegin(), m_lefts.cend(), across) - m_lefts.cbegin() - 1);
    const int row = position.y() < rowHeight()
                        ? 0
                        : (position.y() + verticalScrollBar()->value()) / rowHeight();
    return {qBound(0, row, static_cast<int>(sheet().rows.size()) - 1),
            qBound(0, column, static_cast<int>(m_lefts.size()) - 2)};
}

void SheetView::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || m_sheets.isEmpty())
        return;
    const QPoint at = event->position().toPoint();
    if (at.y() >= viewport()->height() - tabsHeight()) {
        const QList<QRect> places = tabs();
        for (qsizetype i = 0; i < places.size(); ++i)
            if (places.at(i).contains(at))
                setCurrent(static_cast<int>(i));
        return;
    }
    const Cell cell = cellAt(at);
    if (!(event->modifiers() & Qt::ShiftModifier) || m_from.row < 0)
        m_from = cell;
    m_to = cell;
    // A click on the number of a row takes all of it.
    if (at.x() < numbersWidth()) {
        m_from.column = 0;
        m_to.column = static_cast<int>(m_lefts.size()) - 2;
    }
    viewport()->update();
}

void SheetView::mouseMoveEvent(QMouseEvent *event) {
    if (!(event->buttons() & Qt::LeftButton) || m_from.row < 0)
        return;
    const QPoint at = event->position().toPoint();
    m_to = cellAt(at);
    scrollTo(at);
    viewport()->update();
}

/// Goes on when the pointer leaves the table with the button down.
void SheetView::scrollTo(const QPoint &position) {
    const QRect inside(numbersWidth(), rowHeight(), viewport()->width() - numbersWidth(),
                       viewport()->height() - rowHeight() - tabsHeight());
    const auto beyond = [](int at, int low, int high) {
        return at < low ? at - low : at > high ? at - high : 0;
    };
    QScrollBar *across = horizontalScrollBar();
    QScrollBar *down = verticalScrollBar();
    across->setValue(across->value() + beyond(position.x(), inside.left(), inside.right()) / 2);
    down->setValue(down->value() + beyond(position.y(), inside.top(), inside.bottom()) / 2);
}

QString SheetView::chosenText() const {
    if (m_sheets.isEmpty())
        return {};
    QRect cells = chosen();
    if (cells.isNull())
        cells = QRect(0, 0, static_cast<int>(m_lefts.size()) - 1,
                      static_cast<int>(sheet().rows.size()));
    QStringList lines;
    for (int row = cells.top(); row <= cells.bottom(); ++row)
        lines << sheet().rows.at(row).mid(cells.left(), cells.width()).join(u'\t');
    return lines.join(u'\n');
}

void SheetView::copy() const {
    QGuiApplication::clipboard()->setText(chosenText());
}

void SheetView::selectAll() {
    if (m_sheets.isEmpty())
        return;
    m_from = {0, 0};
    m_to = {static_cast<int>(sheet().rows.size()) - 1, static_cast<int>(m_lefts.size()) - 2};
    viewport()->update();
}

bool SheetView::handleKey(QKeyEvent *event) {
    const auto scroll = [](QScrollBar *bar, int to) {
        bar->setValue(to);
        return true;
    };
    const bool isControl = event->modifiers() & Qt::ControlModifier;
    switch (latinKey(event)) {
    // The keys of spreadsheets.
    case Qt::Key_PageUp:
        if (isControl && m_current > 0)
            setCurrent(m_current - 1);
        return isControl || scroll(verticalScrollBar(),
                                   verticalScrollBar()->value() - verticalScrollBar()->pageStep());
    case Qt::Key_PageDown:
        if (isControl)
            setCurrent(qMin(m_current + 1, static_cast<int>(m_sheets.size()) - 1));
        return isControl || scroll(verticalScrollBar(),
                                   verticalScrollBar()->value() + verticalScrollBar()->pageStep());
    default:
        return false;
    }
}
