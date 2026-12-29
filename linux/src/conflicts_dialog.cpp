#include "conflicts_dialog.h"

#include "format.h"
#include "latin_key.h"
#include "menu.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;
using Answer = Operations::Answer;
using Relation = Operations::Relation;

namespace {

constexpr int lineHeight = 62;
constexpr int chipWidth = 116;
constexpr int listHeight = 380;

QString relationText(const Operations::Conflict &conflict) {
    const auto text = [](const char *source) {
        return QCoreApplication::translate("Conflicts", source);
    };
    if (conflict.contents == Operations::Contents::Comparing)
        return text("comparing contents…");
    if (conflict.contents == Operations::Contents::Same)
        return text("contents are identical");
    if (conflict.contents == Operations::Contents::Different)
        return text("contents differ");
    if (conflict.contents == Operations::Contents::Unreadable)
        return text("cannot be compared");
    switch (conflict.relation) {
    case Relation::Identical:
        return text("same size and date");
    case Relation::SourceNewer:
        return text("source is newer");
    case Relation::SourceOlder:
        return text("source is older");
    case Relation::DifferentSameTime:
        return text("same date, different size");
    case Relation::FolderOverFile:
        return text("a folder would replace a file");
    case Relation::FileOverFolder:
        return text("a file would replace a folder");
    case Relation::BothFolders:
        if (conflict.answer == Answer::ReplaceWhole)
            return conflict.vanishing
                       ? text("%1 files that exist only there will go to the trash")
                             .arg(formatCount(static_cast<qint64>(*conflict.vanishing)))
                       : text("counting files that will go to the trash…");
        return text("both are folders");
    case Relation::SameItem:
        return text("this is the same file");
    }
    return {};
}

} // namespace

QString answerText(Answer answer) {
    const auto text = [](const char *source) {
        return QCoreApplication::translate("Conflicts", source);
    };
    switch (answer) {
    case Answer::None:
        return text("Choose…");
    case Answer::Skip:
        return text("Skip");
    case Answer::Replace:
        return text("Replace");
    case Answer::KeepBoth:
        return text("Keep Both");
    case Answer::Merge:
        return text("Merge");
    case Answer::ReplaceWhole:
        return text("Replace Folder");
    }
    return {};
}

// ---- ConflictList ----

ConflictList::ConflictList(const QByteArray &destination, QWidget *parent)
    : QAbstractScrollArea(parent), m_destination(destination) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
}

void ConflictList::setConflicts(QList<Operations::Conflict> conflicts) {
    m_conflicts = std::move(conflicts);
    rebuild();
}

void ConflictList::replace(qsizetype index, const Operations::Conflict &conflict) {
    if (index < 0 || index >= m_conflicts.size())
        return;
    m_conflicts[index] = conflict;
    viewport()->update();
}

void ConflictList::setOnlyOpen(bool only) {
    m_onlyOpen = only;
    rebuild();
}

int ConflictList::openCount() const {
    return static_cast<int>(
        std::count_if(m_conflicts.cbegin(), m_conflicts.cend(),
                      [](const auto &one) { return one.answer == Answer::None; }));
}

void ConflictList::rebuild() {
    m_shown.clear();
    for (qsizetype i = 0; i < m_conflicts.size(); ++i)
        if (!m_onlyOpen || m_conflicts.at(i).answer == Answer::None)
            m_shown.append(i);
    m_current = qBound(0, m_current, qMax(0, static_cast<int>(m_shown.size()) - 1));
    updateScrollBar();
    viewport()->update();
    emit currentChanged();
}

void ConflictList::updateScrollBar() {
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(lineHeight));
    verticalScrollBar()->setRange(
        0, qMax(0, static_cast<int>(m_shown.size()) * px(lineHeight) - viewport()->height()));
}

void ConflictList::resizeEvent(QResizeEvent *) {
    updateScrollBar();
}

QList<qsizetype> ConflictList::visible() const {
    const int first = verticalScrollBar()->value() / px(lineHeight);
    const int count = viewport()->height() / px(lineHeight) + 2;
    return m_shown.sliced(qMin<qsizetype>(first, m_shown.size()),
                          qMax<qsizetype>(0, qMin<qsizetype>(count, m_shown.size() - first)));
}

QRect ConflictList::chipRect(int line) const {
    const int top = line * px(lineHeight) - verticalScrollBar()->value();
    return {viewport()->width() - px(chipWidth + 24), top + px(16), px(chipWidth), px(30)};
}

void ConflictList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_shown.isEmpty()) {
        painter.setFont(uiFont(14));
        painter.setPen(colors.second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter, tr("All answered"));
        return;
    }
    const int first =
        qMax(0, (event->rect().top() + verticalScrollBar()->value()) / px(lineHeight));
    for (int line = first; line < m_shown.size(); ++line) {
        const QRect where(0, line * px(lineHeight) - verticalScrollBar()->value(),
                          viewport()->width(), px(lineHeight));
        if (where.top() > event->rect().bottom())
            break;
        const Operations::Conflict &conflict = m_conflicts.at(m_shown.at(line));
        const bool current = line == m_current;
        painter.setPen(current ? QPen(colors.accent, 1.5) : QPen(Qt::NoPen));
        painter.setBrush(current ? withAlpha(colors.accent, 0.12)
                                 : colors.tint(line % 2 == 0 ? 0.04 : 0.0));
        painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -px(14), -1), px(9), px(9));

        const bool folder = conflict.from.folder;
        QByteArray name = conflict.target;
        if (name.startsWith(joined(m_destination, {}) + (m_destination.endsWith('/') ? "" : "/")))
            name = name.sliced(m_destination.size() + (m_destination.endsWith('/') ? 0 : 1));
        const int left = px(46);
        const int right = chipRect(line).left() - px(14);
        drawIcon(painter, QRect(px(12), where.top(), px(24), where.height()),
                 folder ? Icon::Folder : iconForName(readable(nameOf(name))), pxf(20),
                 folder ? colors.accent : colors.icon);
        painter.setFont(uiFont(14, Weight::Medium));
        painter.setPen(colors.text);
        const QString why = relationText(conflict);
        const int whyWidth = QFontMetrics(uiFont(12)).horizontalAdvance(why);
        const int nameRoom = qMax(px(100), right - left - whyWidth - px(12));
        const QString shownName =
            painter.fontMetrics().elidedText(readable(name), Qt::ElideMiddle, nameRoom);
        painter.drawText(QRect(left, where.top() + px(8), nameRoom + 2, px(20)), Qt::AlignVCenter,
                         shownName);
        const int nameEnd = left + painter.fontMetrics().horizontalAdvance(shownName) + px(10);
        painter.setFont(uiFont(12));
        const bool careful = conflict.relation == Relation::SourceOlder ||
                             conflict.relation == Relation::FileOverFolder ||
                             conflict.relation == Relation::FolderOverFile ||
                             conflict.answer == Answer::ReplaceWhole;
        painter.setPen(careful ? colors.warning : colors.second);
        painter.drawText(QRect(nameEnd, where.top() + px(8), right - nameEnd, px(20)),
                         Qt::AlignVCenter, why);

        // The two sides, the larger size and the later date a little stronger.
        int at = left;
        const auto part = [&](const QString &text, bool strong) {
            painter.setFont(uiFont(12, strong ? Weight::Bold : Weight::Normal));
            painter.setPen(strong ? colors.text : colors.second);
            painter.drawText(QRect(at, where.top() + px(32), right - at, px(18)), Qt::AlignVCenter,
                             text);
            at += painter.fontMetrics().horizontalAdvance(text);
        };
        const auto side = [&](const Operations::Side &one, const Operations::Side &two) {
            if (!one.folder) {
                part(formatSize(one.size), !two.folder && one.size > two.size);
                part(u"  "_s, false);
            }
            part(formatDate(one.modified), one.modified > two.modified);
        };
        part(tr("source: "), false);
        side(conflict.from, conflict.to);
        part(tr("      destination: "), false);
        side(conflict.to, conflict.from);

        const QRect chip = chipRect(line);
        QColor ground = colors.tint(0.10);
        QColor ink = colors.text;
        if (conflict.answer == Answer::None) {
            ground = colors.warning;
            ink = colors.dark ? QColor(0x20, 0x18, 0x00) : QColor(Qt::white);
        } else if (conflict.answer == Answer::Replace || conflict.answer == Answer::ReplaceWhole) {
            ground = withAlpha(colors.danger, 0.22);
        } else if (conflict.answer != Answer::Skip) {
            ground = withAlpha(colors.accent, 0.25);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(ground);
        painter.drawRoundedRect(chip, px(8), px(8));
        painter.setFont(uiFont(13, Weight::Medium));
        painter.setPen(ink);
        painter.drawText(chip, Qt::AlignCenter, answerText(conflict.answer));
    }
}

void ConflictList::move(int by) {
    if (m_shown.isEmpty())
        return;
    m_current = qBound(0, m_current + by, static_cast<int>(m_shown.size()) - 1);
    QScrollBar *bar = verticalScrollBar();
    const int top = m_current * px(lineHeight);
    if (top < bar->value())
        bar->setValue(top);
    else if (top + px(lineHeight) > bar->value() + viewport()->height())
        bar->setValue(top + px(lineHeight) - viewport()->height());
    viewport()->update();
    emit currentChanged();
}

void ConflictList::give(qsizetype index, Answer answer) {
    Operations::Conflict &conflict = m_conflicts[index];
    if (!conflict.fits(answer) || conflict.answer == answer)
        return;
    conflict.answer = answer;
    emit answered(index, answer);
}

void ConflictList::answerCurrent(Answer answer) {
    const qsizetype index = current();
    if (index < 0)
        return;
    const bool fits = m_conflicts.at(index).fits(answer);
    give(index, answer);
    if (m_onlyOpen)
        rebuild();
    else if (fits)
        move(1);
}

void ConflictList::answerShown(Answer answer) {
    for (const qsizetype index : std::as_const(m_shown)) {
        const bool folders = m_conflicts.at(index).relation == Relation::BothFolders;
        // "Replace" for all is about files. Folders are merged, so that nothing vanishes unseen.
        give(index, folders && answer == Answer::Replace ? Answer::Merge : answer);
    }
    rebuild();
}

void ConflictList::answerNewer() {
    for (const qsizetype index : std::as_const(m_shown)) {
        const Relation relation = m_conflicts.at(index).relation;
        if (relation == Relation::SourceNewer)
            give(index, Answer::Replace);
        else if (relation == Relation::SourceOlder || relation == Relation::Identical)
            give(index, Answer::Skip);
        else if (relation == Relation::BothFolders)
            give(index, Answer::Merge);
    }
    rebuild();
}

void ConflictList::showAnswers(qsizetype index, const QPoint &globalPosition) {
    const Operations::Conflict &conflict = m_conflicts.at(index);
    auto *menu = new Menu(this);
    for (const Answer answer :
         {Answer::Skip, Answer::Replace, Answer::KeepBoth, Answer::Merge, Answer::ReplaceWhole}) {
        if (!conflict.fits(answer))
            continue;
        QAction *action = menu->addEntry(answerText(answer), Icon::None, [this, index, answer] {
            give(index, answer);
            m_onlyOpen ? rebuild() : viewport()->update();
        });
        action->setCheckable(true);
        action->setChecked(conflict.answer == answer);
        if (answer == Answer::ReplaceWhole)
            Menu::setDanger(action);
    }
    if (!conflict.from.folder && !conflict.to.folder) {
        menu->addSeparator();
        menu->addEntry(tr("Compare Contents"), Icon::Search,
                       [this, index] { emit compareWanted(index); });
    }
    menu->openAt(globalPosition);
}

void ConflictList::mousePressEvent(QMouseEvent *event) {
    const QPoint position = event->position().toPoint();
    const int line = (position.y() + verticalScrollBar()->value()) / px(lineHeight);
    if (line >= m_shown.size())
        return;
    m_current = line;
    viewport()->update();
    emit currentChanged();
    if (event->button() == Qt::LeftButton && chipRect(line).contains(position))
        showAnswers(m_shown.at(line),
                    viewport()->mapToGlobal(chipRect(line).bottomLeft() + QPoint(0, px(4))));
}

void ConflictList::contextMenuEvent(QContextMenuEvent *event) {
    const int line = (event->pos().y() + verticalScrollBar()->value()) / px(lineHeight);
    if (line < m_shown.size())
        showAnswers(m_shown.at(line), event->globalPos());
}

// ---- ConflictsDialog ----

ConflictsDialog *ConflictsDialog::forPlan(QWidget *window, Operations &operations,
                                          Operations::PlanId plan, const QByteArray &destination,
                                          const QString &button) {
    auto *dialog = new ConflictsDialog(window, operations, destination, button);
    dialog->m_plan = plan;
    dialog->load();
    return dialog;
}

ConflictsDialog *ConflictsDialog::forJob(QWidget *window, Operations &operations,
                                         Operations::JobId job) {
    const Operations::Job *found = operations.job(job);
    auto *dialog = new ConflictsDialog(window, operations, found ? found->folder : QByteArray(),
                                       tr("Continue"));
    dialog->m_job = job;
    dialog->load();
    return dialog;
}

ConflictsDialog::ConflictsDialog(QWidget *window, Operations &operations,
                                 const QByteArray &destination, const QString &button)
    : Dialog(window, tr("These names are already taken"), 780), m_operations(operations),
      m_list(new ConflictList(destination)), m_filter(new Choice({tr("All"), tr("Unanswered")}, 0)),
      m_count(new Label({}, 13, Weight::Normal, Ink::Second)),
      m_noTrash(new Label(tr("This disk has no trash: replaced files are deleted permanently."), 13,
                          Weight::Medium, Ink::Warning)) {
    auto *top = new QHBoxLayout;
    top->addWidget(m_count, 1);
    top->addWidget(m_filter);
    body()->addLayout(top);
    m_list->setFixedHeight(qMin(px(listHeight), window->height() - px(260)));
    body()->addWidget(m_list);

    auto *all = new QHBoxLayout;
    all->setSpacing(px(6));
    all->addWidget(new Label(tr("Apply to all:"), 13, Weight::Normal, Ink::Second));
    const auto button3 = [&](const QString &text, std::function<void()> run) {
        auto *one = new Button(text);
        connect(one, &Button::clicked, this, std::move(run));
        all->addWidget(one);
    };
    button3(tr("Skip"), [this] { m_list->answerShown(Answer::Skip); });
    button3(tr("Replace"), [this] { m_list->answerShown(Answer::Replace); });
    button3(tr("Replace Older"), [this] { m_list->answerNewer(); });
    button3(tr("Keep Both"), [this] { m_list->answerShown(Answer::KeepBoth); });
    all->addStretch(1);
    body()->addLayout(all);
    m_noTrash->setWordWrap(true);
    m_noTrash->hide();
    body()->addWidget(m_noTrash);
    addBesideButtons(new Label(
        tr("S skip   R replace   B keep both   M merge   = compare   ·   with Shift for all"), 12,
        Weight::Normal, Ink::Quiet));

    addButton(tr("Back"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(button, Button::Kind::Main, [this] {
        // The person has read the warning above the buttons.
        if (m_plan != 0 && !m_noTrash->isHidden())
            m_operations.allowReplacingForGood(m_plan);
        done();
        emit accepted();
    });
    connect(m_filter, &Choice::chosen, m_list,
            [this](int index) { m_list->setOnlyOpen(index == 1); });
    connect(m_list, &ConflictList::answered, this, [this](qsizetype index, Answer answer) {
        if (m_plan != 0)
            m_operations.answer(m_plan, static_cast<size_t>(index), answer);
        else
            m_operations.answer(m_job, m_list->conflicts().at(index).question, answer);
        updateState();
    });
    connect(m_list, &ConflictList::compareWanted, this, [this](qsizetype index) {
        if (m_plan != 0)
            m_operations.compareContents(m_plan, static_cast<size_t>(index));
    });
    connect(&operations, &Operations::changed, this, &ConflictsDialog::look);
}

void ConflictsDialog::load() {
    QList<Operations::Conflict> all;
    if (m_plan != 0) {
        const auto plan = m_operations.plan(m_plan);
        const size_t count = plan ? plan->conflicts : 0;
        m_noTrash->setVisible(plan && !plan->hasTrash);
        while (static_cast<size_t>(all.size()) < count) {
            const auto part = m_operations.conflicts(m_plan, static_cast<size_t>(all.size()), 1000);
            if (part.isEmpty())
                break;
            all += part;
        }
    } else if (const Operations::Job *job = m_operations.job(m_job)) {
        all = job->questions;
    }
    m_list->setConflicts(std::move(all));
    if (m_list->openCount() > 0 && m_list->openCount() < m_list->conflicts().size()) {
        m_filter->setCurrent(1);
        m_list->setOnlyOpen(true);
    }
    updateState();
}

/// Comparing and counting go on in the background; only what can be seen is asked for again.
void ConflictsDialog::look() {
    if (m_plan == 0)
        return;
    for (const qsizetype index : m_list->visible()) {
        const auto now = m_operations.conflicts(m_plan, static_cast<size_t>(index), 1);
        if (!now.isEmpty())
            m_list->replace(index, now.constFirst());
    }
}

void ConflictsDialog::updateState() {
    const int open = m_list->openCount();
    const auto all = static_cast<qint64>(m_list->conflicts().size());
    m_count->setText(open == 0
                         ? tr("%1 names, all answered").arg(formatCount(all))
                         : tr("%1 names, %2 unanswered").arg(formatCount(all), formatCount(open)));
    // A job goes on by itself as soon as it has all answers, and may go on with some of them.
    m_go->setEnabled(open == 0 || m_job != 0);
}

void ConflictsDialog::keyPressEvent(QKeyEvent *event) {
    const bool all = event->modifiers() & Qt::ShiftModifier;
    const auto give = [&](Answer answer) {
        all ? m_list->answerShown(answer) : m_list->answerCurrent(answer);
    };
    switch (latinKey(event)) {
    case Qt::Key_Down:
        m_list->move(1);
        return;
    case Qt::Key_Up:
        m_list->move(-1);
        return;
    case Qt::Key_PageDown:
        m_list->move(6);
        return;
    case Qt::Key_PageUp:
        m_list->move(-6);
        return;
    case Qt::Key_S:
        give(Answer::Skip);
        return;
    case Qt::Key_R:
        give(Answer::Replace);
        return;
    case Qt::Key_B:
        give(Answer::KeepBoth);
        return;
    case Qt::Key_M:
        give(Answer::Merge);
        return;
    case Qt::Key_Equal:
        if (m_plan != 0 && m_list->current() >= 0)
            m_operations.compareContents(m_plan, static_cast<size_t>(m_list->current()));
        return;
    default:
        Dialog::keyPressEvent(event);
    }
}
