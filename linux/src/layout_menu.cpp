#include "layout_menu.h"

#include "menu.h"
#include "store.h"
#include "theme.h"

#include <QContextMenuEvent>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {

constexpr int cardWidth = 432;
constexpr int margin = 14;
constexpr int tileWidth = 52;
constexpr int tileHeight = 38;
constexpr int lineHeight = 36;
constexpr int captionHeight = 26;

} // namespace

void drawArrangement(QPainter &painter, const QRect &where, const Arrangement &arrangement,
                     const QColor &ink) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(ink);
    for (const QRect &pane : arrangement.places(where, qMax(2, px(2)), 1))
        painter.drawRoundedRect(pane, pxf(2.5), pxf(2.5));
}

LayoutMenu::LayoutMenu(QWidget *window, const Arrangement &now, const QList<Workspace> &workspaces,
                       bool canGoBack)
    : QWidget(window), m_window(window), m_now(now), m_workspaces(workspaces),
      m_canGoBack(canGoBack) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    window->installEventFilter(this);
}

void LayoutMenu::build() {
    m_items.clear();
    m_captions.clear();
    const int width = qMin(px(cardWidth), m_window->width() - px(24));
    const int left = qBound(px(12), m_corner.x() - width / 2, m_window->width() - width - px(12));
    const int inside = left + px(margin);
    const int room = width - 2 * px(margin);
    int top = m_corner.y() + px(margin);

    const auto caption = [&](const QString &text) {
        m_captions.append({QRect(inside, top, room, px(captionHeight)), text});
        top += px(captionHeight);
    };
    const auto line = [&](const QString &text, Icon icon, std::function<void()> run,
                          int workspace = -1) {
        m_items.append(
            {QRect(inside, top, room, px(lineHeight)), text, icon, {}, workspace, std::move(run)});
        top += px(lineHeight);
    };

    // One line for every number of panes, so that nobody has to count in the pictures.
    for (int count = 1; count <= Arrangement::most; ++count) {
        caption(count == 1 ? tr("One pane") : tr("%1 panes").arg(count));
        int at = inside;
        for (const Arrangement &one : Arrangement::ready(count)) {
            m_items.append({QRect(at, top, px(tileWidth), px(tileHeight)),
                            {},
                            Icon::None,
                            one,
                            -1,
                            [this, one] { emit chosen(one); }});
            at += px(tileWidth + 6);
        }
        top += px(tileHeight + 8);
    }

    caption(tr("The panes as they are now"));
    const auto half = [&](const QString &text, Icon icon, bool second, std::function<void()> run) {
        const int wide = (room - px(6)) / 2;
        m_items.append({QRect(second ? inside + wide + px(6) : inside, top, wide, px(lineHeight)),
                        text,
                        icon,
                        {},
                        -1,
                        std::move(run)});
        if (second)
            top += px(lineHeight);
    };
    half(tr("Add a Pane"), Icon::Plus, false, [this] { emit addWanted(); });
    half(tr("Remove the Pane"), Icon::Minus, true, [this] { emit removeWanted(); });
    half(tr("Turn"), Icon::Refresh, false, [this] { emit turnWanted(); });
    half(tr("Equal Sizes"), Icon::TwoPanes, true, [this] { emit evenWanted(); });
    if (m_canGoBack)
        line(tr("Back to the View Before"), Icon::Undo, [this] { emit backWanted(); });
    top += px(8);

    caption(tr("Workspaces"));
    for (qsizetype i = 0; i < m_workspaces.size(); ++i) {
        const int index = static_cast<int>(i);
        line(
            m_workspaces.at(i).name, Icon::Folder, [this, index] { emit workspaceWanted(index); },
            index);
    }
    line(tr("Save This View…"), Icon::Plus, [this] { emit saveWanted(); });

    m_card = QRect(left, m_corner.y(), width, top + px(margin - 4) - m_corner.y());
    update();
}

void LayoutMenu::openBelow(const QWidget *button) {
    m_before = m_window->focusWidget();
    const QPoint below(button->width() / 2, button->height() + px(8));
    m_corner = button->isVisible() ? button->mapTo(m_window, below)
                                   : QPoint(m_window->width() / 2, px(56));
    setGeometry(m_window->rect());
    build();
    for (qsizetype i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).picture && m_items.at(i).picture->looksLike(m_now))
            m_current = static_cast<int>(i);
    show();
    raise();
    setFocus();
}

void LayoutMenu::done() {
    if (m_before)
        m_before->setFocus();
    hide();
    deleteLater();
}

bool LayoutMenu::event(QEvent *event) {
    // The keys of the commands do nothing while this is open.
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

bool LayoutMenu::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        build();
    }
    return QWidget::eventFilter(watched, event);
}

// ---- Choosing ----

int LayoutMenu::itemAt(const QPoint &position) const {
    for (qsizetype i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).where.contains(position))
            return static_cast<int>(i);
    return -1;
}

void LayoutMenu::choose(int index) {
    if (index < 0 || index >= m_items.size())
        return;
    const auto run = m_items.at(index).run;
    done();
    run();
}

/// To the nearest one in this direction.
void LayoutMenu::go(int dx, int dy) {
    if (m_current < 0) {
        m_current = 0;
        update();
        return;
    }
    const QPoint from = m_items.at(m_current).where.center();
    int best = -1;
    int bestDistance = INT_MAX;
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        const QRect &where = m_items.at(i).where;
        const QPoint to = where.center();
        const int ahead = dx != 0 ? (to.x() - from.x()) * dx : (to.y() - from.y()) * dy;
        // From a picture down to a line that is wide, the middle of the line says nothing.
        const int aside = dx != 0 ? qAbs(to.y() - from.y())
                          : where.left() <= from.x() && from.x() <= where.right()
                              ? 0
                              : qMin(qAbs(where.left() - from.x()), qAbs(where.right() - from.x()));
        if (ahead < px(8) || (dx != 0 && aside > px(8)))
            continue;
        const int distance = dx != 0 ? ahead : ahead * 8 + aside;
        if (distance < bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(i);
        }
    }
    if (best >= 0)
        m_current = best;
    update();
}

void LayoutMenu::keyPressEvent(QKeyEvent *event) {
    const Item *item = m_current >= 0 ? &m_items.at(m_current) : nullptr;
    switch (event->key()) {
    case Qt::Key_Escape:
        done();
        break;
    case Qt::Key_Left:
        go(-1, 0);
        break;
    case Qt::Key_Right:
        go(1, 0);
        break;
    case Qt::Key_Up:
    case Qt::Key_Backtab:
        go(0, -1);
        break;
    case Qt::Key_Down:
    case Qt::Key_Tab:
        go(0, 1);
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        choose(m_current);
        break;
    case Qt::Key_Delete:
    case Qt::Key_Menu:
        if (item && item->workspace >= 0)
            showWorkspaceMenu(m_current, mapToGlobal(item->where.center()));
        break;
    default:
        break;
    }
}

void LayoutMenu::mouseMoveEvent(QMouseEvent *event) {
    const int item = itemAt(event->position().toPoint());
    if (item >= 0 && item != m_current) {
        m_current = item;
        update();
    }
}

void LayoutMenu::mousePressEvent(QMouseEvent *event) {
    if (!m_card.contains(event->position().toPoint()))
        done();
}

void LayoutMenu::mouseReleaseEvent(QMouseEvent *event) {
    const QPoint at = event->position().toPoint();
    const int index = itemAt(at);
    if (event->button() != Qt::LeftButton || index < 0)
        return;
    const Item &item = m_items.at(index);
    if (item.workspace >= 0 && at.x() > item.where.right() - px(36))
        showWorkspaceMenu(index, mapToGlobal(QPoint(item.where.right(), item.where.bottom())));
    else
        choose(index);
}

void LayoutMenu::contextMenuEvent(QContextMenuEvent *event) {
    const int index = itemAt(event->pos());
    if (index >= 0 && m_items.at(index).workspace >= 0)
        showWorkspaceMenu(index, event->globalPos());
}

void LayoutMenu::showWorkspaceMenu(int index, const QPoint &at) {
    const int workspace = m_items.at(index).workspace;
    auto *menu = new Menu(this, m_items.at(index).text);
    const auto add = [&](const QString &title, Icon icon, void (LayoutMenu::*wanted)(int)) {
        return menu->addEntry(title, icon, [this, workspace, wanted] {
            done();
            emit(this->*wanted)(workspace);
        });
    };
    add(tr("Open"), Icon::FolderOpen, &LayoutMenu::workspaceWanted);
    add(tr("Update with This View"), Icon::Refresh, &LayoutMenu::updateWanted);
    add(tr("Rename…"), Icon::Rename, &LayoutMenu::renameWanted);
    menu->addSeparator();
    Menu::setDanger(add(tr("Delete"), Icon::Trash, &LayoutMenu::deleteWanted));
    menu->openAt(at);
}

// ---- Looks ----

void LayoutMenu::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(colors.tint(0.16), 1));
    painter.drawRoundedRect(QRectF(m_card).adjusted(0.5, 0.5, -0.5, -0.5), pxf(14), pxf(14));

    painter.setFont(uiFont(12, Weight::Medium));
    painter.setPen(colors.second);
    for (const auto &[where, text] : std::as_const(m_captions))
        painter.drawText(where.adjusted(px(4), 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text);

    for (qsizetype i = 0; i < m_items.size(); ++i) {
        const Item &item = m_items.at(i);
        const bool current = i == m_current;
        const QRectF where = QRectF(item.where).adjusted(1, 1, -1, -1);
        if (item.picture) {
            const bool now = item.picture->looksLike(m_now);
            painter.setBrush(current ? colors.accent : colors.tint(now ? 0.12 : 0.05));
            painter.setPen(now ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
            painter.drawRoundedRect(where, pxf(7), pxf(7));
            const int edge = px(7);
            drawArrangement(painter, item.where.adjusted(edge, edge, -edge, -edge), *item.picture,
                            current ? colors.onAccent : colors.tint(now ? 0.75 : 0.45));
            continue;
        }
        if (current) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.accent);
            painter.drawRoundedRect(where, pxf(8), pxf(8));
        }
        const QColor ink = current ? colors.onAccent : colors.text;
        const QRect icon(item.where.left() + px(6), item.where.top(), px(24), item.where.height());
        if (item.workspace >= 0) {
            const int high = px(15);
            drawArrangement(
                painter, QRect(icon.left() + px(1), icon.center().y() - high / 2, px(20), high),
                Arrangement::fromJson(
                    m_workspaces.at(item.workspace).view.value("arrangement"_L1).toObject()),
                current ? ink : colors.icon);
            drawIcon(
                painter,
                QRect(item.where.right() - px(32), item.where.top(), px(24), item.where.height()),
                Icon::Menu, pxf(14), current ? ink : colors.quiet);
        } else {
            drawIcon(painter, icon, item.icon, pxf(16), current ? ink : colors.icon);
        }
        painter.setFont(uiFont(14));
        painter.setPen(ink);
        const QRect text = item.where.adjusted(px(38), 0, item.workspace >= 0 ? -px(36) : 0, 0);
        painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(item.text, Qt::ElideRight, text.width()));
    }
}
