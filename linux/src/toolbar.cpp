#include "toolbar.h"

#include "menu.h"
#include "theme.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleHints>
#include <QWindow>

using namespace Qt::StringLiterals;

namespace {
constexpr int barHeight = 52;
constexpr int filterWidth = 210;
constexpr int titleLeast = 90;
constexpr int titleMost = 260;
} // namespace

Toolbar::Toolbar(Commands &commands, QWidget *parent)
    : QWidget(parent), m_commands(commands),
      m_more(new IconButton(Icon::ChevronDown, tr("More"), this)),
      m_close(new IconButton(Icon::X, tr("Close Window"), this)), m_filter(new TextField({}, this)),
      m_filterCount(new Label({}, 12, Weight::Normal, Ink::Second, this)) {
    const auto button = [&](const char *id, int rank) {
        if (const Command *command = commands.find(QLatin1StringView(id)))
            m_items.append({new IconButton(command, this), command, rank, 0});
    };
    const auto line = [&] { m_items.append(Item()); };

    button("view.places", 90);
    button("go.placesMenu", 88);
    line();
    button("go.back", 80);
    button("go.forward", 60);
    m_items.append({this, nullptr, 100, 0}); // the title
    button("view.list", 28);
    button("view.grid", 29);
    button("view.columns", 27);
    button("view.preview", 26);
    line();
    button("view.hidden", 20);
    button("go.refresh", 10);
    line();
    button("edit.undo", 40);
    button("edit.redo", 15);
    button("file.newFolder", 50);
    button("file.trash", 30);
    m_items.append({m_filter, nullptr, 95, 0});
    line();
    button("view.onePane", 25);
    button("view.layouts", 70);
    button("view.inspector", 42);
    button("view.shelf", 43);
    button("terminal.toggle", 44);
    button("view.jobs", 85);
    button("app.palette", 35);
    button("app.menu", 98);
    button("app.settings", 45);

    m_filter->setPlaceholderText(tr("Filter by name"));
    m_filter->setIcon(Icon::Search);
    m_filter->setClearButtonEnabled(false);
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

IconButton *Toolbar::buttonFor(const QString &command) const {
    for (const Item &item : m_items)
        if (item.command && item.command->id == command)
            return static_cast<IconButton *>(item.widget);
    return nullptr;
}

void Toolbar::updateStates() {
    for (const Item &item : std::as_const(m_items))
        if (item.command)
            static_cast<IconButton *>(item.widget)->updateState();
    if (m_placesMenuShown != placesMenuUseful())
        place();
}

bool Toolbar::placesMenuUseful() const {
    const Command *command = m_commands.find(u"go.placesMenu"_s);
    return command && command->isPossible();
}

int Toolbar::widthOf(const Item &item) const {
    if (!item.widget)
        return px(17);
    if (item.widget == this) {
        const int text = QFontMetrics(uiFont(16, Weight::Bold)).horizontalAdvance(m_title) + px(28);
        return qBound(px(titleLeast), text, px(titleMost));
    }
    return item.widget == m_filter ? px(filterWidth) : item.widget->sizeHint().width();
}

void Toolbar::place() {
    const int gap = px(3);
    const int right = width() - m_close->sizeHint().width() - px(12);
    int needed = px(6);
    QList<bool> shown;
    for (Item &item : m_items) {
        item.width = widthOf(item);
        // This one stands for the panel of the places, so it is there only without the panel.
        const bool useful =
            !item.command || item.command->id != "go.placesMenu"_L1 || item.command->isPossible();
        needed += useful ? item.width + gap : 0;
        shown.append(useful);
    }
    m_placesMenuShown = placesMenuUseful();
    while (needed > right - px(38)) {
        qsizetype least = -1;
        for (qsizetype i = 0; i < m_items.size(); ++i)
            if (shown.at(i) && m_items.at(i).command &&
                (least < 0 || m_items.at(i).rank < m_items.at(least).rank))
                least = i;
        if (least < 0)
            break;
        shown[least] = false;
        needed -= m_items.at(least).width + gap;
    }

    m_left.clear();
    m_lines.clear();
    int at = px(6);
    bool lastWasLine = true;
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        const Item &item = m_items.at(i);
        if (!shown.at(i)) {
            item.widget->hide();
            if (item.command->id != "go.placesMenu"_L1 || item.command->isPossible())
                m_left.append(item.command);
            continue;
        }
        if (!item.widget) {
            // No two lines side by side when everything between them is in the menu.
            if (!lastWasLine) {
                m_lines.append(at + item.width / 2);
                at += item.width + gap;
            }
            lastWasLine = true;
            continue;
        }
        lastWasLine = false;
        if (item.widget == this) {
            m_titleRect = QRect(at, 0, item.width, height());
        } else {
            const QSize size =
                item.widget == m_filter ? QSize(item.width, px(36)) : item.widget->sizeHint();
            item.widget->setGeometry(at, (height() - size.height()) / 2, size.width(),
                                     size.height());
            item.widget->show();
        }
        at += item.width + gap;
    }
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
    m_filterCount->raise();
    update();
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
    for (const int line : std::as_const(m_lines))
        painter.fillRect(QRect(line, height() / 2 - px(10), 1, px(20)), colors.tint(0.14));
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
