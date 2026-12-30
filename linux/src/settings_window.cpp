#include "settings_window.h"

#include "format.h"
#include "keys_list.h"
#include "menu.h"
#include "theme.h"
#include "toolbar.h"
#include "toolbar_editor.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <array>

using namespace Qt::StringLiterals;

namespace {

constexpr int pageHeight = 470;

/// The pages, at the left.
class PageTabs : public QWidget {
public:
    PageTabs(const QStringList &titles, const QList<Icon> &icons, std::function<void(int)> chosen)
        : m_titles(titles), m_icons(icons), m_chosen(std::move(chosen)) {
        setMouseTracking(true);
        setFixedWidth(px(180));
    }
    void setCurrent(int index) {
        m_current = index;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < m_titles.size(); ++i) {
            const QRect where(0, i * px(42), width(), px(38));
            const bool current = i == m_current;
            if (current || i == m_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(current ? colors.accent : colors.tint(0.08));
                painter.drawRoundedRect(where, px(9), px(9));
            }
            const QColor ink = current ? colors.onAccent : colors.text;
            drawIcon(painter, QRect(px(10), where.top(), px(24), where.height()), m_icons.at(i),
                     pxf(18), current ? ink : colors.icon);
            painter.setFont(uiFont(14, Weight::Medium));
            painter.setPen(ink);
            painter.drawText(where.adjusted(px(44), 0, 0, 0), Qt::AlignVCenter, m_titles.at(i));
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        m_hovered = static_cast<int>(event->position().y()) / px(42);
        update();
    }
    void leaveEvent(QEvent *) override {
        m_hovered = -1;
        update();
    }
    void mousePressEvent(QMouseEvent *event) override {
        const int index = static_cast<int>(event->position().y()) / px(42);
        if (index < m_titles.size())
            m_chosen(index);
    }

private:
    QStringList m_titles;
    QList<Icon> m_icons;
    std::function<void(int)> m_chosen;
    int m_current = 0;
    int m_hovered = -1;
};

/// Small pictures of all themes.
class ThemeTiles : public QWidget {
public:
    explicit ThemeTiles(std::function<void(const QString &)> chosen) : m_chosen(std::move(chosen)) {
        setFixedHeight(px(3 * 74));
        setMinimumWidth(px(540));
    }

protected:
    QRect tile(int index) const {
        const int width = (this->width() - 2 * px(10)) / 3;
        return {(index % 3) * (width + px(10)), index / 3 * px(74), width, px(64)};
    }
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QStringList names = Theme::names();
        for (int i = 0; i < names.size(); ++i) {
            const Colors theme = Theme::colorsOf(names.at(i), colors.dark, Theme::the().accent());
            const bool current = names.at(i) == Theme::the().name();
            const QRectF where = QRectF(tile(i)).adjusted(1, 1, -1, -1);
            painter.setBrush(theme.window);
            painter.setPen(QPen(current ? colors.accent : colors.tint(0.16), current ? 2 : 1));
            painter.drawRoundedRect(where, px(9), px(9));
            const QRectF pane = where.adjusted(px(6), px(6), -px(6), -px(6));
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme.pane);
            painter.drawRoundedRect(pane, px(6), px(6));
            painter.setBrush(theme.accent);
            painter.drawRoundedRect(
                QRectF(pane.left() + px(8), pane.bottom() - pxf(16), pane.width() - px(16), pxf(9)),
                pxf(4), pxf(4));
            painter.setFont(uiFont(13, Weight::Medium));
            painter.setPen(theme.text);
            painter.drawText(pane.adjusted(px(10), 0, 0, -pxf(16)), Qt::AlignVCenter, names.at(i));
        }
    }
    void mousePressEvent(QMouseEvent *event) override {
        const QStringList names = Theme::names();
        for (int i = 0; i < names.size(); ++i)
            if (tile(i).contains(event->position().toPoint()))
                m_chosen(names.at(i));
        update();
    }

private:
    std::function<void(const QString &)> m_chosen;
};

/// The accent of the theme and six others.
class AccentDots : public QWidget {
public:
    explicit AccentDots(std::function<void(const QColor &)> chosen) : m_chosen(std::move(chosen)) {
        setFixedSize(px(7 * 36), px(36));
    }

protected:
    static const std::array<QColor, 7> &all() {
        static const std::array<QColor, 7> colors{
            QColor(),         QColor(0x0A84FF), QColor(0x8E5CE6), QColor(0xE0458B),
            QColor(0xE5484D), QColor(0xE58A1F), QColor(0x2E9E5B)};
        return colors;
    }
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        for (size_t i = 0; i < all().size(); ++i) {
            const QColor color = all().at(i);
            const QRectF where(static_cast<double>(i) * px(36) + px(7), px(7), px(22), px(22));
            painter.setPen(Qt::NoPen);
            painter.setBrush(
                color.isValid() ? color : Theme::colorsOf(Theme::the().name(), colors.dark).accent);
            painter.drawEllipse(where);
            if (!color.isValid()) {
                painter.setFont(uiFont(12, Weight::Bold));
                painter.setPen(Qt::white);
                painter.drawText(where, Qt::AlignCenter, u"A"_s);
            }
            if (color == Theme::the().accent() ||
                (!color.isValid() && !Theme::the().accent().isValid())) {
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(colors.text, 2));
                painter.drawEllipse(where.adjusted(-4, -4, 4, 4));
            }
        }
    }
    void mousePressEvent(QMouseEvent *event) override {
        const auto index = static_cast<size_t>(event->position().x()) / static_cast<size_t>(px(36));
        if (index < all().size())
            m_chosen(all().at(index));
        update();
    }

private:
    std::function<void(const QColor &)> m_chosen;
};

Label *caption(const QString &text) {
    return new Label(text, 13, Weight::Bold, Ink::Second);
}

} // namespace

SettingsWindow::SettingsWindow(QWidget *window, Store &store, Commands &commands, Page page)
    : Dialog(window, tr("Settings"), 860), m_store(store), m_commands(commands),
      m_tabs(new PageTabs({tr("Appearance"), tr("Toolbar"), tr("Files"), tr("Confirmations"),
                           tr("Terminal"), tr("Shortcuts"), tr("About")},
                          {Icon::Eye, Icon::Layout, Icon::Folder, Icon::Alert, Icon::Terminal,
                           Icon::Command, Icon::Info},
                          [this](int index) { showPage(static_cast<Page>(index)); })),
      m_place(new QWidget) {
    auto *row = new QHBoxLayout;
    row->setSpacing(px(24));
    row->addWidget(m_tabs);
    row->addWidget(m_place, 1);
    body()->addLayout(row);
    auto *inside = new QVBoxLayout(m_place);
    inside->setContentsMargins(0, 0, 0, 0);
    m_place->setFixedHeight(qMin(px(pageHeight), window->height() - px(110)));
    showPage(page);
}

void SettingsWindow::save() {
    m_store.save();
    emit changed();
}

void SettingsWindow::showPage(Page page) {
    m_current = page;
    static_cast<PageTabs *>(m_tabs)->setCurrent(static_cast<int>(page));
    if (m_page) {
        m_page->hide();
        m_page->deleteLater();
    }
    switch (page) {
    case Page::Looks:
        m_page = looksPage();
        break;
    case Page::Toolbar:
        m_page = toolbarPage();
        break;
    case Page::Files:
        m_page = filesPage();
        break;
    case Page::Questions:
        m_page = questionsPage();
        break;
    case Page::Terminal:
        m_page = terminalPage();
        break;
    case Page::Keys:
        m_page = keysPage();
        break;
    case Page::About:
        m_page = aboutPage();
        break;
    }
    m_place->layout()->addWidget(m_page);
}

/// The arrows go from page to page, unless a control uses them itself.
void SettingsWindow::keyPressEvent(QKeyEvent *event) {
    const int by = event->key() == Qt::Key_Down ? 1 : event->key() == Qt::Key_Up ? -1 : 0;
    const int wanted = static_cast<int>(m_current) + by;
    if (by != 0 && wanted >= 0 && wanted <= static_cast<int>(Page::About))
        showPage(static_cast<Page>(wanted));
    else
        Dialog::keyPressEvent(event);
}

void SettingsWindow::addSwitch(QBoxLayout *layout, const QString &text, const QString &note,
                               bool Settings::*value) {
    auto *control = new Switch(text, m_store.settings.*value);
    control->setNote(note);
    connect(control, &Switch::toggled, this, [this, value](bool on) {
        m_store.settings.*value = on;
        save();
    });
    layout->addWidget(control);
}

QWidget *SettingsWindow::looksPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(10));
    Settings &settings = m_store.settings;

    const auto line = [&](const QString &text, QWidget *control) {
        auto *row = new QHBoxLayout;
        row->addWidget(new Label(text), 1);
        row->addWidget(control);
        all->addLayout(row);
    };
    auto *mode =
        new Choice({tr("System"), tr("Light"), tr("Dark")}, static_cast<int>(settings.mode));
    connect(mode, &Choice::chosen, this, [this](int index) {
        m_store.settings.mode = static_cast<Theme::Mode>(index);
        Theme::the().setMode(m_store.settings.mode);
        save();
    });
    line(tr("Mode"), mode);

    auto *style =
        new Choice({tr("Outline"), tr("Filled Header")}, static_cast<int>(settings.paneStyle));
    connect(style, &Choice::chosen, this, [this](int index) {
        m_store.settings.paneStyle = static_cast<Theme::PaneStyle>(index);
        Theme::the().setPaneStyle(m_store.settings.paneStyle);
        save();
    });
    line(tr("Active pane"), style);

    const QList<int> steps{80, 90, 100, 110, 125, 150};
    QStringList titles;
    for (const int step : steps)
        titles << u"%1 %"_s.arg(step);
    auto *zoom = new Choice(titles, static_cast<int>(steps.indexOf(settings.zoom)));
    connect(zoom, &Choice::chosen, this, [this, steps](int index) {
        m_store.settings.zoom = steps.at(index);
        save();
        Theme::the().setZoom(m_store.settings.zoom);
        // All lengths have changed, also those of this window.
        done();
        emit reopenWanted();
    });
    line(tr("Zoom"), zoom);

    line(tr("Accent"), new AccentDots([this](const QColor &color) {
             m_store.settings.accent = color;
             Theme::the().setAccent(color);
             save();
         }));
    all->addSpacing(px(4));
    all->addWidget(caption(tr("Theme")));
    all->addWidget(new ThemeTiles([this](const QString &name) {
        m_store.settings.theme = name;
        Theme::the().setName(name);
        save();
    }));
    all->addStretch(1);
    return page;
}

QWidget *SettingsWindow::toolbarPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(8));
    auto *strip = new ToolbarStrip(m_commands);
    const auto shown = [this] {
        return m_store.settings.toolbar.isEmpty() ? Toolbar::usualItems()
                                                  : m_store.settings.toolbar;
    };
    strip->setItems(shown());
    all->addWidget(strip);
    auto *hint = new Label(tr("Drag to rearrange, drag out to remove. With the keys: Alt+← and "
                              "Alt+→ move, Del removes."),
                           12, Weight::Normal, Ink::Second);
    hint->setWordWrap(true);
    all->addWidget(hint);
    auto *top = new QHBoxLayout;
    auto *search = new TextField;
    search->setIcon(Icon::Search);
    search->setPlaceholderText(tr("Search commands to add"));
    auto *reset = new Button(tr("Restore Defaults"));
    top->addWidget(search, 1);
    top->addWidget(reset);
    all->addLayout(top);
    auto *parts = new ToolbarParts(m_commands, *strip);
    all->addWidget(parts, 1);

    connect(search, &QLineEdit::textChanged, parts, &ToolbarParts::setFilter);
    connect(parts, &ToolbarParts::keysReturned, search, [search] { search->setFocus(); });
    connect(strip, &ToolbarStrip::changed, this, [this, strip, reset] {
        m_store.settings.toolbar = Toolbar::stored(strip->items());
        reset->setEnabled(!m_store.settings.toolbar.isEmpty());
        save();
    });
    reset->setEnabled(!m_store.settings.toolbar.isEmpty());
    connect(reset, &Button::clicked, this, [strip] {
        strip->setItems(Toolbar::usualItems());
        emit strip->changed();
    });
    return page;
}

QWidget *SettingsWindow::filesPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(4));
    addSwitch(all, tr("Show hidden files"), {}, &Settings::hiddenShown);
    addSwitch(all, tr("Striped rows"), {}, &Settings::striped);
    addSwitch(all, tr("Small pictures in the list"),
              tr("Photos and PDF files show what is in them. The grid always does."),
              &Settings::pictures);
    addSwitch(all, tr("Open archives like folders"),
              tr("Otherwise they open in their application. Ctrl+PageDown always looks inside."),
              &Settings::archivesOpened);
    addSwitch(all, tr("Play films and music at once in Quick View"),
              tr("Otherwise they wait for the P key or a click."), &Settings::playsAtOnce);
    addSwitch(all, tr("README below the files"),
              tr("In pale ink, if a small folder leaves room for it."), &Settings::readmeShown);
    addSwitch(all, tr("Always calculate folder sizes"),
              tr("Not on network drives. Otherwise only when asked, with Ctrl+Alt+S."),
              &Settings::sizesCounted);
    addSwitch(all, tr("Always show tabs"), tr("Otherwise the tab bar appears with the second tab."),
              &Settings::tabStripAlways);
    addSwitch(all, tr("Reopen last tabs at startup"), {}, &Settings::restoreTabs);
    addSwitch(all, tr("Show recent folders in Places"), {}, &Settings::recentShown);
    addSwitch(all, tr("Drop Zone at the edge while dragging"),
              tr("Appears beside the panes as long as files are dragged."), &Settings::shelfAtEdge);

    all->addSpacing(px(12));
    all->addWidget(caption(tr("Date format")));
    const QStringList formats{QString(), u"yyyy-MM-dd HH:mm"_s, u"dd.MM.yyyy HH:mm"_s,
                              u"d MMM yyyy, HH:mm"_s};
    QStringList examples;
    const QString before = dateFormat();
    for (const QString &format : formats) {
        setDateFormat(format);
        examples << formatDate(QDateTime::currentSecsSinceEpoch());
    }
    setDateFormat(before);
    auto *date =
        new Choice(examples, static_cast<int>(formats.indexOf(m_store.settings.dateFormat)));
    connect(date, &Choice::chosen, this, [this, formats](int index) {
        m_store.settings.dateFormat = formats.at(index);
        setDateFormat(m_store.settings.dateFormat);
        emit Theme::the().changed();
        save();
    });
    all->addWidget(date);

    all->addSpacing(px(12));
    all->addWidget(caption(tr("Text editor")));
    auto *editor = new TextField(m_store.settings.editor);
    editor->setPlaceholderText(tr("System default, or a command such as kate or code --wait"));
    connect(editor, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_store.settings.editor = text.trimmed();
        m_store.save();
    });
    all->addWidget(editor);
    all->addStretch(1);
    return page;
}

QWidget *SettingsWindow::questionsPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(4));
    addSwitch(all, tr("Ask before copying and moving"),
              tr("Shows the destination, the size and the free space. The same key again starts."),
              &Settings::askBeforeCopy);
    addSwitch(all, tr("Ask before moving to the trash"), tr("Undo restores files from the trash."),
              &Settings::askBeforeTrash);
    addSwitch(all, tr("Show a message when something is done"),
              tr("At the bottom of the pane, with an Undo button."), &Settings::showDone);
    all->addSpacing(px(12));
    all->addWidget(caption(tr("Read copies back from the disk and compare them")));
    all->addSpacing(px(4));
    auto *check = new Choice({tr("Never"), tr("When Moving to Another Disk"), tr("Always")},
                             m_store.settings.checkCopies);
    connect(check, &Choice::chosen, this, [this](int index) {
        m_store.settings.checkCopies = index;
        save();
    });
    all->addWidget(check);
    all->addStretch(1);
    return page;
}

QWidget *SettingsWindow::terminalPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(8));

    all->addWidget(caption(tr("Shell")));
    auto *shell = new TextField(m_store.settings.terminalShell);
    const QString own = qEnvironmentVariable("SHELL", u"/bin/sh"_s);
    shell->setPlaceholderText(tr("Your own: %1").arg(own));
    connect(shell, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_store.settings.terminalShell = text.trimmed();
        m_store.save();
    });
    all->addWidget(shell);
    all->addWidget(new Label(tr("A path such as /usr/bin/fish. Works for the next terminal."), 12,
                             Weight::Normal, Ink::Second));

    all->addSpacing(px(12));
    all->addWidget(caption(tr("Font")));
    const auto nameOfFont = [this] {
        const QString &font = m_store.settings.terminalFont;
        return font.isEmpty() ? tr("System default") : font;
    };
    auto *font = new Button(nameOfFont());
    font->setIcon(Icon::Text);
    connect(font, &Button::clicked, this, [this, font, nameOfFont] {
        auto *menu = new Menu(this, tr("Font"));
        const auto add = [&](const QString &title, const QString &family) {
            QAction *action = menu->addEntry(title, Icon::None, [this, font, family, nameOfFont] {
                m_store.settings.terminalFont = family;
                font->setText(nameOfFont());
                save();
            });
            action->setCheckable(true);
            action->setChecked(family == m_store.settings.terminalFont);
        };
        add(tr("System default"), {});
        menu->addSeparator();
        for (const QString &family : QFontDatabase::families())
            if (QFontDatabase::isFixedPitch(family) && !QFontDatabase::isPrivateFamily(family))
                add(family, family);
        menu->openBelow(font);
    });
    auto *row = new QHBoxLayout;
    row->addWidget(font);
    row->addStretch(1);
    all->addLayout(row);

    const auto addNumbers = [&](const QString &title, const QList<int> &numbers,
                                int Settings::*value) {
        all->addSpacing(px(12));
        all->addWidget(caption(title));
        QStringList texts;
        for (const int number : numbers)
            texts << formatCount(number);
        auto *choice =
            new Choice(texts, static_cast<int>(numbers.indexOf(m_store.settings.*value)));
        connect(choice, &Choice::chosen, this, [this, numbers, value](int index) {
            m_store.settings.*value = numbers.at(index);
            save();
        });
        all->addWidget(choice);
    };
    addNumbers(tr("Size of the letters"), {11, 12, 13, 14, 15, 16, 18, 20},
               &Settings::terminalFontSize);
    addNumbers(tr("Lines that can be scrolled back"), {1'000, 10'000, 100'000},
               &Settings::terminalHistory);
    all->addStretch(1);
    return page;
}

QWidget *SettingsWindow::keysPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(8));
    auto *top = new QHBoxLayout;
    auto *search = new TextField;
    search->setIcon(Icon::Search);
    search->setPlaceholderText(tr("Search commands and shortcuts"));
    auto *reset = new Button(tr("Restore Defaults"));
    top->addWidget(search, 1);
    top->addWidget(reset);
    auto *set =
        new Choice({tr("Commander Keys"), tr("Desktop Keys")}, static_cast<int>(m_commands.set()));
    all->addWidget(set);
    all->addLayout(top);
    auto *list = new KeysList(m_commands);
    all->addWidget(list, 1);
    auto *told = new Label(tr("Click a shortcut to change it, or + to add one."), 12,
                           Weight::Normal, Ink::Second);
    all->addWidget(told);
    connect(search, &QLineEdit::textChanged, list, &KeysList::setFilter);
    connect(list, &KeysList::told, told, [told](const QString &text) {
        told->setText(text.isEmpty() ? tr("Click a shortcut to change it, or + to add one.")
                                     : text);
    });
    const auto keep = [this] {
        m_store.settings.keySet = m_commands.set();
        m_store.settings.keys = m_commands.changedKeys();
        save();
    };
    connect(set, &Choice::chosen, this, [this, keep, list](int index) {
        m_commands.useSet(static_cast<KeySet>(index));
        keep();
        list->viewport()->update();
    });
    connect(list, &KeysList::changed, this, keep);
    connect(reset, &Button::clicked, this, [this, keep, list] {
        m_commands.resetKeys();
        keep();
        list->viewport()->update();
    });
    return page;
}

QWidget *SettingsWindow::aboutPage() {
    auto *page = new QWidget;
    auto *all = new QVBoxLayout(page);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(px(8));
    all->addWidget(new Label(u"Native Commander"_s, 20, Weight::Bold));
    all->addWidget(new Label(tr("Version %1").arg(QCoreApplication::applicationVersion()), 14,
                             Weight::Normal, Ink::Second));
    all->addSpacing(px(8));
    auto *folder = new Label(tr("Settings, recent folders and the job journal are stored in %1.")
                                 .arg(readableShort(QFile::encodeName(Store::folder()))),
                             14, Weight::Normal, Ink::Second);
    folder->setWordWrap(true);
    all->addWidget(folder);
    all->addStretch(1);
    return page;
}
