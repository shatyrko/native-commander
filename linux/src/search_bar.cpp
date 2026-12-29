#include "search_bar.h"

#include "dialog.h"
#include "format.h"
#include "menu.h"
#include "theme.h"

#include <QMouseEvent>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {

constexpr int fieldHeight = 36;
constexpr int chipHeight = 26;
constexpr int chipGap = 6;
constexpr int problemHeight = 22;

struct Extensions {
    const char *title;
    const char *list;
    Icon icon;
};

/// Kinds of files that people look for, by their endings.
constexpr Extensions kindsOfFiles[] = {
    {QT_TRANSLATE_NOOP("SearchBar", "Pictures"),
     "jpg, jpeg, png, gif, webp, avif, heic, heif, svg, bmp, tiff, tif, raw, cr2, nef, arw, dng",
     Icon::Image},
    {QT_TRANSLATE_NOOP("SearchBar", "Videos"), "mp4, mkv, mov, avi, webm, m4v, mpg, mpeg, wmv",
     Icon::Film},
    {QT_TRANSLATE_NOOP("SearchBar", "Music"), "mp3, flac, m4a, aac, ogg, opus, wav, aiff",
     Icon::Music},
    {QT_TRANSLATE_NOOP("SearchBar", "Documents"),
     "pdf, doc, docx, odt, rtf, txt, md, xls, xlsx, ods, csv, ppt, pptx, odp, epub",
     Icon::Document},
    {QT_TRANSLATE_NOOP("SearchBar", "Archives"),
     "zip, tar, gz, tgz, bz2, xz, zst, 7z, rar, iso, dmg", Icon::Archive},
    {QT_TRANSLATE_NOOP("SearchBar", "Source Code"),
     "c, h, cpp, hpp, cc, rs, go, py, js, ts, jsx, tsx, vue, java, kt, swift, rb, php, cs, sh, "
     "lua, sql, html, css, json, yaml, yml, toml, xml",
     Icon::Code},
};

QString changedText(SearchQuery::Changed changed) {
    switch (changed) {
    case SearchQuery::Changed::Today:
        return SearchBar::tr("Changed today");
    case SearchQuery::Changed::Week:
        return SearchBar::tr("Changed in the last 7 days");
    case SearchQuery::Changed::Month:
        return SearchBar::tr("Changed in the last 30 days");
    case SearchQuery::Changed::Year:
        return SearchBar::tr("Changed in the last year");
    default:
        return SearchBar::tr("Any time");
    }
}

QString sizeText(SearchQuery::Size size) {
    switch (size) {
    case SearchQuery::Size::Small:
        return SearchBar::tr("Up to 1 MB");
    case SearchQuery::Size::Medium:
        return SearchBar::tr("1 to 100 MB");
    case SearchQuery::Size::Large:
        return SearchBar::tr("100 MB to 1 GB");
    case SearchQuery::Size::Huge:
        return SearchBar::tr("Larger than 1 GB");
    default:
        return SearchBar::tr("Any size");
    }
}

QString extensionsText(const QString &extensions) {
    for (const Extensions &kind : kindsOfFiles)
        if (extensions == QLatin1StringView(kind.list))
            return SearchBar::tr(kind.title);
    return extensions;
}

} // namespace

SearchBar::SearchBar(QWidget *parent)
    : QWidget(parent), m_name(new TextField({}, this)), m_contents(new TextField({}, this)),
      m_filters(new IconButton(Icon::Sliders, tr("Narrow Down"), this)),
      m_close(new IconButton(Icon::X, tr("Close Search"), this)) {
    setMouseTracking(true);
    m_name->setIcon(Icon::Search);
    m_name->setPlaceholderText(tr("Name or *.pattern"));
    m_contents->setIcon(Icon::Text);
    m_contents->setPlaceholderText(tr("Text in the files"));
    for (TextField *field : {m_name, m_contents}) {
        field->installEventFilter(this);
        connect(field, &QLineEdit::textChanged, this, [this] {
            if (m_filling)
                return;
            m_query.name = m_name->text();
            m_query.contents = m_contents->text();
            emit queryChanged(true);
        });
    }
    connect(m_filters, &IconButton::clicked, this, &SearchBar::showFilters);
    connect(m_close, &IconButton::clicked, this, &SearchBar::closeWanted);
    connect(&Theme::the(), &Theme::changed, this, &SearchBar::place);
}

void SearchBar::setQuery(const SearchQuery &query) {
    m_query = query;
    m_filling = true;
    m_name->setText(query.name);
    m_contents->setText(query.contents);
    m_filling = false;
    m_problem.clear();
    updateChips();
}

void SearchBar::takeKeys(bool contents) {
    TextField *field = contents ? m_contents : m_name;
    field->setFocus(Qt::ShortcutFocusReason);
    field->selectAll();
}

void SearchBar::setProblem(const QString &text) {
    if (m_problem == text)
        return;
    m_problem = text;
    updateGeometry();
    update();
}

void SearchBar::change(const std::function<void(SearchQuery &)> &change) {
    change(m_query);
    updateChips();
    emit queryChanged(false);
}

// ---- What narrows it down ----

void SearchBar::updateChips() {
    m_chips.clear();
    m_hovered = -1;
    const auto add = [&](bool wanted, const QString &text, std::function<void(SearchQuery &)> off) {
        if (wanted)
            m_chips.append({text, std::move(off), {}});
    };
    const SearchQuery &now = m_query;
    add(now.kinds == SearchQuery::Kinds::Files, tr("Only files"),
        [](SearchQuery &query) { query.kinds = SearchQuery::Kinds::All; });
    add(now.kinds == SearchQuery::Kinds::Folders, tr("Only folders"),
        [](SearchQuery &query) { query.kinds = SearchQuery::Kinds::All; });
    add(!now.extensions.isEmpty(), extensionsText(now.extensions),
        [](SearchQuery &query) { query.extensions.clear(); });
    add(now.changed != SearchQuery::Changed::AnyTime, changedText(now.changed),
        [](SearchQuery &query) { query.changed = SearchQuery::Changed::AnyTime; });
    add(now.size != SearchQuery::Size::Any, sizeText(now.size),
        [](SearchQuery &query) { query.size = SearchQuery::Size::Any; });
    add(now.onlyHere, tr("Not in the folders below"),
        [](SearchQuery &query) { query.onlyHere = false; });
    add(now.hidden, tr("With hidden files"), [](SearchQuery &query) { query.hidden = false; });
    add(now.archives, tr("In archives too"), [](SearchQuery &query) { query.archives = false; });
    add(now.skipIgnored, tr("Without what git ignores"),
        [](SearchQuery &query) { query.skipIgnored = false; });
    add(now.caseSensitive, tr("Match case"),
        [](SearchQuery &query) { query.caseSensitive = false; });
    add(now.regex, tr("Regular expressions"), [](SearchQuery &query) { query.regex = false; });
    if (m_chips.size() > 1)
        m_chips.append({tr("Clear all"),
                        [](SearchQuery &query) {
                            const SearchQuery before = std::exchange(query, SearchQuery());
                            query.name = before.name;
                            query.contents = before.contents;
                        },
                        {}});
    m_filters->setOn(!m_chips.isEmpty());
    placeChips(width(), m_chips);
    updateGeometry();
    update();
}

int SearchBar::placeChips(int width, QList<Chip> &chips) const {
    if (chips.isEmpty())
        return 0;
    const QFontMetrics metrics(uiFont(12, Weight::Medium));
    int left = 0;
    int top = px(fieldHeight + chipGap);
    for (Chip &chip : chips) {
        const int needed = qMin(metrics.horizontalAdvance(chip.text) + px(34), width);
        if (left > 0 && left + needed > width) {
            left = 0;
            top += px(chipHeight + 4);
        }
        chip.where = QRect(left, top, needed, px(chipHeight));
        left += needed + px(chipGap);
    }
    return top + px(chipHeight) - px(fieldHeight);
}

int SearchBar::heightFor(int width) const {
    QList<Chip> chips = m_chips;
    return px(fieldHeight) + placeChips(width, chips) +
           (m_problem.isEmpty() ? 0 : px(problemHeight));
}

void SearchBar::showFilters() {
    emit activated();
    auto *menu = new Menu(this, tr("Narrow Down"));
    // Everything that can be on or off, or one of a few.
    const auto add = [this](Menu *to, const QString &title, bool on,
                            std::function<void(SearchQuery &)> choose, Icon icon = Icon::None) {
        QAction *action = to->addEntry(title, icon, [this, choose] { change(choose); });
        action->setCheckable(true);
        action->setChecked(on);
    };

    Menu *where = menu->addSubmenu(tr("Where"), Icon::Folder);
    where->addEntry(tr("In the Home Folder"), Icon::Home,
                    [this] { emit folderWanted(homeFolder()); });
    where->addEntry(tr("In the Whole File System"), Icon::Disk, [this] { emit folderWanted("/"); });
    add(where, tr("Not in the Folders Below"), m_query.onlyHere,
        [](SearchQuery &query) { query.onlyHere = !query.onlyHere; });

    Menu *what = menu->addSubmenu(tr("What"), Icon::Document);
    using Kinds = SearchQuery::Kinds;
    for (const auto &[kinds, title] :
         {std::pair(Kinds::All, tr("Files and Folders")), std::pair(Kinds::Files, tr("Only Files")),
          std::pair(Kinds::Folders, tr("Only Folders"))})
        add(what, title, m_query.kinds == kinds,
            [kinds](SearchQuery &query) { query.kinds = kinds; });
    what->addSeparator();
    for (const Extensions &kind : kindsOfFiles) {
        const QString list = QLatin1StringView(kind.list);
        add(
            what, tr(kind.title), m_query.extensions == list,
            [list](SearchQuery &query) {
                query.extensions = query.extensions == list ? QString() : list;
            },
            kind.icon);
    }
    what->addEntry(tr("Other Extensions…"), Icon::Pencil, [this] {
        askForText(
            window(), tr("Extensions"), tr("Only files with one of these"), m_query.extensions,
            tr("Search"), {},
            [this](const QString &text) {
                change([&](SearchQuery &query) { query.extensions = text.trimmed(); });
            },
            tr("For example: pdf, docx, tar.gz"));
    });

    Menu *when = menu->addSubmenu(tr("When"), Icon::Clock);
    using Changed = SearchQuery::Changed;
    for (const Changed changed :
         {Changed::AnyTime, Changed::Today, Changed::Week, Changed::Month, Changed::Year})
        add(when, changedText(changed), m_query.changed == changed,
            [changed](SearchQuery &query) { query.changed = changed; });

    Menu *large = menu->addSubmenu(tr("Size"), Icon::Disk);
    using Size = SearchQuery::Size;
    for (const Size size : {Size::Any, Size::Small, Size::Medium, Size::Large, Size::Huge})
        add(large, sizeText(size), m_query.size == size,
            [size](SearchQuery &query) { query.size = size; });

    menu->addSeparator();
    add(menu, tr("Hidden Files Too"), m_query.hidden,
        [](SearchQuery &query) { query.hidden = !query.hidden; });
    add(menu, tr("In Archives Too"), m_query.archives,
        [](SearchQuery &query) { query.archives = !query.archives; });
    add(menu, tr("Without What Git Ignores"), m_query.skipIgnored,
        [](SearchQuery &query) { query.skipIgnored = !query.skipIgnored; });
    add(menu, tr("Match Case"), m_query.caseSensitive,
        [](SearchQuery &query) { query.caseSensitive = !query.caseSensitive; });
    add(menu, tr("Regular Expressions"), m_query.regex,
        [](SearchQuery &query) { query.regex = !query.regex; });
    menu->openBelow(m_filters);
}

// ---- Keys and the mouse ----

bool SearchBar::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::FocusIn)
        emit activated();
    const bool override = event->type() == QEvent::ShortcutOverride;
    if (!override && event->type() != QEvent::KeyPress)
        return QWidget::eventFilter(watched, event);
    const auto *key = static_cast<QKeyEvent *>(event);
    if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    switch (key->key()) {
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_Down:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Escape:
        break;
    default:
        return false;
    }
    if (override) {
        event->accept();
        return true;
    }
    if (key->key() == Qt::Key_Escape)
        emit closeWanted();
    else if (key->key() == Qt::Key_Tab && watched == m_name)
        takeKeys(true);
    else if (key->key() == Qt::Key_Backtab)
        takeKeys(watched == m_name);
    else
        emit listWanted();
    return true;
}

int SearchBar::chipAt(const QPoint &position) const {
    for (qsizetype i = 0; i < m_chips.size(); ++i)
        if (m_chips.at(i).where.contains(position))
            return static_cast<int>(i);
    return -1;
}

void SearchBar::mousePressEvent(QMouseEvent *) {
    emit activated();
}

void SearchBar::mouseReleaseEvent(QMouseEvent *event) {
    const int chip = chipAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && chip >= 0)
        change(std::function(m_chips.at(chip).remove));
}

void SearchBar::mouseMoveEvent(QMouseEvent *event) {
    const int chip = chipAt(event->position().toPoint());
    if (chip != m_hovered) {
        m_hovered = chip;
        update();
    }
}

void SearchBar::leaveEvent(QEvent *) {
    m_hovered = -1;
    update();
}

// ---- Looks ----

void SearchBar::place() {
    const QSize button = m_filters->sizeHint();
    const int gap = px(chipGap);
    const int fields = width() - 2 * button.width() - 3 * gap;
    const int top = (px(fieldHeight) - button.height()) / 2;
    const int first = fields / 2;
    m_name->setGeometry(0, 0, first, px(fieldHeight));
    m_contents->setGeometry(first + gap, 0, fields - first, px(fieldHeight));
    m_filters->setGeometry(fields + 2 * gap, top, button.width(), button.height());
    m_close->setGeometry(width() - button.width(), top, button.width(), button.height());
    placeChips(width(), m_chips);
    update();
}

void SearchBar::resizeEvent(QResizeEvent *) {
    place();
}

void SearchBar::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(uiFont(12, Weight::Medium));
    for (qsizetype i = 0; i < m_chips.size(); ++i) {
        const Chip &chip = m_chips.at(i);
        const bool hovered = i == m_hovered;
        // The last one of several is no filter: it takes all of them away.
        const bool clears = m_chips.size() > 1 && i + 1 == m_chips.size();
        painter.setPen(Qt::NoPen);
        painter.setBrush(clears ? colors.tint(hovered ? 0.09 : 0)
                                : withAlpha(colors.accent, hovered ? 0.34 : 0.2));
        painter.drawRoundedRect(chip.where, pxf(7), pxf(7));
        painter.setPen(clears && !hovered ? colors.second : colors.text);
        const QRect text = chip.where.adjusted(px(9), 0, -px(22), 0);
        painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(chip.text, Qt::ElideRight, text.width()));
        drawIcon(painter,
                 QRect(chip.where.right() - px(20), chip.where.top(), px(16), px(chipHeight)),
                 Icon::X, pxf(12), hovered ? colors.text : colors.icon);
    }
    if (!m_problem.isEmpty()) {
        painter.setFont(uiFont(13));
        painter.setPen(colors.danger);
        const QRect where(px(2), height() - px(problemHeight), width() - px(4), px(problemHeight));
        painter.drawText(
            where, Qt::AlignVCenter | Qt::AlignLeft,
            painter.fontMetrics().elidedText(m_problem, Qt::ElideRight, where.width()));
    }
}
