#include "menu.h"

#include "theme.h"

#include <QKeyEvent>
#include <QPainter>
#include <QProxyStyle>
#include <QStyleOptionMenuItem>

using namespace Qt::StringLiterals;

namespace {

constexpr auto iconProperty = "nc-icon";
constexpr auto dangerProperty = "nc-danger";
constexpr auto topProperty = "nc-top";

constexpr int itemHeight = 34;
constexpr int separatorHeight = 11;
constexpr int topHeight = 40;

/// Gives a menu the sizes of the design. Menu::paintEvent does the drawing.
class MenuStyle : public QProxyStyle {
public:
    MenuStyle() : QProxyStyle(u"fusion"_s) {}

    int pixelMetric(PixelMetric metric, const QStyleOption *option,
                    const QWidget *widget) const override {
        switch (metric) {
        case PM_MenuPanelWidth:
        case PM_MenuHMargin:
        case PM_MenuDesktopFrameWidth:
        case PM_SubMenuOverlap:
            return 0;
        case PM_MenuVMargin:
            return px(6);
        default:
            return QProxyStyle::pixelMetric(metric, option, widget);
        }
    }

    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *data) const override {
        if (hint == SH_Menu_SubMenuPopupDelay)
            return 90;
        // Without this the first entry is chosen by letting go of the button that opened the menu.
        if (hint == SH_Menu_Mask)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, data);
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                           const QWidget *widget) const override {
        const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
        if (type != CT_MenuItem || !item)
            return QProxyStyle::sizeFromContents(type, option, size, widget);
        if (item->menuItemType == QStyleOptionMenuItem::Separator)
            return {px(120), px(separatorHeight)};
        const qsizetype tab = item->text.indexOf(u'\t');
        const QString title = tab < 0 ? item->text : item->text.first(tab);
        const QString keys = tab < 0 ? QString() : item->text.sliced(tab + 1);
        const int width = QFontMetrics(uiFont(14)).horizontalAdvance(title) +
                          QFontMetrics(uiFont(12)).horizontalAdvance(keys);
        return {width + px(keys.isEmpty() ? 78 : 104), px(itemHeight)};
    }
};

QStyle *menuStyle() {
    static MenuStyle style;
    return &style;
}

} // namespace

Menu::Menu(QWidget *parent, const QString &header, const QString &note)
    : QMenu(parent), m_header(header), m_note(note) {
    setStyle(menuStyle());
    setWindowFlag(Qt::FramelessWindowHint);
    setWindowFlag(Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    if (!header.isEmpty()) {
        // Its text makes the menu wide enough; an entry that is off cannot be chosen.
        const QFontMetrics metrics(uiFont(14, Weight::Bold));
        m_header = metrics.elidedText(header, Qt::ElideMiddle, px(300));
        m_top = addAction(m_header + (note.isEmpty() ? QString() : u'\t' + note));
        m_top->setProperty(topProperty, true);
        m_top->setEnabled(false);
    }
}

QAction *Menu::addCommand(const Command *command, bool always) {
    if (!command || (!always && !command->isPossible()))
        return nullptr;
    QAction *action = addEntry(command->title, command->icon, command->run, command->keyText());
    action->setEnabled(command->isPossible());
    if (command->on) {
        action->setCheckable(true);
        action->setChecked(command->isOn());
    }
    return action;
}

QAction *Menu::addEntry(const QString &title, Icon icon, std::function<void()> run,
                        const QString &keys) {
    QString text = title;
    text.replace(u'&', "&&"_L1);
    QAction *action = addAction(keys.isEmpty() ? text : text + u'\t' + keys);
    setIcon(action, icon);
    // After the menu is gone and the keys belong to the window again. The menu deletes itself
    // before that, so it belongs to whoever opened it.
    QObject *owner = this;
    while (qobject_cast<Menu *>(owner) && owner->parent())
        owner = owner->parent();
    connect(action, &QAction::triggered, owner, std::move(run), Qt::QueuedConnection);
    return action;
}

Menu *Menu::addSubmenu(const QString &title, Icon icon) {
    auto *submenu = new Menu(this);
    submenu->setTitle(title);
    setIcon(addMenu(submenu), icon);
    return submenu;
}

void Menu::addCommands(const QString &title, Icon icon, const QList<const Command *> &commands) {
    QList<const Command *> possible = commands;
    possible.removeIf([](const Command *command) { return !command->isPossible(); });
    Menu *menu = possible.size() > 1 ? addSubmenu(title, icon) : this;
    for (const Command *command : std::as_const(possible))
        menu->addCommand(command);
}

void Menu::setDanger(QAction *action) {
    if (action)
        action->setProperty(dangerProperty, true);
}

void Menu::setIcon(QAction *action, Icon icon) {
    action->setProperty(iconProperty, static_cast<int>(icon));
}

void Menu::openAt(const QPoint &globalPosition) {
    setAttribute(Qt::WA_DeleteOnClose);
    popup(globalPosition);
}

void Menu::openBelow(const QWidget *button) {
    openAt(button->mapToGlobal(QPoint(0, button->height() + px(4))));
}

void Menu::showEvent(QShowEvent *event) {
    applySearch({});
    QMenu::showEvent(event);
}

void Menu::applySearch(const QString &text) {
    m_search = text;
    for (QAction *action : std::as_const(m_hiddenBySearch))
        action->setVisible(true);
    m_hiddenBySearch.clear();
    qDeleteAll(m_broughtBySearch);
    m_broughtBySearch.clear();
    if (text.isEmpty()) {
        update();
        return;
    }
    QAction *first = nullptr;
    for (QAction *action : actions()) {
        if (action->property(topProperty).toBool())
            continue;
        const QString title = action->text().section(u'\t', 0, 0);
        const bool fits = !action->isSeparator() && title.contains(text, Qt::CaseInsensitive);
        if (!fits && action->isVisible()) {
            action->setVisible(false);
            m_hiddenBySearch.append(action);
        } else if (fits && !first && action->isEnabled()) {
            first = action;
        }
    }
    for (QAction *action : actions()) {
        if (!action->menu())
            continue;
        for (QAction *inside : action->menu()->actions()) {
            if (inside->isSeparator() || inside->property(topProperty).toBool() ||
                !inside->text().section(u'\t', 0, 0).contains(text, Qt::CaseInsensitive))
                continue;
            auto *brought = new QAction(inside->text(), this);
            brought->setProperty(iconProperty, inside->property(iconProperty));
            brought->setProperty(dangerProperty, inside->property(dangerProperty));
            brought->setEnabled(inside->isEnabled());
            brought->setCheckable(inside->isCheckable());
            brought->setChecked(inside->isChecked());
            connect(brought, &QAction::triggered, inside, &QAction::trigger);
            addAction(brought);
            m_broughtBySearch.append(brought);
            if (!first && brought->isEnabled())
                first = brought;
        }
    }
    setActiveAction(first);
    update();
}

void Menu::keyPressEvent(QKeyEvent *event) {
    const QString text = event->text();
    const bool plain =
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (event->key() == Qt::Key_Backspace) {
        applySearch(m_search.chopped(1));
        return;
    }
    if (event->key() == Qt::Key_Escape && !m_search.isEmpty()) {
        applySearch({});
        return;
    }
    if (plain && !text.isEmpty() && text.front().isPrint() &&
        (text != u" " || !m_search.isEmpty())) {
        const QString wanted = m_search + text;
        applySearch(wanted);
        // A letter that finds nothing is not taken.
        if (!activeAction())
            applySearch(wanted.chopped(1));
        return;
    }
    QMenu::keyPressEvent(event);
}

void Menu::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(colors.tint(0.16), 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(12), px(12));

    for (QAction *action : actions()) {
        if (!action->isVisible())
            continue;
        const QRect where = actionGeometry(action);
        if (action->isSeparator()) {
            painter.fillRect(
                QRect(where.left() + px(12), where.center().y(), where.width() - px(24), 1),
                colors.tint(0.10));
            continue;
        }
        const QString all = action->text();
        const qsizetype tab = all.indexOf(u'\t');
        QString title = tab < 0 ? all : all.first(tab);
        title.replace("&&"_L1, "&"_L1);
        const QString keys = tab < 0 ? QString() : all.sliced(tab + 1);

        if (action->property(topProperty).toBool()) {
            const QRect text = where.adjusted(px(16), 0, -px(16), 0);
            painter.setFont(uiFont(13));
            painter.setPen(m_search.isEmpty() ? colors.second : colors.accent);
            painter.drawText(text, Qt::AlignVCenter | Qt::AlignRight,
                             m_search.isEmpty() ? keys : m_search);
            painter.setFont(uiFont(14, Weight::Bold));
            painter.setPen(colors.text);
            painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft, title);
            continue;
        }

        const bool chosen = action == activeAction() && action->isEnabled();
        const bool danger = action->property(dangerProperty).toBool();
        painter.setOpacity(action->isEnabled() ? 1 : 0.4);
        if (chosen) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(danger ? colors.danger : colors.accent);
            painter.drawRoundedRect(where.adjusted(px(6), 1, -px(6), -1), px(8), px(8));
        }
        const QColor text = chosen   ? (danger ? QColor(Qt::white) : colors.onAccent)
                            : danger ? colors.danger
                                     : colors.text;
        const Icon icon = action->isChecked()
                              ? Icon::Check
                              : static_cast<Icon>(action->property(iconProperty).toInt());
        drawIcon(painter, QRect(where.left() + px(12), where.top(), px(24), where.height()), icon,
                 pxf(16), chosen || danger ? text : colors.icon);
        painter.setFont(uiFont(14));
        painter.setPen(text);
        const QRect inside = where.adjusted(px(44), 0, -px(16), 0);
        painter.drawText(inside, Qt::AlignVCenter | Qt::AlignLeft, title);
        if (action->menu()) {
            drawIcon(painter, QRect(where.right() - px(28), where.top(), px(16), where.height()),
                     Icon::ChevronRight, pxf(14), chosen ? text : colors.icon);
        } else {
            painter.setFont(uiFont(12));
            painter.setPen(chosen ? withAlpha(text, 0.85) : colors.second);
            painter.drawText(inside, Qt::AlignVCenter | Qt::AlignRight, keys);
        }
        painter.setOpacity(1);
    }
}
