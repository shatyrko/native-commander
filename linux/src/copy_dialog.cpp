#include "copy_dialog.h"

#include "archive_dialogs.h"
#include "conflicts_dialog.h"
#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QMap>
#include <QPainter>
#include <QPainterPath>

using namespace Qt::StringLiterals;
using Relation = Operations::Relation;
using Answer = Operations::Answer;

/// The disk that the files go to: what is used, what comes, and what stays free.
class SpaceBar : public QWidget {
public:
    SpaceBar() { setFixedHeight(px(44)); }

    void setPlan(const Operations::Plan &plan) {
        m_plan = plan;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        if (!m_plan.to || m_plan.to->total == 0)
            return;
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const Operations::Disk &disk = *m_plan.to;
        const quint64 left = disk.free > m_plan.bytesNeeded ? disk.free - m_plan.bytesNeeded : 0;
        painter.setFont(uiFont(13));
        painter.setPen(m_plan.fits ? colors.second : colors.danger);
        const QString text = m_plan.fits
                                 ? tr("%1 will be free on %2").arg(formatSize(left), disk.name)
                                 : tr("Not enough space on %2: %1 more needed")
                                       .arg(formatSize(m_plan.bytesNeeded - disk.free), disk.name);
        painter.drawText(QRect(0, 0, width(), px(22)), Qt::AlignVCenter, text);

        const QRectF bar(0, pxf(28), width(), pxf(8));
        QPainterPath shape;
        shape.addRoundedRect(bar, pxf(4), pxf(4));
        painter.fillPath(shape, colors.tint(0.12));
        painter.setClipPath(shape);
        const auto total = static_cast<double>(disk.total);
        const double used = bar.width() * (total - static_cast<double>(disk.free)) / total;
        const double coming = bar.width() * static_cast<double>(m_plan.bytesNeeded) / total;
        painter.fillRect(QRectF(0, bar.top(), used, bar.height()), colors.tint(0.38));
        // Even a small file is seen.
        painter.fillRect(
            QRectF(used, bar.top(), m_plan.bytesNeeded > 0 ? qMax(2.0, coming) : 0, bar.height()),
            m_plan.fits ? colors.accent : colors.danger);
    }

private:
    static QString tr(const char *text) { return QCoreApplication::translate("CopyDialog", text); }
    Operations::Plan m_plan;
};

QString problemText(const Operations::Plan &plan) {
    const auto text = [](const char *source) {
        return QCoreApplication::translate("CopyDialog", source);
    };
    QMap<Operations::Trouble, QList<QByteArray>> groups;
    for (const Operations::Problem &problem : plan.problems)
        groups[problem.kind].append(problem.path);
    QStringList lines;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const qsizetype count = it.value().size();
        const QString who = count == 1 ? u"“%1”"_s.arg(readable(nameOf(it.value().constFirst())))
                                       : text("%1 items").arg(formatCount(count));
        switch (it.key()) {
        case Operations::Trouble::IntoItself:
            lines << text("%1 cannot be copied into itself and will be skipped.").arg(who);
            break;
        case Operations::Trouble::AlreadyThere:
            lines << text("%1 is already there.").arg(who);
            break;
        case Operations::Trouble::NameNotPossible:
            lines << text("%1 has a name that this disk does not allow and will be skipped.")
                         .arg(who);
            break;
        case Operations::Trouble::SameName:
            lines << text("%1 will be renamed, because two items have the same name.").arg(who);
            break;
        case Operations::Trouble::Unreadable:
            lines << text("%1 cannot be read: no permission.").arg(who);
            break;
        case Operations::Trouble::TooLarge:
            lines << text("%1 is too large for the file system of this disk and will be skipped.")
                         .arg(who);
            break;
        case Operations::Trouble::NotAFile:
            lines << text("%1 is not a regular file and will be skipped.").arg(who);
            break;
        case Operations::Trouble::Missing:
            lines << text("%1 no longer exists.").arg(who);
            break;
        case Operations::Trouble::NoTrash:
            lines << text("This disk has no trash: replaced files are deleted permanently.");
            break;
        case Operations::Trouble::LeadsOut:
            lines << text("%1 leads out of the archive and will be skipped.").arg(who);
            break;
        case Operations::Trouble::Locked:
            lines << text("%1 is protected by a password.").arg(who);
            break;
        case Operations::Trouble::NotAnArchive:
            lines << text("%1 is no archive that can be read, and will be skipped.").arg(who);
            break;
        }
    }
    return lines.join(u'\n');
}

void giveUsualAnswers(Operations &operations, Operations::PlanId plan, Operations::Transfer kind) {
    operations.answerAll(plan, Relation::Identical, Answer::Skip);
    operations.answerAll(plan, Relation::BothFolders, Answer::Merge);
    if (kind == Operations::Transfer::Copy)
        operations.answerAll(plan, Relation::SameItem, Answer::KeepBoth);
}

namespace {

QString verbOf(Operations::Transfer kind) {
    switch (kind) {
    case Operations::Transfer::Move:
        return CopyDialog::tr("Move");
    case Operations::Transfer::Unpack:
        return CopyDialog::tr("Extract");
    default:
        return CopyDialog::tr("Copy");
    }
}

} // namespace

// ---- CopyDialog ----

CopyDialog::CopyDialog(QWidget *window, Operations &operations, Operations::Transfer kind,
                       QList<QByteArray> sources, const QByteArray &destination, bool freeName,
                       Settings &settings)
    : Dialog(window, {}, 560), m_operations(operations), m_alive(&operations), m_settings(settings),
      m_kind(kind), m_sources(std::move(sources)), m_from(parentOf(m_sources.constFirst())),
      m_to(new TextField(editablePath(destination))), m_amount(new Label({}, 14, Weight::Medium)),
      m_problem(new Label({}, 13, Weight::Normal, Ink::Warning)),
      m_taken(new Label({}, 13, Weight::Normal, Ink::Second)), m_decide(new Button(tr("Review…"))),
      m_newer(new Button(tr("Replace Older"))), m_options(new Button(tr("Options"))),
      m_space(new SpaceBar) {
    setTitle(title());
    const auto row = [this](const QString &text, QWidget *field) {
        auto *line = new QHBoxLayout;
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(48));
        line->addWidget(label);
        line->addWidget(field, 1);
        body()->addLayout(line);
    };
    row(tr("To"), m_to);
    if (m_sources.size() == 1 && kind != Operations::Transfer::Unpack) {
        const QString name = readable(nameOf(m_sources.constFirst()));
        m_name = new TextField(name);
        row(tr("Name"), m_name);
        connect(m_name, &QLineEdit::textEdited, this, [this] { m_later.start(); });
    }
    body()->addSpacing(px(2));
    auto *amount = new QHBoxLayout;
    amount->addWidget(m_amount, 1);
    amount->addWidget(m_options);
    body()->addLayout(amount);
    body()->addWidget(m_space);
    m_problem->setWordWrap(true);
    body()->addWidget(m_problem);
    auto *taken = new QHBoxLayout;
    taken->addWidget(m_taken, 1);
    taken->addWidget(m_newer);
    taken->addWidget(m_decide);
    body()->addLayout(taken);
    addOptions();
    auto *always = new Switch(tr("Always show this window"), settings.askBeforeCopy);
    connect(always, &Switch::toggled, this, [this](bool on) {
        m_settings.askBeforeCopy = on;
        emit settingsChanged();
    });
    addBesideButtons(always);

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(verbOf(kind), Button::Kind::Main, [this] { go(); });
    setExtraKey(kind == Operations::Transfer::Copy   ? Qt::Key_F5
                : kind == Operations::Transfer::Move ? Qt::Key_F6
                                                     : Qt::Key_F9,
                [this] { go(); });
    setExtraKey(Qt::Key_F2, [this] {
        // The name, then all of it, then the extension.
        if (!m_name)
            return;
        const QString text = m_name->text();
        const auto dot = static_cast<int>(text.lastIndexOf(u'.'));
        const auto selected = static_cast<int>(m_name->selectedText().size());
        const bool named = m_name->hasFocus() && m_name->selectionStart() == 0;
        m_name->setFocus();
        if (dot <= 0 || (named && selected == dot))
            m_name->selectAll();
        else if (named && selected == text.size())
            m_name->setSelection(dot + 1, static_cast<int>(text.size()) - dot - 1);
        else
            m_name->setSelection(0, dot);
    });
    m_later.setSingleShot(true);
    m_later.setInterval(250);
    connect(&m_later, &QTimer::timeout, this, &CopyDialog::replan);
    connect(m_to, &QLineEdit::textEdited, this, [this] { m_later.start(); });
    connect(&operations, &Operations::changed, this, &CopyDialog::look);
    connect(m_decide, &Button::clicked, this, [this] {
        auto *dialog = ConflictsDialog::forPlan(parentWidget(), m_operations, m_plan,
                                                typedPath(m_to->text(), m_from), m_go->text());
        connect(dialog, &ConflictsDialog::accepted, this, &CopyDialog::go);
        dialog->open();
    });
    connect(m_newer, &Button::clicked, this, [this] {
        m_operations.answerAll(m_plan, Relation::SourceNewer, Answer::Replace);
        m_operations.answerAll(m_plan, Relation::SourceOlder, Answer::Skip);
        m_newerReplaced = true;
        look();
        m_go->setFocus();
    });
    m_taken->setWordWrap(true);
    m_decide->hide();
    m_newer->hide();
    replan();
    if (freeName && m_name) {
        // A free name to begin with; the person types another one over it.
        const QString text = m_name->text();
        const auto dot = static_cast<int>(text.lastIndexOf(u'.'));
        const QString base = dot > 0 ? text.first(dot) : text;
        m_name->setText(base + tr(" copy") + (dot > 0 ? text.sliced(dot) : QString()));
        replan();
    }
}

CopyDialog::~CopyDialog() {
    // The window may close as a whole, and then the engine goes first.
    if (m_plan != 0 && m_alive)
        m_alive->drop(m_plan);
}

/// What few people need every time. It is folded away until somebody asks for it.
void CopyDialog::addOptions() {
    using Check = Operations::Check;
    const auto usual = static_cast<Check>(m_settings.checkCopies);
    const bool moves = m_kind == Operations::Transfer::Move;
    m_check =
        new Switch(tr("Check the copy"), moves ? usual != Check::Never : usual == Check::Always);
    m_check->setNote(moves ? tr("Reads it back from the disk before the original is removed.")
                           : tr("Reads it back from the disk and compares it with the original."));
    m_leaveOut = new Switch(tr("Leave something out"), false);
    m_leaveOut->setNote(tr("Files and folders with these names, wherever they are inside."));
    m_leftOut = new TextField(m_settings.leaveOut);
    for (QWidget *one : QList<QWidget *>{m_check, m_leaveOut, m_leftOut}) {
        body()->addWidget(one);
        one->hide();
    }
    connect(m_options, &Button::clicked, this, [this] {
        m_optionsShown = !m_optionsShown;
        look();
        place();
    });
    connect(m_check, &Switch::toggled, this,
            [this] { m_operations.setCheck(m_plan, manner().check); });
    connect(m_leaveOut, &Switch::toggled, this, [this](bool on) {
        m_leftOut->setVisible(on);
        place();
        if (on) {
            m_leftOut->setFocus();
            m_leftOut->selectAll();
        }
        replan();
    });
    connect(m_leftOut, &QLineEdit::textEdited, this, [this] { m_later.start(); });
}

Operations::Manner CopyDialog::manner() const {
    using Check = Operations::Check;
    const bool moves = m_kind == Operations::Transfer::Move;
    return {m_leaveOut->isOn() && !moves ? m_leftOut->text().trimmed() : QString(),
            !m_check->isOn() ? Check::Never
            : moves          ? Check::Moves
                             : Check::Always,
            true};
}

void CopyDialog::openHere() {
    if (m_name && m_name->text() != readable(nameOf(m_sources.constFirst()))) {
        open(m_name);
        const auto dot = static_cast<int>(m_name->text().lastIndexOf(u'.'));
        m_name->setSelection(0, dot > 0 ? dot : static_cast<int>(m_name->text().size()));
    } else {
        // The keys belong to the button, so Enter and F5 start at once.
        open(m_go);
    }
}

QString CopyDialog::title() const {
    const QString verb = verbOf(m_kind);
    if (m_sources.size() == 1) {
        const QString name =
            QFontMetrics(uiFont(16, Weight::Bold))
                .elidedText(readable(nameOf(m_sources.constFirst())), Qt::ElideMiddle, px(360));
        return tr("%1 “%2”").arg(verb, name);
    }
    return tr("%1 %2 items").arg(verb, formatCount(m_sources.size()));
}

/// Every change of the path or the name changes the plan, and the answers start from the beginning.
void CopyDialog::replan() {
    m_later.stop();
    const QByteArray folder = typedPath(m_to->text(), m_from);
    QByteArray name;
    if (m_name && m_name->text() != readable(nameOf(m_sources.constFirst())))
        name = m_name->text().toUtf8();
    QString problem;
    bool possible = true;
    const Operations::Manner exactly = manner();
    if (m_plan != 0 && m_without != exactly.without)
        m_operations.drop(std::exchange(m_plan, 0));
    if (m_plan == 0) {
        m_without = exactly.without;
        m_newerReplaced = false;
        m_plan = m_operations.plan(m_kind, m_sources, folder, name, exactly, &problem);
        possible = m_plan != 0;
    } else {
        possible = m_operations.setDestination(m_plan, folder, &problem) &&
                   m_operations.setNewName(m_plan, name, &problem);
    }
    m_possible = possible;
    m_decide->hide();
    m_newer->hide();
    m_taken->hide();
    m_go->setEnabled(possible);
    m_problem->setVisible(!possible);
    m_problem->setInk(Ink::Danger);
    m_problem->setText(problem);
    if (possible)
        look();
}

void CopyDialog::look() {
    const auto plan = m_possible ? m_operations.plan(m_plan) : std::nullopt;
    if (!plan)
        return;
    if (plan->state == Operations::Plan::State::Ready && plan->conflicts > 0 && plan->open > 0 &&
        m_decide->isHidden())
        giveUsualAnswers(m_operations, m_plan, m_kind);
    updateTexts(*m_operations.plan(m_plan));
    if (m_startWhenReady && plan->state != Operations::Plan::State::Counting) {
        m_startWhenReady = false;
        go();
    }
}

void CopyDialog::updateTexts(const Operations::Plan &plan) {
    using State = Operations::Plan::State;
    QStringList amount;
    amount << (plan.files == 1 ? tr("1 file")
                               : tr("%1 files").arg(formatCount(static_cast<qint64>(plan.files))));
    if (plan.folders > 0)
        amount << (plan.folders == 1
                       ? tr("1 folder")
                       : tr("%1 folders").arg(formatCount(static_cast<qint64>(plan.folders))));
    amount << formatSize(plan.bytes);
    if (plan.leftOut > 0)
        amount << tr("%1 left out").arg(formatCount(static_cast<qint64>(plan.leftOut)));
    QString text = amount.join(u"   ·   "_s);
    if (plan.state == State::Counting)
        text += tr("   ·   counting…");
    else if (plan.bytesToDo < plan.bytes)
        text += tr("   ·   %1 to transfer").arg(formatSize(plan.bytesToDo));
    m_amount->setText(text);
    m_space->setPlan(plan);

    QString problem = plan.state == State::Failed ? plan.failure : problemText(plan);
    m_problem->setInk(plan.state == State::Failed ? Ink::Danger : Ink::Warning);
    if (problem.isEmpty() && plan.makesDestination) {
        problem = tr("This folder does not exist yet and will be created.");
        m_problem->setInk(Ink::Second);
    }
    m_problem->setText(problem);

    const bool taken = plan.state == State::Ready && plan.conflicts > 0;
    if (taken)
        m_taken->setText(plan.open == 0 ? tr("%1 names are already taken, all answered")
                                              .arg(formatCount(static_cast<qint64>(plan.conflicts)))
                                        : tr("%1 names are already taken, %2 need an answer")
                                              .arg(formatCount(static_cast<qint64>(plan.conflicts)),
                                                   formatCount(static_cast<qint64>(plan.open))));
    m_taken->setInk(plan.open > 0 ? Ink::Warning : Ink::Second);
    // Without a trash the person has to see first what would be lost.
    const bool newer = taken && plan.open > 0 && plan.hasTrash && !m_newerReplaced;
    const bool copies = m_kind != Operations::Transfer::Move;
    // Nothing is copied where only names change, and an archive has its own way to check.
    const bool canCheck = m_kind == Operations::Transfer::Copy || (!copies && plan.bytesNeeded > 0);
    const bool canLeaveOut = copies && (plan.folders > 0 || m_leaveOut->isOn());
    const auto show = [&](QWidget *widget, bool shown) {
        const bool was = widget->isVisibleTo(this);
        widget->setVisible(shown);
        return was != shown;
    };
    bool moved = show(m_options, canCheck || canLeaveOut);
    moved |= show(m_check, canCheck && m_optionsShown);
    moved |= show(m_leaveOut, canLeaveOut && m_optionsShown);
    moved |= show(m_leftOut, canLeaveOut && m_optionsShown && m_leaveOut->isOn());
    moved |= show(m_newer, newer);
    const bool changed = moved || m_taken->isVisibleTo(this) != taken ||
                         m_problem->isVisibleTo(this) != !problem.isEmpty() ||
                         m_space->isVisibleTo(this) != plan.to.has_value();
    m_space->setVisible(plan.to.has_value());
    m_problem->setVisible(!problem.isEmpty());
    m_taken->setVisible(taken);
    m_decide->setVisible(taken);
    m_go->setEnabled(plan.state != State::Failed);
    if (changed)
        place();
}

void CopyDialog::go() {
    if (m_later.isActive())
        replan();
    const auto plan = m_possible ? m_operations.plan(m_plan) : std::nullopt;
    if (!plan || plan->state == Operations::Plan::State::Failed)
        return;
    if (plan->state == Operations::Plan::State::Counting) {
        // Pressed early: it starts as soon as everything is known.
        m_startWhenReady = true;
        m_go->setText(tr("Starting…"));
        return;
    }
    if (const QByteArray locked = plan->lockedArchive(); !locked.isEmpty() && !m_withoutLocked) {
        const auto unlocked = [self = QPointer(this)] {
            if (!self)
                return;
            self->m_operations.lookAgain(self->m_plan);
            self->m_decide->hide();
            self->m_startWhenReady = true;
            self->look();
        };
        const auto skip = [self = QPointer(this)] {
            if (!self)
                return;
            self->m_withoutLocked = true;
            self->go();
        };
        askForPassword(parentWidget(), locked, unlocked, skip);
        return;
    }
    if (plan->open > 0) {
        m_decide->isHidden() ? giveUsualAnswers(m_operations, m_plan, m_kind) : void();
        if (m_operations.plan(m_plan)->open > 0) {
            emit m_decide->clicked();
            return;
        }
    }
    if (!m_without.isEmpty() && m_settings.leaveOut != m_without) {
        m_settings.leaveOut = m_without;
        emit settingsChanged();
    }
    const Operations::JobId job = m_operations.start(std::exchange(m_plan, 0));
    done();
    if (job != 0)
        emit started(job);
}

// ---- QuietStart ----

QuietStart::QuietStart(QWidget *window, Operations &operations, Operations::Transfer kind,
                       QList<QByteArray> sources, const QByteArray &destination,
                       const Settings &settings)
    : QObject(window), m_window(window), m_operations(operations), m_kind(kind),
      m_sources(std::move(sources)), m_destination(destination) {
    QString problem;
    const Operations::Manner manner{{}, static_cast<Operations::Check>(settings.checkCopies)};
    m_plan = operations.plan(kind, m_sources, destination, {}, manner, &problem);
    if (m_plan == 0) {
        showProblem(window, tr("This is not possible"), problem);
        deleteLater();
        return;
    }
    connect(&operations, &Operations::changed, this, &QuietStart::look);
    QTimer::singleShot(0, this, &QuietStart::look);
}

void QuietStart::look() {
    const auto plan = m_operations.plan(m_plan);
    if (!plan || plan->state == Operations::Plan::State::Counting)
        return;
    disconnect(&m_operations, nullptr, this, nullptr);
    if (plan->state == Operations::Plan::State::Failed || !plan->fits) {
        showProblem(m_window, tr("This is not possible"),
                    plan->state == Operations::Plan::State::Failed
                        ? plan->failure
                        : tr("There is not enough space on the disk."));
        m_operations.drop(m_plan);
        deleteLater();
        return;
    }
    if (const QByteArray locked = plan->lockedArchive(); !locked.isEmpty() && !m_withoutLocked) {
        askForKey(locked);
        return;
    }
    giveUsualAnswers(m_operations, m_plan, m_kind);
    if (m_operations.plan(m_plan)->open == 0) {
        go();
        return;
    }
    auto *dialog =
        ConflictsDialog::forPlan(m_window, m_operations, m_plan, m_destination, verbOf(m_kind));
    connect(dialog, &ConflictsDialog::accepted, this, &QuietStart::go);
    connect(dialog, &Dialog::closed, this, [this] {
        // `accepted` comes right after this, and then the plan has become a job.
        QTimer::singleShot(0, this, [this] {
            if (m_plan != 0)
                m_operations.drop(m_plan);
            deleteLater();
        });
    });
    dialog->open();
}

void QuietStart::askForKey(const QByteArray &archive) {
    const auto unlocked = [this] {
        m_goesOn = true;
        m_operations.lookAgain(m_plan);
        connect(&m_operations, &Operations::changed, this, &QuietStart::look);
        look();
    };
    const auto skip = [this] {
        m_goesOn = m_withoutLocked = true;
        look();
    };
    const Dialog *dialog = askForPassword(m_window, archive, unlocked, skip);
    connect(dialog, &Dialog::closed, this, [this] {
        // The answer comes right after this.
        QTimer::singleShot(0, this, [this] {
            if (std::exchange(m_goesOn, false))
                return;
            m_operations.drop(m_plan);
            deleteLater();
        });
    });
}

void QuietStart::go() {
    const Operations::JobId job = m_operations.start(std::exchange(m_plan, 0));
    if (job != 0)
        emit started(job);
    deleteLater();
}
