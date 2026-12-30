#include "comparison_dialog.h"

#include "conflicts_dialog.h"
#include "format.h"
#include "latin_key.h"
#include "menu.h"
#include "store.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QContextMenuEvent>
#include <QDateTime>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;
using Difference = Comparison::Difference;
using Hand = Comparison::Hand;
using Wish = Comparison::Wish;

namespace {

constexpr int lineHeight = 32;
constexpr int listHeight = 420;
constexpr int chipWidth = 44;
constexpr int sizeWidth = 72;

int dateWidth() {
    static const qint64 longDate = QDateTime({2028, 12, 28}, {22, 58}).toSecsSinceEpoch();
    return QFontMetrics(uiFont(12)).horizontalAdvance(formatDate(longDate)) + px(10);
}

bool isWritten(Wish wish, Hand hand) {
    return wish == (hand == Hand::Left ? Wish::ToLeft : Wish::ToRight);
}

bool isDeleted(Wish wish, Hand hand) {
    return wish == (hand == Hand::Left ? Wish::DeleteLeft : Wish::DeleteRight);
}

/// The names above the two sides.
class SideTitles : public QWidget {
public:
    SideTitles(const QByteArray &left, const QByteArray &right)
        : m_left(shownPath(left)), m_right(shownPath(right)) {
        setFixedHeight(px(26));
        setToolTip(m_left + u"\n"_s + m_right);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        const auto parts = ComparisonList::partsOf(rect());
        painter.setFont(uiFont(12, Weight::Medium));
        painter.setPen(Theme::the().colors().second);
        const auto title = [&](const QRect &where, const QString &text) {
            painter.drawText(where, Qt::AlignRight | Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(text, Qt::ElideLeft, where.width()));
        };
        title(parts.left, m_left);
        title(parts.right, m_right);
    }

private:
    QString m_left;
    QString m_right;
};

} // namespace

// ---- ComparisonList ----

ComparisonList::ComparisonList(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
}

void ComparisonList::setComparison(Comparison *comparison) {
    m_comparison = comparison;
    refresh();
}

void ComparisonList::refresh() {
    m_count = m_comparison ? m_comparison->count() : 0;
    const qsizetype last = qMax<qsizetype>(0, m_count - 1);
    m_current = qBound<qsizetype>(0, m_current, last);
    m_anchor = qBound<qsizetype>(0, m_anchor, last);
    updateScrollBar();
    viewport()->update();
}

void ComparisonList::setMessage(const QString &message) {
    m_message = message;
    viewport()->update();
}

int ComparisonList::page() const {
    return qMax(1, viewport()->height() / px(lineHeight) - 1);
}

void ComparisonList::updateScrollBar() {
    const qsizetype height = m_count * px(lineHeight) - viewport()->height();
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(lineHeight));
    verticalScrollBar()->setRange(
        0, static_cast<int>(std::clamp<qsizetype>(height, 0, std::numeric_limits<int>::max())));
}

void ComparisonList::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

QRect ComparisonList::rectOf(qsizetype line) const {
    const qsizetype top = line * px(lineHeight) - verticalScrollBar()->value();
    return {0, static_cast<int>(top), viewport()->width(), px(lineHeight)};
}

qsizetype ComparisonList::lineAt(const QPoint &point) const {
    const qsizetype line = (point.y() + verticalScrollBar()->value()) / px(lineHeight);
    return line < m_count ? line : -1;
}

ComparisonList::Parts ComparisonList::partsOf(const QRect &line) {
    const int side = px(sizeWidth) + dateWidth();
    const int right = line.right() - px(14) - side;
    const int chip = right - px(chipWidth + 10);
    const int left = chip - px(10) - side;
    const auto part = [&](int from, int width) {
        return QRect(from, line.top(), width, line.height());
    };
    return {part(px(10), left - px(22)), part(left, side), part(chip, px(chipWidth + 10)),
            part(right, side)};
}

void ComparisonList::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_count == 0) {
        painter.setFont(uiFont(14));
        painter.setPen(Theme::the().colors().second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    const qsizetype first =
        qMax(0, event->rect().top() + verticalScrollBar()->value()) / px(lineHeight);
    const auto lines = m_comparison->lines(first, event->rect().height() / px(lineHeight) + 2);
    const auto [from, to] = std::minmax(m_current, m_anchor);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const qsizetype number = first + i;
        paintLine(painter, rectOf(number), lines.at(i), number >= from && number <= to,
                  number == m_current, number % 2 == 1);
    }
}

void ComparisonList::paintLine(QPainter &painter, const QRect &where, const Comparison::Line &line,
                               bool isChosen, bool isCurrent, bool isOdd) const {
    const Colors &colors = Theme::the().colors();
    const QRectF plate = QRectF(where).adjusted(0.75, 0.75, -px(8), -0.75);
    painter.setPen(isCurrent ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
    painter.setBrush(isChosen ? withAlpha(colors.accent, 0.14) : colors.tint(isOdd ? 0.0 : 0.035));
    painter.drawRoundedRect(plate, px(8), px(8));

    const Parts parts = partsOf(where);
    const bool isFolder = line.left.isFolder || line.right.isFolder;
    const QString path = readable(line.below);
    const auto slash = path.lastIndexOf(u'/') + 1;
    drawIcon(painter, QRect(parts.name.left(), where.top(), px(20), where.height()),
             isFolder ? Icon::Folder : iconForName(path.sliced(slash)), pxf(17),
             isFolder ? colors.accent : colors.icon);

    // The folders before the name pale, and cut off before the name is.
    QRect room = parts.name.adjusted(px(28), 0, 0, 0);
    const auto text = [&](const QString &what, const QColor &color, Weight weight = Weight::Normal,
                          Qt::TextElideMode elide = Qt::ElideMiddle) {
        painter.setFont(uiFont(13, weight));
        painter.setPen(color);
        const QString shown = painter.fontMetrics().elidedText(what, elide, room.width());
        painter.drawText(room, Qt::AlignVCenter, shown);
        room.setLeft(room.left() + painter.fontMetrics().horizontalAdvance(shown));
    };
    const QString name = path.sliced(slash);
    if (slash > 0) {
        const QRect all = room;
        const int nameWidth = QFontMetrics(uiFont(13, Weight::Medium)).horizontalAdvance(name);
        room.setWidth(qMax(room.width() / 3, room.width() - nameWidth - px(2)));
        text(path.first(slash), colors.second, Weight::Normal, Qt::ElideLeft);
        room.setRight(all.right());
    }
    text(name, colors.text, Weight::Medium);
    if (const quint64 files = qMax(line.left.files, line.right.files); isFolder && room.width() > 0)
        text(u"   "_s + formatFiles(files), colors.second, Weight::Normal, Qt::ElideRight);

    // What will be gone is struck out, and the newer one a little stronger.
    const auto side = [&](Hand hand, const QRect &place) {
        const Comparison::Side &one = hand == Hand::Left ? line.left : line.right;
        const Comparison::Side &two = hand == Hand::Left ? line.right : line.left;
        const bool deleted = isDeleted(line.wish, hand);
        if (!one.isThere) {
            painter.setFont(uiFont(12));
            painter.setPen(colors.quiet);
            painter.drawText(place, Qt::AlignRight | Qt::AlignVCenter, u"–"_s);
            return;
        }
        const bool gone = deleted || isWritten(line.wish, hand);
        const bool newer = two.isThere && one.modified > two.modified;
        QFont font = uiFont(12, newer ? Weight::Medium : Weight::Normal);
        font.setStrikeOut(gone);
        painter.setFont(font);
        painter.setPen(deleted ? colors.danger : newer && !gone ? colors.text : colors.second);
        const QRect date(place.right() - dateWidth() + 1, place.top(), dateWidth(), place.height());
        painter.drawText(date, Qt::AlignRight | Qt::AlignVCenter, formatDate(one.modified));
        painter.drawText(QRect(place.left(), place.top(), px(sizeWidth), place.height()),
                         Qt::AlignRight | Qt::AlignVCenter, formatSize(one.size));
    };
    side(Hand::Left, parts.left);
    side(Hand::Right, parts.right);

    const QRectF chip(parts.chip.center().x() - px(chipWidth) / 2.0 + 1,
                      where.center().y() - px(11) + 0.5, px(chipWidth), px(22));
    QColor ground;
    QColor ink = colors.text;
    Icon icon = Icon::None;
    QString sign;
    switch (line.wish) {
    case Wish::ToRight:
        icon = Icon::ArrowRight;
        break;
    case Wish::ToLeft:
        icon = Icon::ArrowLeft;
        break;
    case Wish::DeleteLeft:
    case Wish::DeleteRight:
        icon = Icon::Trash;
        break;
    case Wish::Nothing:
        ink = colors.second;
        sign = line.isOpen                                 ? u"…"_s
               : line.difference == Difference::Same       ? u"="_s
               : line.difference == Difference::Unreadable ? u"?"_s
               : line.left.isThere && line.right.isThere   ? u"≠"_s
                                                           : u"·"_s;
        break;
    }
    if (icon == Icon::Trash)
        ground = withAlpha(colors.danger, 0.24);
    else if (icon != Icon::None)
        ground = withAlpha(colors.accent, 0.28);
    else
        ground = colors.tint(0.07);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ground);
    painter.drawRoundedRect(chip, px(7), px(7));
    if (icon != Icon::None) {
        drawIcon(painter, chip, icon, pxf(15), ink);
        return;
    }
    painter.setFont(uiFont(13, Weight::Medium));
    painter.setPen(line.difference == Difference::Unreadable ? colors.warning : ink);
    painter.drawText(chip, Qt::AlignCenter, sign);
}

void ComparisonList::moveTo(qsizetype line, bool extend) {
    if (m_count == 0)
        return;
    m_current = qBound<qsizetype>(0, line, m_count - 1);
    if (!extend)
        m_anchor = m_current;
    QScrollBar *bar = verticalScrollBar();
    const QRect where = rectOf(m_current);
    if (where.top() < 0)
        bar->setValue(bar->value() + where.top());
    else if (where.bottom() >= viewport()->height())
        bar->setValue(bar->value() + where.bottom() + 1 - viewport()->height());
    viewport()->update();
}

void ComparisonList::chooseAll() {
    if (m_count == 0)
        return;
    m_anchor = 0;
    m_current = m_count - 1;
    viewport()->update();
}

QList<qsizetype> ComparisonList::chosen() const {
    QList<qsizetype> lines;
    const auto [from, to] = std::minmax(m_current, m_anchor);
    for (qsizetype line = from; line <= to && line < m_count; ++line)
        lines.append(line);
    return lines;
}

void ComparisonList::wish(Wish wish) {
    if (m_comparison)
        m_comparison->wish(chosen(), wish);
}

void ComparisonList::wishNext() {
    wishNextFrom(m_current);
}

/// The next wish of this line, and the same for all others that are chosen.
void ComparisonList::wishNextFrom(qsizetype line) {
    if (!m_comparison || m_count == 0)
        return;
    m_comparison->wishNext(line);
    const auto now = m_comparison->lines(line, 1);
    if (m_current != m_anchor && !now.isEmpty())
        wish(now.constFirst().wish);
}

void ComparisonList::wishAway() {
    if (!m_comparison)
        return;
    QList<qsizetype> left;
    QList<qsizetype> right;
    const auto [from, to] = std::minmax(m_current, m_anchor);
    const auto lines = m_comparison->lines(from, to - from + 1);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).difference == Difference::OnlyLeft)
            left.append(from + i);
        else if (lines.at(i).difference == Difference::OnlyRight)
            right.append(from + i);
    }
    if (!left.isEmpty())
        m_comparison->wish(left, Wish::DeleteLeft);
    if (!right.isEmpty())
        m_comparison->wish(right, Wish::DeleteRight);
}

void ComparisonList::mousePressEvent(QMouseEvent *event) {
    emit touched();
    const QPoint position = event->position().toPoint();
    const qsizetype line = lineAt(position);
    if (line < 0)
        return;
    const auto [from, to] = std::minmax(m_current, m_anchor);
    const bool isChosen = line >= from && line <= to;
    if (event->button() == Qt::RightButton) {
        if (!isChosen)
            moveTo(line, false);
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    const bool onChip = partsOf(rectOf(line)).chip.contains(position);
    if (!onChip || !isChosen)
        moveTo(line, event->modifiers() & Qt::ShiftModifier);
    if (onChip)
        wishNextFrom(line);
}

void ComparisonList::contextMenuEvent(QContextMenuEvent *event) {
    const qsizetype number = lineAt(event->pos());
    if (number < 0)
        return;
    const auto found = m_comparison->lines(number, 1);
    if (found.isEmpty())
        return;
    const Comparison::Line line = found.constFirst();
    const qsizetype count = chosen().size();
    auto *menu = new Menu(this, count > 1 ? tr("%1 lines").arg(formatCount(count))
                                          : readable(nameOf(line.below)));
    const auto entry = [&](const QString &title, Icon icon, Wish wish, const QString &key) {
        QAction *action = menu->addEntry(title, icon, [this, wish] { this->wish(wish); }, key);
        if (icon == Icon::Trash)
            Menu::setDanger(action);
    };
    const bool several = count > 1;
    if (several || line.left.isThere)
        entry(tr("Copy to the Right"), Icon::ArrowRight, Wish::ToRight, tr("Right"));
    if (several || line.right.isThere)
        entry(tr("Copy to the Left"), Icon::ArrowLeft, Wish::ToLeft, tr("Left"));
    entry(tr("Do Nothing"), Icon::Minus, Wish::Nothing, u"0"_s);
    menu->addSeparator();
    if (several || line.left.isThere)
        entry(tr("Delete on the Left"), Icon::Trash, Wish::DeleteLeft, {});
    if (several || line.right.isThere)
        entry(tr("Delete on the Right"), Icon::Trash, Wish::DeleteRight, {});
    if (!several) {
        menu->addSeparator();
        const auto show = [&](const QString &title, Hand hand) {
            menu->addEntry(title, Icon::Go,
                           [this, hand, below = line.below] { emit showWanted(hand, below); });
        };
        if (line.left.isThere)
            show(tr("Show in the Left Pane"), Hand::Left);
        if (line.right.isThere)
            show(tr("Show in the Right Pane"), Hand::Right);
    }
    menu->openAt(event->globalPos());
}

// ---- DifferenceChips ----

namespace {

struct ChipTitle {
    Difference kind;
    const char *title;
};
// What is most often of interest comes first, and what is the same last.
constexpr ChipTitle chipTitles[] = {
    {Difference::OnlyLeft, QT_TRANSLATE_NOOP("DifferenceChips", "Only left")},
    {Difference::OnlyRight, QT_TRANSLATE_NOOP("DifferenceChips", "Only right")},
    {Difference::LeftNewer, QT_TRANSLATE_NOOP("DifferenceChips", "Newer left")},
    {Difference::RightNewer, QT_TRANSLATE_NOOP("DifferenceChips", "Newer right")},
    {Difference::Different, QT_TRANSLATE_NOOP("DifferenceChips", "Different")},
    {Difference::Kinds, QT_TRANSLATE_NOOP("DifferenceChips", "File and folder")},
    {Difference::Unreadable, QT_TRANSLATE_NOOP("DifferenceChips", "Unreadable")},
    {Difference::Same, QT_TRANSLATE_NOOP("DifferenceChips", "Same")},
};

} // namespace

DifferenceChips::DifferenceChips(QWidget *parent) : QWidget(parent) {
    setFixedHeight(px(26));
}

void DifferenceChips::setCounts(const std::array<quint64, 8> &counts) {
    if (m_counts == counts)
        return;
    m_counts = counts;
    updateGeometry();
    update();
}

QSize DifferenceChips::sizeHint() const {
    return {px(300), px(26)};
}

QRect DifferenceChips::rectOf(Difference kind) const {
    const QFontMetrics metrics(uiFont(12, Weight::Medium));
    int left = 0;
    for (const ChipTitle &one : chipTitles) {
        const quint64 count = m_counts.at(static_cast<size_t>(one.kind));
        if (count == 0)
            continue;
        const int width = metrics.horizontalAdvance(tr(one.title) + u"  "_s +
                                                    formatCount(static_cast<qint64>(count))) +
                          px(20);
        if (one.kind == kind)
            return {left, 0, width, height()};
        left += width + px(6);
    }
    return {};
}

void DifferenceChips::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(uiFont(12, Weight::Medium));
    for (const ChipTitle &one : chipTitles) {
        const QRect where = rectOf(one.kind);
        if (where.isEmpty())
            continue;
        const bool on = m_mask >> static_cast<uint>(one.kind) & 1U;
        painter.setPen(on ? QPen(Qt::NoPen) : QPen(colors.tint(0.22), 1));
        painter.setBrush(on ? QBrush(withAlpha(colors.accent, 0.26)) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(QRectF(where).adjusted(0.5, 0.5, -0.5, -0.5), px(8), px(8));
        painter.setPen(on ? colors.text : colors.second);
        const quint64 count = m_counts.at(static_cast<size_t>(one.kind));
        painter.drawText(where, Qt::AlignCenter,
                         tr(one.title) + u"  "_s + formatCount(static_cast<qint64>(count)));
    }
}

void DifferenceChips::mousePressEvent(QMouseEvent *event) {
    for (const ChipTitle &one : chipTitles) {
        if (!rectOf(one.kind).contains(event->position().toPoint()))
            continue;
        m_mask ^= 1U << static_cast<uint>(one.kind);
        update();
        emit chosen(m_mask);
        return;
    }
}

// ---- ComparisonDialog ----

ComparisonDialog::ComparisonDialog(QWidget *window, Operations &operations,
                                   const Settings &settings, const QByteArray &left,
                                   const QByteArray &right, bool toRight)
    : Dialog(window, tr("Compare Folders"), 1000), m_operations(operations), m_settings(settings),
      m_roots{left, right},
      m_course(
          new Choice({tr("To the Right"), tr("Both Ways"), tr("To the Left")}, toRight ? 0 : 2)),
      m_mirror(new Switch(tr("Mirror"), false)),
      m_contents(new Switch(tr("Compare contents"), false)), m_without(new TextField),
      m_chips(new DifferenceChips), m_list(new ComparisonList),
      m_summary(new Label({}, 13, Weight::Normal, Ink::Second)),
      m_warning(new Label({}, 13, Weight::Medium, Ink::Warning)) {
    m_mirror->setToolTip(
        tr("One side becomes the same as the other: what exists only there goes to "
           "the trash, and newer files are replaced too."));
    m_contents->setToolTip(tr("Reads files of the same size. Otherwise size and date decide."));
    m_without->setPlaceholderText(tr("Leave out: node_modules; .*"));
    auto *top = new QHBoxLayout;
    top->setSpacing(px(14));
    top->addWidget(m_course);
    top->addWidget(m_mirror);
    top->addWidget(m_contents);
    top->addStretch(1);
    top->addWidget(m_without);
    for (Switch *one : {m_mirror, m_contents})
        one->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    body()->addLayout(top);
    body()->addWidget(m_chips);
    body()->addWidget(new SideTitles(left, right));
    m_list->setFixedHeight(qMax(px(160), qMin(px(listHeight), window->height() - px(330))));
    body()->addWidget(m_list);
    body()->addWidget(m_summary);
    m_warning->setWordWrap(true);
    m_warning->hide();
    body()->addWidget(m_warning);
    addBesideButtons(
        new Label(tr("← → copy   Del delete   0 nothing   Space next   Shift for several"), 12,
                  Weight::Normal, Ink::Quiet));
    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_start = addButton(tr("Copy"), Button::Kind::Main, [this] { prepare(); });

    m_later.setSingleShot(true);
    m_later.setInterval(500);
    connect(&m_later, &QTimer::timeout, this, &ComparisonDialog::compare);
    connect(m_without, &QLineEdit::textEdited, this, [this] { m_later.start(); });
    connect(m_contents, &Switch::toggled, this, &ComparisonDialog::compare);
    connect(m_course, &Choice::chosen, this, &ComparisonDialog::arrange);
    connect(m_mirror, &Switch::toggled, this, &ComparisonDialog::arrange);
    connect(m_chips, &DifferenceChips::chosen, this, [this](uint mask) {
        m_comparison->show(mask);
        m_list->refresh();
    });
    connect(m_list, &ComparisonList::touched, this, [this] { setFocus(); });
    connect(m_list, &ComparisonList::showWanted, this, [this](Hand hand, const QByteArray &below) {
        const QByteArray path = joined(root(hand), below);
        done();
        emit showWanted(hand, path);
    });
    connect(&operations, &Operations::changed, this, &ComparisonDialog::lookAtPlans);
    compare();
}

ComparisonDialog::~ComparisonDialog() {
    dropPlans();
}

const QByteArray &ComparisonDialog::root(Hand hand) const {
    return m_roots[static_cast<size_t>(hand)];
}

/// Reads both folders again.
void ComparisonDialog::compare() {
    m_later.stop();
    dropPlans();
    m_list->setComparison(nullptr);
    m_comparison = std::make_unique<Comparison>(m_roots[0], m_roots[1], m_contents->isOn(),
                                                m_without->text().trimmed());
    m_comparison->show(m_chips->mask());
    connect(m_comparison.get(), &Comparison::changed, this, &ComparisonDialog::look);
    m_list->setComparison(m_comparison.get());
    arrange();
    look();
}

void ComparisonDialog::arrange() {
    const auto course = static_cast<Comparison::Course>(m_course->current());
    const bool canMirror = course != Comparison::Course::BothWays;
    m_mirror->setEnabled(canMirror);
    m_comparison->arrange(course, canMirror && m_mirror->isOn());
}

/// The comparison knows more, or somebody wants something else.
void ComparisonDialog::look() {
    const Comparison::State &state = m_comparison->state();
    if (!m_plans.isEmpty() && state.version != m_version)
        dropPlans();
    m_version = state.version;
    m_chips->setCounts(state.differences);
    m_list->refresh();
    tell();
}

void ComparisonDialog::tell() {
    const Comparison::State &state = m_comparison->state();
    const auto countOf = [&](Difference kind) {
        return state.differences.at(static_cast<size_t>(kind));
    };
    if (!m_comparison->problem().isEmpty()) {
        m_list->setMessage(m_comparison->problem());
    } else if (!state.isMatched) {
        m_list->setMessage(tr("Reading… %1").arg(formatFiles(state.files)));
    } else {
        quint64 all = 0;
        for (const quint64 count : state.differences)
            all += count;
        const bool isAlike = all == countOf(Difference::Same);
        m_list->setMessage(!isAlike ? tr("Nothing of what is shown")
                           : m_contents->isOn()
                               ? tr("Both folders are the same")
                               : tr("Both folders are the same, by names, sizes and dates"));
    }

    // One sentence with what will happen, and it is also what the button says.
    const auto sumOf = [&](Wish one, Wish two) {
        const NcTally &a = state.wish(one);
        const NcTally &b = state.wish(two);
        return NcTally{a.lines + b.lines, a.files + b.files, a.bytes + b.bytes};
    };
    const NcTally copied = sumOf(Wish::ToRight, Wish::ToLeft);
    const NcTally deleted = sumOf(Wish::DeleteLeft, Wish::DeleteRight);
    QStringList parts;
    const auto part = [&](const QString &sign, const NcTally &sum) {
        if (sum.lines > 0)
            parts << sign.arg(formatFiles(sum.files), formatSize(sum.bytes));
    };
    part(tr("→ %1, %2"), state.wish(Wish::ToRight));
    part(tr("← %1, %2"), state.wish(Wish::ToLeft));
    part(tr("delete on the left: %1, %2"), state.wish(Wish::DeleteLeft));
    part(tr("delete on the right: %1, %2"), state.wish(Wish::DeleteRight));
    if (state.isMatched && state.isRunning)
        parts.prepend(tr("Reading the contents, %1 %").arg(qRound(state.read * 100)));
    m_summary->setText(parts.isEmpty() ? tr("Nothing will be copied") : parts.join(u"      "_s));

    // Empty folders and links have no files that could be counted.
    const auto numberOf = [](const NcTally &sum) {
        return static_cast<qint64>(sum.files > 0 ? sum.files : sum.lines);
    };
    const auto filesOf = [&](const NcTally &sum) {
        const qint64 number = numberOf(sum);
        return number == 1 ? tr("1 File") : tr("%1 Files").arg(formatCount(number));
    };
    if (!m_isPreparing)
        m_start->setText(
            copied.lines == 0 && deleted.lines == 0 ? tr("Copy")
            : deleted.lines == 0                    ? tr("Copy %1").arg(filesOf(copied))
            : copied.lines == 0
                ? tr("Delete %1").arg(filesOf(deleted))
                : tr("Copy %1, Delete %2").arg(filesOf(copied), formatCount(numberOf(deleted))));
    m_start->setEnabled(!m_isPreparing && !state.isRunning && copied.lines + deleted.lines > 0);

    QString warning;
    if (m_isAgreed)
        warning = tr("This disk has no trash: replaced files are deleted permanently. Press the "
                     "button once more to go on.");
    else if (state.newerLost > 0)
        warning = state.newerLost == 1
                      ? tr("1 newer file will be replaced by an older one.")
                      : tr("%1 newer files will be replaced by older ones.")
                            .arg(formatCount(static_cast<qint64>(state.newerLost)));
    m_warning->setText(warning);
    m_warning->setVisible(!warning.isEmpty());
    place();
}

// ---- From wishes to jobs ----

void ComparisonDialog::dropPlans() {
    for (const Prepared &one : std::as_const(m_plans))
        m_operations.drop(one.plan);
    m_plans.clear();
    m_isPreparing = m_isAgreed = false;
}

/// First plans for both sides. Nothing starts before both of them are possible.
void ComparisonDialog::prepare() {
    if (m_isAgreed) {
        for (const Prepared &one : std::as_const(m_plans))
            m_operations.allowReplacingForGood(one.plan);
        m_isPreparing = true;
        lookAtPlans();
        return;
    }
    dropPlans();
    const auto check = static_cast<Operations::Check>(m_settings.checkCopies);
    for (const Hand hand : {Hand::Right, Hand::Left}) {
        const Wish wish = hand == Hand::Right ? Wish::ToRight : Wish::ToLeft;
        if (m_comparison->state().wish(wish).lines == 0)
            continue;
        QString problem;
        const Operations::PlanId plan = m_comparison->plan(m_operations, hand, check, &problem);
        if (plan == 0) {
            dropPlans();
            tell();
            showProblem(parentWidget(), tr("This is not possible"), problem);
            return;
        }
        m_plans.append({hand, plan});
    }
    m_isPreparing = true;
    tell();
    lookAtPlans();
}

void ComparisonDialog::lookAtPlans() {
    if (!m_isPreparing)
        return;
    const auto fail = [this](const QString &problem) {
        dropPlans();
        tell();
        showProblem(parentWidget(), tr("This is not possible"), problem);
    };
    bool isForGood = false;
    for (const Prepared &one : std::as_const(m_plans)) {
        const auto plan = m_operations.plan(one.plan);
        if (!plan)
            return fail(tr("The plan is lost. Compare once more."));
        if (plan->state == Operations::Plan::State::Counting)
            return;
        if (plan->state == Operations::Plan::State::Failed)
            return fail(plan->failure);
        if (!plan->fits)
            return fail(tr("There is not enough space on the disk."));
        isForGood = isForGood || (plan->conflicts > 0 && !plan->hasTrash);
    }
    if (isForGood && !m_isAgreed) {
        m_isPreparing = false;
        m_isAgreed = true;
        tell();
        return;
    }
    // Somebody has changed files after they were compared.
    for (const Prepared &one : std::as_const(m_plans)) {
        if (m_operations.plan(one.plan)->open == 0)
            continue;
        m_isPreparing = false;
        auto *dialog = ConflictsDialog::forPlan(parentWidget(), m_operations, one.plan,
                                                root(one.to), tr("Continue"));
        connect(dialog, &ConflictsDialog::accepted, this, [this] {
            m_isPreparing = true;
            lookAtPlans();
        });
        connect(dialog, &Dialog::closed, this, [this] {
            // `accepted` comes right after this.
            QTimer::singleShot(0, this, [this] {
                if (!m_isPreparing) {
                    dropPlans();
                    tell();
                }
            });
        });
        dialog->open();
        return;
    }
    go();
}

void ComparisonDialog::go() {
    m_isPreparing = false;
    QList<QByteArray> atOnce;
    for (const Prepared &one : std::exchange(m_plans, {}))
        m_operations.start(one.plan);
    for (const Hand hand : {Hand::Left, Hand::Right}) {
        const QList<QByteArray> unwanted = m_comparison->unwanted(hand);
        if (unwanted.isEmpty())
            continue;
        if (serverRootOf(root(hand)).isEmpty())
            m_operations.trash(unwanted);
        else
            atOnce += unwanted;
    }
    done();
    if (!atOnce.isEmpty())
        emit removeWanted(atOnce);
}

void ComparisonDialog::keyPressEvent(QKeyEvent *event) {
    const bool extend = event->modifiers() & Qt::ShiftModifier;
    switch (latinKey(event)) {
    case Qt::Key_Down:
        m_list->move(1, extend);
        return;
    case Qt::Key_Up:
        m_list->move(-1, extend);
        return;
    case Qt::Key_PageDown:
        m_list->move(m_list->page(), extend);
        return;
    case Qt::Key_PageUp:
        m_list->move(-m_list->page(), extend);
        return;
    case Qt::Key_Home:
        m_list->moveTo(0, extend);
        return;
    case Qt::Key_End:
        m_list->moveTo(std::numeric_limits<qsizetype>::max(), extend);
        return;
    case Qt::Key_A:
        if (event->modifiers() & Qt::ControlModifier)
            m_list->chooseAll();
        return;
    case Qt::Key_Right:
        m_list->wish(Wish::ToRight);
        return;
    case Qt::Key_Left:
        m_list->wish(Wish::ToLeft);
        return;
    case Qt::Key_0:
        m_list->wish(Wish::Nothing);
        return;
    case Qt::Key_Delete:
    case Qt::Key_F8:
        m_list->wishAway();
        return;
    case Qt::Key_Space:
        m_list->wishNext();
        return;
    default:
        Dialog::keyPressEvent(event);
    }
}
