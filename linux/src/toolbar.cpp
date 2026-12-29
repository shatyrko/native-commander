#include "toolbar.h"

#include "latin_key.h"
#include "menu.h"
#include "theme.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleHints>
#include <QWindow>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {
constexpr int barHeight = 52;
constexpr int filterWidth = 210;
constexpr int filterLeast = 120;
constexpr int titleLeast = 90;
constexpr int titleMost = 260;
constexpr int gap = 3;
constexpr int importantRank = 50;
constexpr int mostImportantRank = 85;
constexpr auto placesMenu = "go.placesMenu"_L1;

/// Buttons with a small number go into the menu first. What a person has added is in the middle.
int rankOf(const QString &command) {
    static const QHash<QString, int> ranks{
        {u"go.refresh"_s, 10},     {u"edit.redo"_s, 15},       {u"view.hidden"_s, 20},
        {u"view.onePane"_s, 25},   {u"view.preview"_s, 26},    {u"view.columns"_s, 27},
        {u"view.list"_s, 28},      {u"view.grid"_s, 29},       {u"file.trash"_s, 30},
        {u"app.palette"_s, 35},    {u"edit.undo"_s, 40},       {u"view.inspector"_s, 42},
        {u"view.shelf"_s, 43},     {u"terminal.toggle"_s, 44}, {u"app.settings"_s, 45},
        {u"file.newFolder"_s, 50}, {u"go.forward"_s, 60},      {u"view.layouts"_s, 70},
        {u"go.back"_s, 80},        {u"view.jobs"_s, 85},       {u"go.placesMenu"_s, 88},
        {u"view.places"_s, 90},    {u"app.menu"_s, 98}};
    return ranks.value(command, 38);
}
} // namespace

const QStringList &Toolbar::usualItems() {
    static const QStringList items =
        u"view.places go.placesMenu line go.back go.forward title view.list view.grid view.columns "
        "view.preview line view.hidden go.refresh line edit.undo edit.redo file.newFolder "
        "file.trash filter line view.onePane view.layouts view.inspector view.shelf "
        "terminal.toggle view.jobs app.palette app.menu app.settings"_s.split(u' ');
    return items;
}

QStringList Toolbar::stored(const QStringList &items) {
    if (items.isEmpty())
        return {ToolbarPart::space};
    return items == usualItems() ? QStringList() : items;
}

Toolbar::Toolbar(Commands &commands, QWidget *parent)
    : QWidget(parent), m_commands(commands),
      m_more(new IconButton(Icon::ChevronDown, tr("More"), this)),
      m_close(new IconButton(Icon::X, tr("Close Window"), this)), m_filter(new TextField({}, this)),
      m_filterCount(new Label({}, 12, Weight::Normal, Ink::Second, this)) {
    m_filter->setPlaceholderText(tr("Filter by name"));
    m_filter->setIcon(Icon::Search);
    m_filter->setClearButtonEnabled(false);
    m_filter->installEventFilter(this);
    m_filterCount->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_close->setDanger(true);
    m_close->setRound(true);
    connect(m_close, &IconButton::clicked, this, &Toolbar::closeWanted);
    connect(m_more, &IconButton::clicked, this, [this] {
        auto *menu = new Menu(this);
        for (const Command *command : std::as_const(m_left))
            menu->addCommand(command, true);
        menu->openBelow(m_more);
    });
    connect(&Theme::the(), &Theme::changed, this, &Toolbar::place);
    setItems({});
}

void Toolbar::setItems(const QStringList &items) {
    m_items.clear();
    QStringList seen;
    for (const QString &id : items.isEmpty() ? usualItems() : items) {
        const bool part = id == ToolbarPart::title || id == ToolbarPart::filter;
        const bool repeated = ToolbarPart::isRepeated(id);
        // The file can be from a newer version, or changed by hand.
        if (seen.contains(id) || (!part && !repeated && !m_commands.find(id)))
            continue;
        m_items.append({id, part || repeated ? nullptr : buttonFor(id), {}});
        if (!repeated)
            seen.append(id);
    }
    for (auto [id, button] : m_buttons.asKeyValueRange())
        if (!seen.contains(id))
            button->hide();
    updateStates();
    place();
}

QSize Toolbar::sizeHint() const {
    return {px(600), px(barHeight)};
}

void Toolbar::setTitle(const QString &title) {
    m_title = title;
    place();
}

void Toolbar::setFilterCount(const QString &text) {
    m_filterCount->setText(text);
    place();
}

IconButton *Toolbar::buttonFor(const QString &command) {
    IconButton *&button = m_buttons[command];
    if (const Command *found = button ? nullptr : m_commands.find(command)) {
        button = new IconButton(found, this);
        button->hide();
    }
    return button;
}

void Toolbar::updateStates() {
    for (const Item &item : std::as_const(m_items))
        if (item.button)
            item.button->updateState();
    const Command *command = m_commands.find(placesMenu);
    if (command && m_placesMenuShown != command->isPossible())
        place();
}

/// That menu stands for the panel of the places, so it is there only without the panel.
bool Toolbar::isUseful(const Item &item) const {
    return item.id != placesMenu || item.button->command()->isPossible();
}

int Toolbar::leastWidth(const Item &item, bool tight) const {
    if (item.button)
        return item.button->sizeHint().width();
    if (item.id == ToolbarPart::title) {
        const int text = QFontMetrics(uiFont(16, Weight::Bold)).horizontalAdvance(m_title) + px(28);
        return qBound(px(titleLeast), text, px(tight ? titleLeast : titleMost));
    }
    if (item.id == ToolbarPart::filter)
        return px(tight ? filterLeast : filterWidth);
    return px(17);
}

void Toolbar::place() {
    const bool filterHere = std::ranges::any_of(
        m_items, [](const Item &item) { return item.id == ToolbarPart::filter; });
    const bool filterUsed = m_filterWanted || !m_filter->text().isEmpty();
    const bool guest = !filterHere && filterUsed;
    if (guest)
        m_items.append({ToolbarPart::filter, nullptr, {}});

    // What is shown, and how much room it needs at least. No line at the start, and no two side by
    // side when everything between them is in the menu.
    const int between = px(gap);
    const int start = px(6);
    const int right = width() - m_close->sizeHint().width() - px(12);
    QList<bool> inMenu(m_items.size(), false);
    QList<qsizetype> shown;
    bool tight = false;
    bool withoutFilter = false;
    int needed = 0;
    const auto measure = [&] {
        shown.clear();
        needed = start;
        bool afterLine = true;
        for (qsizetype i = 0; i < m_items.size(); ++i) {
            const Item &item = m_items.at(i);
            const bool line = item.id == ToolbarPart::line;
            if (inMenu.at(i) || !isUseful(item) || (line && afterLine) ||
                (withoutFilter && item.id == ToolbarPart::filter))
                continue;
            afterLine = line;
            shown.append(i);
            needed += leastWidth(item, tight) + between;
        }
        if (inMenu.contains(true))
            needed += px(38);
    };
    measure();
    while (needed > right) {
        qsizetype least = -1;
        for (const qsizetype i : std::as_const(shown))
            if (m_items.at(i).button &&
                (least < 0 || rankOf(m_items.at(i).id) < rankOf(m_items.at(least).id)))
                least = i;
        const int rank = least < 0 ? 100 : rankOf(m_items.at(least).id);
        // Before the important buttons leave, the name and the filter become smaller. Before the
        // most important ones do, the filter goes: Ctrl+F brings it back.
        if (!tight && rank >= importantRank)
            tight = true;
        else if (!withoutFilter && !filterUsed && filterHere && rank >= mostImportantRank)
            withoutFilter = true;
        else if (least >= 0)
            inMenu[least] = true;
        else
            break;
        measure();
    }
    m_left.clear();
    for (qsizetype i = 0; i < m_items.size(); ++i)
        if (inMenu.at(i))
            m_left.append(m_items.at(i).button->command());

    const auto spaces = static_cast<int>(std::ranges::count_if(
        shown, [this](qsizetype i) { return m_items.at(i).id == ToolbarPart::space; }));
    int spare = spaces ? qMax(0, right - needed) : 0;
    int spacesLeft = spaces;
    int at = start;
    m_titleRect = {};
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        Item &item = m_items[i];
        item.where = {};
        if (item.button)
            item.button->setVisible(shown.contains(i));
        if (!shown.contains(i))
            continue;
        QSize size(leastWidth(item, tight), height());
        if (item.button)
            size = item.button->sizeHint();
        else if (item.id == ToolbarPart::filter)
            size.setHeight(px(36));
        else if (item.id == ToolbarPart::space) {
            const int more = spare / spacesLeft--;
            spare -= more;
            size.rwidth() += more;
        }
        item.where = QRect(QPoint(at, (height() - size.height()) / 2), size);
        if (item.button)
            item.button->setGeometry(item.where);
        else if (item.id == ToolbarPart::filter)
            m_filter->setGeometry(item.where);
        else if (item.id == ToolbarPart::title)
            m_titleRect = item.where;
        at += size.width() + between;
    }
    const bool filterShown = (filterHere && !withoutFilter) || guest;
    m_filter->setVisible(filterShown);
    if (guest)
        m_items.removeLast();

    m_more->setVisible(!m_left.isEmpty());
    const QSize more = m_more->sizeHint();
    m_more->setGeometry(at, (height() - more.height()) / 2, more.width(), more.height());
    const QSize close = m_close->sizeHint();
    m_close->setGeometry(right + px(4), (height() - close.height()) / 2, close.width(),
                         close.height());

    m_filterCount->adjustSize();
    const QRect filter = m_filter->geometry();
    m_filterCount->move(filter.right() - m_filterCount->width() - px(10),
                        filter.center().y() - m_filterCount->height() / 2);
    m_filterCount->setVisible(filterShown);
    m_filterCount->raise();
    const Command *places = m_commands.find(placesMenu);
    m_placesMenuShown = places && places->isPossible();
    update();
}

void Toolbar::openFilter() {
    m_filterWanted = true;
    place();
    m_filter->setFocus();
    m_filter->selectAll();
}

bool Toolbar::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_filter && event->type() == QEvent::FocusOut && m_filterWanted) {
        m_filterWanted = false;
        // Not now: the field is still busy with this event.
        QMetaObject::invokeMethod(this, &Toolbar::place, Qt::QueuedConnection);
    }
    return QWidget::eventFilter(watched, event);
}

void Toolbar::resizeEvent(QResizeEvent *) {
    place();
}

void Toolbar::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setFont(uiFont(16, Weight::Bold));
    painter.setPen(colors.text);
    const QRect text = m_titleRect.adjusted(px(10), 0, -px(10), 0);
    painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                     painter.fontMetrics().elidedText(m_title, Qt::ElideMiddle, text.width()));
    for (const Item &item : std::as_const(m_items))
        if (item.id == ToolbarPart::line && !item.where.isEmpty())
            painter.fillRect(QRect(item.where.center().x(), height() / 2 - px(10), 1, px(20)),
                             colors.tint(0.14));
    if (!hasFocus())
        return;
    if (const QList<Stop> all = stops(); m_stop < all.size()) {
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(colors.accent, 2));
        const QRect where = all.at(m_stop).where;
        const int spare = qMax(0, (where.height() - px(36)) / 2);
        painter.drawRoundedRect(QRectF(where).adjusted(0, spare, 0, -spare), px(9), px(9));
    }
}

// ---- With the keys ----

QList<Toolbar::Stop> Toolbar::stops() const {
    QList<Stop> all;
    for (const Item &item : m_items) {
        if (item.where.isEmpty())
            continue;
        if (item.button)
            all.append({item.where, [button = item.button] {
                            if (button->isEnabled())
                                emit button->clicked();
                        }});
        else if (item.id == ToolbarPart::title)
            all.append({item.where, [this] {
                            emit const_cast<Toolbar *>(this)->titleClicked(
                                mapToGlobal(m_titleRect.bottomLeft()));
                        }});
        else if (item.id == ToolbarPart::filter)
            all.append({item.where, [this] { m_filter->setFocus(); }});
    }
    if (!m_left.isEmpty())
        all.append({m_more->geometry(), [this] { emit m_more->clicked(); }});
    all.append({m_close->geometry(), [this] { emit m_close->clicked(); }});
    return all;
}

void Toolbar::takeKeys() {
    m_stop = 0;
    setFocus();
}

void Toolbar::focusInEvent(QFocusEvent *) {
    update();
    emit keysTaken(true);
}

void Toolbar::focusOutEvent(QFocusEvent *) {
    update();
    emit keysTaken(false);
}

bool Toolbar::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        event->setAccepted(isKeyOfPanel(static_cast<QKeyEvent *>(event)));
        return true;
    }
    if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            emit keysReturned();
            return true;
        }
    }
    return QWidget::event(event);
}

void Toolbar::keyPressEvent(QKeyEvent *event) {
    const QList<Stop> all = stops();
    const auto last = static_cast<int>(all.size()) - 1;
    m_stop = qMin(m_stop, last);
    switch (event->key()) {
    case Qt::Key_Left:
        m_stop = m_stop > 0 ? m_stop - 1 : last;
        break;
    case Qt::Key_Right:
        m_stop = m_stop < last ? m_stop + 1 : 0;
        break;
    case Qt::Key_Home:
        m_stop = 0;
        break;
    case Qt::Key_End:
        m_stop = last;
        break;
    case Qt::Key_Down:
    case Qt::Key_Escape:
        emit keysReturned();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space: {
        // The command decides where the keys go. If it does not care, they return to the files.
        const auto press = all.at(m_stop).press;
        emit keysReturned();
        press();
        return;
    }
    default:
        event->ignore();
        return;
    }
    update();
}

// ---- The mouse ----

void Toolbar::contextMenuEvent(QContextMenuEvent *event) {
    QString under;
    for (const Item &item : std::as_const(m_items))
        if (item.where.contains(event->pos()))
            under = item.id;
    emit menuWanted(under, event->globalPos());
}

void Toolbar::mousePressEvent(QMouseEvent *event) {
    m_pressed = event->button() == Qt::LeftButton;
    m_pressedAt = event->position().toPoint();
}

void Toolbar::mouseMoveEvent(QMouseEvent *event) {
    const int distance = (event->position().toPoint() - m_pressedAt).manhattanLength();
    if (!m_pressed || distance < QGuiApplication::styleHints()->startDragDistance())
        return;
    m_pressed = false;
    if (QWindow *handle = window()->windowHandle())
        handle->startSystemMove();
}

void Toolbar::mouseReleaseEvent(QMouseEvent *event) {
    if (m_pressed && m_titleRect.contains(event->position().toPoint()))
        emit titleClicked(mapToGlobal(m_titleRect.bottomLeft()));
    m_pressed = false;
}

void Toolbar::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && !m_titleRect.contains(event->position().toPoint()))
        window()->isMaximized() ? window()->showNormal() : window()->showMaximized();
}
