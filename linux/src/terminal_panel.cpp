#include "terminal_panel.h"

#include "dialog.h"
#include "format.h"
#include "menu.h"
#include "tab_strip.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>

using namespace Qt::StringLiterals;

namespace {
constexpr int barHeight = 38;
constexpr int textWidth = 220;
/// A shell that ends sooner than this was never there for the person.
constexpr int soon = 2'000;
} // namespace

TerminalPanel::TerminalPanel(const Store &store, const Commands &commands, QWidget *parent)
    : QWidget(parent), m_store(store), m_commands(commands), m_strip(new TabStrip(this)),
      m_text(new TextField({}, this)),
      m_found(new Label({}, 12, Weight::Medium, Ink::Danger, this)),
      m_up(new IconButton(Icon::ArrowUp, tr("Previous  Enter"), this)),
      m_down(new IconButton(Icon::ArrowDown, tr("Next  Shift+Enter"), this)),
      m_find(new IconButton(Icon::Search, tr("Search in the Terminal  Ctrl+Shift+F"), this)),
      m_large(new IconButton(commands.find(u"terminal.large"_s), this)),
      m_hide(new IconButton(Icon::ChevronDown, tr("Hide the Terminal"), this)),
      m_message(new Label({}, 13, Weight::Normal, Ink::Second, this)) {
    m_text->setIcon(Icon::Search);
    m_text->setPlaceholderText(tr("Search in the terminal"));
    m_text->installEventFilter(this);
    m_message->setWordWrap(true);
    connect(m_text, &QLineEdit::textChanged, this, [this] { search(true); });
    connect(m_up, &IconButton::clicked, this, [this] { search(true); });
    connect(m_down, &IconButton::clicked, this, [this] { search(false); });
    connect(m_find, &IconButton::clicked, this,
            [this] { m_searching ? endSearch() : startSearch(); });
    connect(m_hide, &IconButton::clicked, this, &TerminalPanel::hideWanted);

    connect(m_strip, &TabStrip::chosen, this, [this](int index) {
        showTab(index);
        takeKeys();
    });
    connect(m_strip, &TabStrip::closeWanted, this, &TerminalPanel::closeTab);
    connect(m_strip, &TabStrip::newWanted, this, &TerminalPanel::newTabWanted);
    connect(m_strip, &TabStrip::menuWanted, this, &TerminalPanel::showTabMenu);
    connect(m_strip, &TabStrip::moved, this, [this](int from, int to) {
        const TerminalView *view = current();
        m_tabs.move(from, to);
        for (int i = 0; i < tabCount(); ++i)
            if (m_tabs.at(i).view == view)
                m_current = i;
        updateTabs();
    });

    m_look.setSingleShot(true);
    m_look.setInterval(150);
    connect(&m_look, &QTimer::timeout, this, &TerminalPanel::look);
    connect(&Theme::the(), &Theme::changed, this, &TerminalPanel::place);
    m_text->hide();
    place();
}

TerminalChoice TerminalPanel::choice() const {
    const Settings &settings = m_store.settings;
    return {settings.terminalShell, settings.terminalFont, settings.terminalFontSize,
            settings.terminalHistory};
}

void TerminalPanel::applySettings() {
    for (const Tab &tab : std::as_const(m_tabs))
        tab.view->setChoice(choice());
}

// ---- Tabs ----

void TerminalPanel::openTab(const QByteArray &folder) {
    endSearch();
    auto *view = new TerminalView(folder, choice(), this);
    view->setCommandKeys([this](const QKeySequence &keys) {
        const Command *owner = m_commands.ownerOf(keys);
        return owner && (owner->id.startsWith("terminal."_L1) || owner->id == "view.fullScreen"_L1);
    });
    connect(view, &TerminalView::changed, this, [this] {
        if (!m_look.isActive())
            m_look.start();
    });
    connect(view, &TerminalView::keysTaken, this, [this](bool taken) {
        m_strip->setOn(taken);
        emit keysTaken(taken);
    });
    connect(view, &TerminalView::menuWanted, this, &TerminalPanel::showMenu);
    connect(view, &TerminalView::linkWanted, this, &TerminalPanel::linkWanted);
    connect(view, &TerminalView::findWanted, this, &TerminalPanel::startSearch);
    connect(view, &TerminalView::newTabWanted, this, &TerminalPanel::newTabWanted);
    connect(view, &TerminalView::closeWanted, this, [this] { closeTab(m_current); });
    connect(view, &TerminalView::tabWanted, this, [this](int step) {
        showTab((m_current + step + tabCount()) % tabCount());
        takeKeys();
    });
    Tab tab{view, readable(nameOf(folder)), {}, {}};
    tab.age.start();
    if (!view->problem().isEmpty())
        tab.message = tr("The terminal could not be started: %1").arg(view->problem());
    m_tabs.append(tab);
    showTab(tabCount() - 1);
}

void TerminalPanel::showTab(int index) {
    if (index < 0 || index >= tabCount())
        return;
    if (index != m_current)
        endSearch();
    m_current = index;
    for (int i = 0; i < tabCount(); ++i)
        m_tabs.at(i).view->setVisible(i == index);
    updateTabs();
    place();
}

void TerminalPanel::closeTab(int index) {
    if (index < 0 || index >= tabCount())
        return;
    const TerminalView::State state = m_tabs.at(index).view->state();
    if (!state.busy) {
        removeTab(index);
        return;
    }
    const QPointer<TerminalView> view = m_tabs.at(index).view;
    askToConfirm(window(), tr("“%1” is still running").arg(state.program),
                 tr("Closing the terminal ends it."), {}, tr("Close Terminal"),
                 Button::Kind::Danger, [this, view] {
                     for (int i = 0; i < tabCount(); ++i)
                         if (m_tabs.at(i).view == view)
                             return removeTab(i);
                 });
}

void TerminalPanel::removeTab(int index) {
    TerminalView *view = m_tabs.at(index).view;
    const bool hadKeys = hasKeys();
    if (index == m_current)
        endSearch();
    m_tabs.removeAt(index);
    if (index < m_current || m_current == tabCount())
        m_current = qMax(0, m_current - 1);
    if (m_tabs.isEmpty()) {
        emit emptied();
    } else {
        showTab(m_current);
        if (hadKeys)
            takeKeys();
    }
    view->hide();
    view->deleteLater();
}

/// What runs and where, for the titles, and whether a shell has ended.
void TerminalPanel::look() {
    for (int index = tabCount() - 1; index >= 0; --index) {
        Tab &tab = m_tabs[index];
        const TerminalView::State state = tab.view->state();
        if (!state.ended) {
            tab.title = state.busy                     ? state.program
                        : state.folder == homeFolder() ? tr("Home")
                        : state.folder.size() == 1     ? u"/"_s
                        : state.folder.isEmpty()       ? tr("Terminal")
                                                       : readable(nameOf(state.folder));
        } else if (state.exitCode != 0 && !tab.age.hasExpired(soon)) {
            tab.message =
                tr("The shell ended right after its start, with the number %1. Another one can be "
                   "chosen in Settings, on the page Terminal.")
                    .arg(state.exitCode);
        } else if (tab.message.isEmpty()) {
            removeTab(index);
        }
    }
    updateTabs();
}

QStringList TerminalPanel::titles() const {
    QStringList titles;
    for (const Tab &tab : m_tabs)
        titles << tab.title;
    return titles;
}

void TerminalPanel::updateTabs() {
    m_strip->setTabs(titles(), m_current);
    updateMessage();
}

void TerminalPanel::updateMessage() {
    const QString text = m_tabs.isEmpty() ? QString() : m_tabs.at(m_current).message;
    if (text == m_message->text() && text.isEmpty() == m_message->isHidden())
        return;
    m_message->setText(text);
    m_message->setVisible(!text.isEmpty());
    place();
}

void TerminalPanel::leaveDisk(const QByteArray &mounted, const QByteArray &to) {
    for (const Tab &tab : std::as_const(m_tabs)) {
        const QByteArray folder = tab.view->state().folder;
        if (folder == mounted || folder.startsWith(mounted + '/'))
            tab.view->goTo(to);
    }
}

QStringList TerminalPanel::running() const {
    QStringList running;
    for (const Tab &tab : m_tabs)
        if (const TerminalView::State state = tab.view->state(); state.busy)
            running << state.program;
    return running;
}

void TerminalPanel::takeKeys() {
    if (m_searching)
        m_text->setFocus();
    else if (current())
        current()->setFocus();
}

bool TerminalPanel::hasKeys() const {
    const QWidget *keys = window()->focusWidget();
    return keys && isAncestorOf(keys);
}

// ---- Searching ----

void TerminalPanel::startSearch() {
    if (!current())
        return;
    m_searching = true;
    m_find->setOn(true);
    place();
    m_text->setFocus();
    m_text->selectAll();
}

void TerminalPanel::endSearch() {
    if (!m_searching)
        return;
    const bool hadKeys = m_text->hasFocus();
    m_searching = false;
    m_find->setOn(false);
    if (current()) {
        current()->find({}, true);
        if (hadKeys)
            current()->setFocus();
    }
    place();
}

void TerminalPanel::search(bool upwards) {
    if (!m_searching || !current())
        return;
    const bool found = current()->find(m_text->text(), upwards);
    m_found->setText(found || m_text->text().isEmpty() ? QString() : tr("Not found"));
    place();
}

bool TerminalPanel::eventFilter(QObject *watched, QEvent *event) {
    const bool override = event->type() == QEvent::ShortcutOverride;
    if (watched != m_text || (!override && event->type() != QEvent::KeyPress))
        return QWidget::eventFilter(watched, event);
    const auto *key = static_cast<QKeyEvent *>(event);
    const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
    const bool up = key->key() == Qt::Key_Up;
    const bool down = key->key() == Qt::Key_Down;
    const bool ends = key->key() == Qt::Key_Escape;
    if ((!enter && !up && !down && !ends) || key->modifiers() & Qt::ControlModifier)
        return false;
    if (override) {
        event->accept();
        return true;
    }
    if (ends)
        endSearch();
    else
        search(up || (enter && !(key->modifiers() & Qt::ShiftModifier)));
    return true;
}

// ---- Menus ----

void TerminalPanel::showMenu(const QPoint &at, const TerminalView::Link &link) {
    TerminalView *view = current();
    if (!view)
        return;
    auto *menu = new Menu(this, m_tabs.at(m_current).title);
    if (link.isThere()) {
        const auto open = [this, link] { emit linkWanted(link); };
        if (link.isFile) {
            menu->addEntry(tr("Show “%1” in the Pane").arg(readable(nameOf(link.target))),
                           Icon::FolderOpen, open, tr("Ctrl+Click"));
            menu->addEntry(tr("Open in Default Application"), Icon::Go,
                           [this, link] { emit fileWanted(link.target); });
        } else {
            menu->addEntry(tr("Open Link"), Icon::Link, open, tr("Ctrl+Click"));
        }
        menu->addEntry(link.isFile ? tr("Copy Path") : tr("Copy Link"), Icon::Copy, [link] {
            QGuiApplication::clipboard()->setText(link.isFile ? readable(link.target)
                                                              : QString::fromUtf8(link.target));
        });
        menu->addSeparator();
    }
    if (view->hasSelection())
        menu->addEntry(tr("Copy"), Icon::Copy, [view] { view->copy(); }, u"Ctrl+Shift+C"_s);
    menu->addEntry(tr("Paste"), Icon::Paste, [view] { view->paste(); }, u"Ctrl+Shift+V"_s);
    menu->addEntry(tr("Select All"), Icon::Check, [view] { view->selectAll(); }, u"Ctrl+Shift+A"_s);
    menu->addEntry(tr("Search…"), Icon::Search, [this] { startSearch(); }, u"Ctrl+Shift+F"_s);
    menu->addSeparator();
    for (const char *id : {"terminal.showFolder", "terminal.goHere"})
        menu->addCommand(m_commands.find(QLatin1StringView(id)));
    menu->addSeparator();
    menu->addEntry(tr("New Tab"), Icon::Plus, [this] { emit newTabWanted(); }, u"Ctrl+Shift+T"_s);
    menu->addEntry(tr("Close Tab"), Icon::X, [this] { closeTab(m_current); }, u"Ctrl+Shift+W"_s);
    menu->openAt(at);
}

void TerminalPanel::showTabMenu(int index, const QPoint &at) {
    auto *menu = new Menu(this, m_tabs.at(index).title);
    menu->addEntry(tr("New Tab"), Icon::Plus, [this] { emit newTabWanted(); }, u"Ctrl+Shift+T"_s);
    menu->addEntry(tr("Close Tab"), Icon::X, [this, index] { closeTab(index); }, u"Ctrl+Shift+W"_s);
    if (tabCount() > 1)
        menu->addEntry(tr("Close Other Tabs"), Icon::X, [this, index] {
            const TerminalView *kept = m_tabs.at(index).view;
            for (int i = tabCount() - 1; i >= 0; --i)
                if (m_tabs.at(i).view != kept)
                    closeTab(i);
        });
    menu->openAt(at);
}

// ---- Places ----

void TerminalPanel::setLarge(bool large) {
    m_large->setOn(large);
}

void TerminalPanel::resizeEvent(QResizeEvent *) {
    place();
}

void TerminalPanel::place() {
    const int bar = px(barHeight);
    const int gap = px(3);
    int right = width() - px(8);
    const auto put = [&](IconButton *button, bool shown = true) {
        button->setVisible(shown);
        if (!shown)
            return;
        const QSize size = button->sizeHint();
        right -= size.width();
        button->setGeometry(right, (bar - size.height()) / 2, size.width(), size.height());
        right -= gap;
    };
    put(m_hide);
    put(m_large);
    put(m_find);
    put(m_down, m_searching);
    put(m_up, m_searching);
    m_text->setVisible(m_searching);
    m_found->setVisible(m_searching && !m_found->text().isEmpty());
    if (m_searching) {
        const int wide = qMin(px(textWidth), qMax(px(80), right - px(120)));
        right -= wide;
        m_text->setGeometry(right, (bar - m_text->height()) / 2, wide, m_text->height());
        right -= px(8);
        if (!m_found->isHidden()) {
            const int note = m_found->sizeHint().width();
            right -= note;
            m_found->setGeometry(right, 0, note, bar);
            right -= px(8);
        }
    }
    m_strip->setGeometry(px(8), 0, qMax(0, right - px(8)), bar);
    int top = bar + px(2);
    if (!m_message->isHidden()) {
        const int wide = width() - px(24);
        const int tall = m_message->heightForWidth(wide) + px(8);
        m_message->setGeometry(px(12), top, wide, tall);
        top += tall;
    }
    if (current())
        current()->setGeometry(px(2), top, width() - px(4), qMax(0, height() - top));
}
