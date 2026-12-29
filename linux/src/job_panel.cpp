#include "job_panel.h"

#include "format.h"
#include "icons.h"
#include "latin_key.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {

constexpr int barHeight = 40;
constexpr int panelWidth = 520;
constexpr qsizetype failuresShown = 200;

QColor colorOf(const Operations::Job &job) {
    const Colors &colors = Theme::the().colors();
    switch (job.state) {
    case Operations::JobState::NeedsAnswer:
    case Operations::JobState::Interrupted:
    case Operations::JobState::Away:
        return colors.warning;
    case Operations::JobState::DoneWithFailures:
        return colors.danger;
    case Operations::JobState::Paused:
    case Operations::JobState::Waiting:
    case Operations::JobState::Cancelled:
        return colors.tint(0.35);
    case Operations::JobState::Done:
        return colors.good;
    default:
        return colors.accent;
    }
}

Icon iconOf(const Operations::Job &job) {
    using Kind = Operations::JobKind;
    if (job.state == Operations::JobState::DoneWithFailures ||
        job.state == Operations::JobState::NeedsAnswer ||
        job.state == Operations::JobState::Interrupted || job.state == Operations::JobState::Away)
        return Icon::Alert;
    if (job.state == Operations::JobState::Done)
        return Icon::CheckCircle;
    switch (job.kind) {
    case Kind::Copy:
        return Icon::Copy;
    case Kind::Move:
        return Icon::Move;
    case Kind::Trash:
    case Kind::Delete:
        return Icon::Trash;
    case Kind::Unpack:
    case Kind::Pack:
        return Icon::Archive;
    case Kind::Mode:
        return Icon::Lock;
    case Kind::Undo:
        return Icon::Undo;
    case Kind::Redo:
        return Icon::Redo;
    default:
        return Icon::Pencil;
    }
}

void drawProgress(QPainter &painter, const QRectF &where, const Operations::Job &job) {
    const Colors &colors = Theme::the().colors();
    const double radius = where.height() / 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(colors.tint(0.13));
    painter.drawRoundedRect(where, radius, radius);
    const auto share = job.share();
    if (!share || *share <= 0)
        return;
    QPainterPath shape;
    shape.addRoundedRect(where, radius, radius);
    painter.save();
    painter.setClipPath(shape);
    painter.fillRect(
        QRectF(where.topLeft(), QSizeF(where.width() * qMin(1.0, *share), where.height())),
        colorOf(job));
    painter.restore();
}

/// Something in an archive that could not be read without a password.
QByteArray lockedPath(const Operations::Job &job) {
    for (const Operations::Failure &failure : job.failures)
        if (failure.kind == Operations::Failure::Kind::Locked)
            return failure.path;
    return {};
}

/// The way of a job as a field that fills up, with the speed that it had at each place as its upper
/// edge.
void drawSpeeds(QPainter &painter, const QRectF &where, const Operations::Job &job,
                const QList<quint64> &speeds) {
    const Colors &colors = Theme::the().colors();
    QPainterPath shape;
    shape.addRoundedRect(where, pxf(6), pxf(6));
    painter.save();
    painter.setClipPath(shape);
    painter.fillRect(where, colors.tint(0.07));
    const double done = where.width() * qBound(0.0, job.share().value_or(0), 1.0);
    const QColor color = colorOf(job);
    painter.fillRect(QRectF(where.topLeft(), QSizeF(done, where.height())), withAlpha(color, 0.16));
    if (speeds.isEmpty()) {
        painter.restore();
        return;
    }
    const quint64 best = *std::max_element(speeds.cbegin(), speeds.cend());
    const auto height = [&](quint64 speed) {
        return where.height() * 0.86 * static_cast<double>(speed) / static_cast<double>(best);
    };
    QPainterPath line;
    double last = 0;
    for (qsizetype i = 0; i < speeds.size(); ++i) {
        if (speeds.at(i) == 0)
            continue;
        const double x = where.left() + qMin(done, where.width() * static_cast<double>(i) / 99);
        last = where.bottom() - height(speeds.at(i));
        if (line.isEmpty())
            line.moveTo(where.left(), last);
        line.lineTo(x, last);
    }
    line.lineTo(where.left() + done, last);
    QPainterPath field = line;
    field.lineTo(where.left() + done, where.bottom());
    field.lineTo(where.bottomLeft());
    field.closeSubpath();
    painter.fillPath(field, withAlpha(color, 0.30));
    painter.setPen(QPen(color, pxf(1.5)));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(line);
    painter.restore();
}

bool canPause(const Operations::Job &job) {
    return !job.isOver() && job.state != Operations::JobState::Interrupted &&
           job.state != Operations::JobState::Away;
}

bool isSmall(const Operations::Job &job) {
    using Kind = Operations::JobKind;
    return job.kind == Kind::Rename || job.kind == Kind::MakeFolder || job.kind == Kind::MakeFile ||
           job.kind == Kind::WriteFile;
}

} // namespace

// ---- JobBar ----

JobBar::JobBar(Operations &operations, QWidget *parent)
    : QWidget(parent), m_operations(operations) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    connect(&operations, &Operations::changed, this, &JobBar::refresh);
    connect(&Theme::the(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

QSize JobBar::sizeHint() const {
    return {px(400), px(barHeight)};
}

/// Shows what needs the person most: a question, then something that did not work, then what runs.
void JobBar::refresh() {
    const auto weight = [](const Operations::Job &job) {
        using State = Operations::JobState;
        switch (job.state) {
        case State::NeedsAnswer:
            return 6;
        case State::Interrupted:
        case State::Away:
            return 5;
        case State::Running:
        case State::Finishing:
            return isSmall(job) ? 0 : 4;
        case State::Paused:
            return 3;
        case State::Waiting:
            return isSmall(job) ? 0 : 2;
        case State::DoneWithFailures:
            return 1;
        default:
            return 0;
        }
    };
    quint64 best = 0;
    int bestWeight = 0;
    int others = 0;
    for (const Operations::Job &job : m_operations.jobs()) {
        const int now = weight(job);
        others += now > 0;
        if (now > bestWeight) {
            best = job.id;
            bestWeight = now;
        }
    }
    const bool before = isUseful();
    m_job = best;
    m_others = qMax(0, others - 1);
    if (before != isUseful())
        emit usefulChanged();
    update();
}

QRect JobBar::partRect(Part part) const {
    const int side = px(28);
    const int top = (height() - side) / 2;
    if (part == Part::Cancel)
        return {width() - px(10) - side, top, side, side};
    if (part == Part::Pause)
        return {width() - px(14) - 2 * side, top, side, side};
    return part == Part::Bar ? rect() : QRect();
}

JobBar::Part JobBar::partAt(const QPoint &position) const {
    const Operations::Job *job = m_operations.job(m_job);
    if (job && partRect(Part::Cancel).contains(position))
        return Part::Cancel;
    if (job && canPause(*job) && partRect(Part::Pause).contains(position))
        return Part::Pause;
    return Part::Bar;
}

void JobBar::paintEvent(QPaintEvent *) {
    const Operations::Job *job = m_operations.job(m_job);
    if (!job)
        return;
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(m_hovered == Part::Bar ? mixed(colors.side, colors.text, 0.04) : colors.side);
    painter.setPen(QPen(colors.tint(0.12), 1));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(10), px(10));

    drawIcon(painter, QRect(px(10), 0, px(24), height()), iconOf(*job), pxf(18), colorOf(*job));
    int left = px(42);
    painter.setFont(uiFont(13, Weight::Medium));
    painter.setPen(colors.text);
    const QString title =
        painter.fontMetrics().elidedText(describe(*job), Qt::ElideMiddle, width() / 3);
    painter.drawText(QRect(left, 0, width() / 3 + px(4), height()), Qt::AlignVCenter, title);
    left += painter.fontMetrics().horizontalAdvance(title) + px(16);

    int right = partRect(Part::Pause).left() - px(12);
    painter.setFont(uiFont(12));
    if (m_others > 0) {
        const QString more = tr("%1 more").arg(m_others);
        painter.setPen(colors.second);
        painter.drawText(QRect(0, 0, right, height()), Qt::AlignVCenter | Qt::AlignRight, more);
        right -= painter.fontMetrics().horizontalAdvance(more) + px(16);
    }
    const QString facts = progressText(*job);
    const int wanted = painter.fontMetrics().horizontalAdvance(facts);
    if (right - left > px(80)) {
        const bool bar = !job->isOver() && right - left > wanted + px(120);
        painter.setPen(job->state == Operations::JobState::DoneWithFailures ? colors.danger
                                                                            : colors.second);
        painter.drawText(
            QRect(bar ? right - wanted - 2 : left, 0, bar ? wanted + 2 : right - left, height()),
            Qt::AlignVCenter,
            painter.fontMetrics().elidedText(facts, Qt::ElideRight, right - left + 2));
        if (bar)
            drawProgress(
                painter,
                QRectF(left, height() / 2.0 - pxf(3), right - left - wanted - px(16), pxf(6)),
                *job);
    }

    const auto button = [&](Part part, Icon icon) {
        const QRect where = partRect(part);
        if (m_hovered == part) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(part == Part::Cancel && !job->isOver() ? colors.danger
                                                                    : colors.tint(0.12));
            painter.drawEllipse(where);
        }
        drawIcon(painter, where, icon, pxf(15),
                 m_hovered == part && part == Part::Cancel && !job->isOver() ? QColor(Qt::white)
                                                                             : colors.icon);
    };
    if (canPause(*job))
        button(Part::Pause, job->state == Operations::JobState::Paused ? Icon::Play : Icon::Pause);
    button(Part::Cancel, Icon::X);
}

void JobBar::mousePressEvent(QMouseEvent *event) {
    const Operations::Job *job = m_operations.job(m_job);
    if (event->button() != Qt::LeftButton || !job)
        return;
    switch (partAt(event->position().toPoint())) {
    case Part::Pause:
        job->state == Operations::JobState::Paused ? m_operations.resume(m_job)
                                                   : m_operations.pause(m_job);
        break;
    case Part::Cancel:
        // What was interrupted by a crash waits for a decision, which is made in the list.
        if (job->state == Operations::JobState::Interrupted)
            emit clicked();
        else if (job->isOver())
            m_operations.dismiss(m_job);
        else
            m_operations.cancel(m_job);
        break;
    default:
        if (job->state == Operations::JobState::NeedsAnswer)
            emit answerWanted(m_job);
        else
            emit clicked();
    }
}

void JobBar::mouseMoveEvent(QMouseEvent *event) {
    m_hovered = partAt(event->position().toPoint());
    update();
}

void JobBar::leaveEvent(QEvent *) {
    m_hovered = Part::None;
    update();
}

// ---- JobList ----

JobList::JobList(Operations &operations, QWidget *parent)
    : QAbstractScrollArea(parent), m_operations(operations) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    connect(&operations, &Operations::changed, this, &JobList::refresh);
    connect(&Theme::the(), &Theme::changed, this, &JobList::refresh);
}

int JobList::wantedHeight() const {
    return qMax(px(90), m_height);
}

void JobList::refresh() {
    build();
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(px(40));
    verticalScrollBar()->setRange(0, qMax(0, m_height - viewport()->height()));
    viewport()->update();
}

void JobList::resizeEvent(QResizeEvent *) {
    refresh();
}

void JobList::build() {
    using State = Operations::JobState;
    m_cards.clear();
    int top = px(6);
    const QList<Operations::Job> &jobs = m_operations.jobs();
    for (auto it = jobs.crbegin(); it != jobs.crend(); ++it) {
        const Operations::Job &job = *it;
        // Small things that went well need no line here; Ctrl+Z knows them.
        if (isSmall(job) && job.state == State::Done)
            continue;
        Card card;
        card.job = job;
        card.unfolded = m_unfolded.contains(job.id);
        const bool running = !job.isOver();
        card.speeds = m_operations.speeds(job.id);
        // The field for the speed is there from the start, so that the buttons stay where they are.
        card.field =
            !isSmall(job) && !job.counting &&
            (job.isAtWork() || job.state == State::Paused || job.state == State::NeedsAnswer);
        int height = px(!running ? 44 : card.field ? 96 : 62);

        QList<Spot> spots;
        const auto add = [&](Action action, const QString &text, bool main = false) {
            spots.append({action, job.id, {}, text, main});
        };
        if (job.state == State::NeedsAnswer)
            add(Action::Answer, tr("Answer…"), true);
        if (job.state == State::Interrupted) {
            add(Action::Resume, tr("Resume"), true);
            add(Action::Cancel, tr("Clean Up"));
        } else if (job.state == State::Paused) {
            add(Action::Resume, tr("Resume"), true);
        } else if (job.state == State::Away) {
            add(Action::Resume, tr("Try Now"), true);
        } else if (job.state == State::Waiting) {
            add(Action::StartNow, tr("Start Now"));
        } else if (job.state == State::Running && !isSmall(job)) {
            add(Action::Pause, tr("Pause"));
        }
        if (running && job.state != State::Interrupted)
            add(Action::Cancel, tr("Stop"));
        const bool noTrash = std::any_of(
            job.failures.cbegin(), job.failures.cend(), [](const Operations::Failure &failure) {
                return failure.kind == Operations::Failure::Kind::NoTrash;
            });
        if (noTrash && job.kind == Operations::JobKind::Trash && job.isOver())
            add(Action::Remove, tr("Delete Permanently…"), true);
        else if (job.canRetry)
            add(Action::Retry,
                lockedPath(job).isEmpty() ? tr("Retry Failed") : tr("Enter Password…"), true);
        if (job.failureCount > 0 || !job.notes.isEmpty())
            add(Action::Unfold, card.unfolded ? tr("Hide Report") : tr("Report"));
        if (!job.folder.isEmpty() && job.isOver() && job.kind != Operations::JobKind::Trash &&
            job.kind != Operations::JobKind::Delete)
            add(Action::Open, tr("Show"));
        if (job.isOver())
            add(Action::Dismiss, tr("Remove from List"));

        const QFontMetrics metrics(uiFont(12, Weight::Medium));
        int left = px(48);
        for (Spot &spot : spots) {
            const int width = metrics.horizontalAdvance(spot.text) + px(20);
            spot.where = QRect(left, top + height, width, px(26));
            left += width + px(6);
        }
        card.spots = spots;
        if (!spots.isEmpty())
            height += px(34);
        if (card.unfolded)
            height +=
                static_cast<int>(qMin(job.failures.size(), failuresShown) + job.notes.size()) *
                    px(36) +
                px(6);
        height += px(6);
        card.where = QRect(px(8), top, viewport()->width() - px(16), height);
        top += height + px(6);
        m_cards.append(card);
    }
    m_height = m_cards.isEmpty() ? px(90) : top;
}

const JobList::Spot *JobList::spotAt(const QPoint &position) const {
    const QPoint inside = position + QPoint(0, verticalScrollBar()->value());
    for (const Card &card : m_cards)
        for (const Spot &spot : card.spots)
            if (spot.where.contains(inside))
                return &spot;
    return nullptr;
}

void JobList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_cards.isEmpty()) {
        painter.setFont(uiFont(14));
        painter.setPen(colors.second);
        painter.drawText(viewport()->rect(), Qt::AlignCenter, tr("No jobs"));
        return;
    }
    const int offset = verticalScrollBar()->value();
    painter.translate(0, -offset);
    const QRect seen = event->rect().translated(0, offset);
    for (const Card &card : std::as_const(m_cards)) {
        if (!card.where.intersects(seen))
            continue;
        const Operations::Job &job = card.job;
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.05));
        painter.drawRoundedRect(card.where, px(10), px(10));
        const int left = px(48);
        const int right = card.where.right() - px(14);
        drawIcon(painter, QRect(px(18), card.where.top() + px(8), px(22), px(22)), iconOf(job),
                 pxf(19), colorOf(job));
        painter.setFont(uiFont(14, Weight::Medium));
        painter.setPen(colors.text);
        painter.drawText(
            QRect(left, card.where.top() + px(5), right - left, px(20)), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(describe(job), Qt::ElideMiddle, right - left));
        painter.setFont(uiFont(12));
        painter.setPen(job.state == Operations::JobState::DoneWithFailures ? colors.danger
                                                                           : colors.second);
        painter.drawText(
            QRect(left, card.where.top() + px(24), right - left, px(18)), Qt::AlignVCenter,
            painter.fontMetrics().elidedText(progressText(job), Qt::ElideRight, right - left));
        const QRectF way(left, card.where.top() + px(48), right - left, pxf(6));
        if (card.field)
            drawSpeeds(painter, way.adjusted(0, 0, 0, pxf(34)), job, card.speeds);
        else if (!job.isOver())
            drawProgress(painter, way, job);

        for (const Spot &spot : card.spots) {
            const bool over = spot.where.contains(m_pointer + QPoint(0, offset));
            painter.setPen(Qt::NoPen);
            painter.setBrush(spot.main ? mixed(colors.accent, colors.onAccent, over ? 0.12 : 0)
                                       : colors.tint(over ? 0.18 : 0.10));
            painter.drawRoundedRect(spot.where, px(7), px(7));
            painter.setFont(uiFont(12, Weight::Medium));
            painter.setPen(spot.main ? colors.onAccent : colors.text);
            painter.drawText(spot.where, Qt::AlignCenter, spot.text);
        }
        if (!card.unfolded)
            continue;
        int top =
            card.where.bottom() - px(8) -
            static_cast<int>(qMin(job.failures.size(), failuresShown) + job.notes.size()) * px(36);
        const auto line = [&](const QString &name, const QString &why, const QColor &color) {
            painter.setFont(uiFont(13, Weight::Medium));
            painter.setPen(colors.text);
            painter.drawText(QRect(left, top, right - left, px(18)), Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(name, Qt::ElideMiddle, right - left));
            painter.setFont(uiFont(12));
            painter.setPen(color);
            painter.drawText(QRect(left, top + px(16), right - left, px(16)), Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(why, Qt::ElideRight, right - left));
            top += px(36);
        };
        for (const Operations::Failure &failure :
             job.failures.first(qMin(job.failures.size(), failuresShown)))
            line(readableShort(failure.path), failure.reason, colors.danger);
        for (const QString &note : job.notes)
            line(note.section(u'\n', 0, 0), note.section(u'\n', 1), colors.second);
    }
}

bool JobList::viewportEvent(QEvent *event) {
    if (event->type() == QEvent::Leave) {
        m_pointer = {-1, -1};
        viewport()->update();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void JobList::mouseMoveEvent(QMouseEvent *event) {
    m_pointer = event->position().toPoint();
    viewport()->update();
}

void JobList::mouseReleaseEvent(QMouseEvent *event) {
    if (const Spot *spot = spotAt(event->position().toPoint()))
        run(Spot(*spot));
}

void JobList::run(const Spot &spot) {
    const Operations::Job *job = m_operations.job(spot.job);
    if (!job)
        return;
    switch (spot.action) {
    case Action::Pause:
        m_operations.pause(spot.job);
        break;
    case Action::Resume:
        m_operations.resume(spot.job);
        break;
    case Action::Cancel:
        m_operations.cancel(spot.job);
        break;
    case Action::StartNow:
        m_operations.startNow(spot.job);
        break;
    case Action::Retry:
        if (const QByteArray locked = lockedPath(*job); !locked.isEmpty())
            emit unlockWanted(spot.job, locked);
        else
            m_operations.retryFailed(spot.job);
        break;
    case Action::Answer:
        emit answerWanted(spot.job);
        break;
    case Action::Remove:
        emit removeWanted(job->failedSources);
        break;
    case Action::Open: {
        const QByteArray file = job->created.isEmpty() ? QByteArray() : job->created.constFirst();
        emit folderWanted(job->folder, file);
        break;
    }
    case Action::Unfold:
        if (!m_unfolded.remove(spot.job))
            m_unfolded.insert(spot.job);
        refresh();
        break;
    case Action::Dismiss:
        m_operations.dismiss(spot.job);
        break;
    }
}

// ---- JobPanel ----

JobPanel::JobPanel(QWidget *window, Operations &operations)
    : QWidget(window), m_window(window), m_list(new JobList(operations, this)) {
    setFocusPolicy(Qt::StrongFocus);
    window->installEventFilter(this);
    connect(&operations, &Operations::changed, this, &JobPanel::place);
}

void JobPanel::open(int bottom) {
    m_bottom = bottom;
    m_before = m_window->focusWidget();
    setGeometry(m_window->rect());
    show();
    raise();
    m_list->refresh();
    place();
    setFocus();
}

void JobPanel::done() {
    if (m_before)
        m_before->setFocus();
    hide();
    deleteLater();
    emit closed();
}

void JobPanel::place() {
    const int width = qMin(px(panelWidth), this->width() - px(20));
    const int most = qMin(height() * 7 / 10, height() - px(90));
    // The width decides about the height, so it comes first.
    m_list->setGeometry(this->width() - width - px(12), m_list->y(), width - px(8),
                        m_list->height());
    const int tall = qMin(most, m_list->wantedHeight());
    m_list->setGeometry(this->width() - width - px(8), height() - m_bottom - px(8) - tall,
                        width - px(8), tall);
    update();
}

bool JobPanel::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void JobPanel::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(m_list->geometry()).adjusted(-pxf(4), -pxf(4), pxf(4), pxf(4));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, colors.dark ? 26 : 10));
    for (int i = 5; i >= 1; --i)
        painter.drawRoundedRect(card.adjusted(-2 * i, -i, 2 * i, 3 * i), px(14) + i, px(14) + i);
    painter.setBrush(colors.raised);
    painter.setPen(QPen(colors.tint(0.14), 1));
    painter.drawRoundedRect(card, px(14), px(14));
}

void JobPanel::mousePressEvent(QMouseEvent *) {
    done();
}

void JobPanel::keyPressEvent(QKeyEvent *event) {
    event->accept();
    if (event->key() == Qt::Key_Escape || latinKey(event) == Qt::Key_J ||
        event->key() == Qt::Key_Return)
        done();
}

bool JobPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        place();
    }
    return QWidget::eventFilter(watched, event);
}
