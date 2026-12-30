#include "operations.h"

#include "format.h"

#include <native_commander_ops.h>

#include <QCoreApplication>
#include <QThread>

#include <atomic>
#include <sys/statvfs.h>

using namespace Qt::StringLiterals;

namespace {

/// Finished jobs that stay in the list, so that a day of work does not fill it.
constexpr qsizetype finishedMost = 40;
/// Failures and problems that the window shows; the numbers are always complete.
constexpr size_t listMost = 1000;

const uint8_t *bytesOf(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t lengthOf(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

QByteArray exact(const NcText &text) {
    return {reinterpret_cast<const char *>(text.bytes), static_cast<qsizetype>(text.length)};
}

QString readable(const NcText &text) {
    return QString::fromUtf8(reinterpret_cast<const char *>(text.bytes),
                             static_cast<qsizetype>(text.length));
}

Operations::Amount amountOf(const NcAmount &amount) {
    return {amount.total, amount.done, amount.skipped, amount.failed};
}

Operations::Failure failureOf(const NcFailure &failure) {
    return {static_cast<Operations::Failure::Kind>(failure.kind), exact(failure.path),
            readable(failure.reason)};
}

Operations::Conflict conflictOf(const NcConflict &from) {
    Operations::Conflict conflict;
    conflict.source = exact(from.source);
    conflict.target = exact(from.target);
    conflict.relation = static_cast<Operations::Relation>(from.relation);
    conflict.from = {from.source_kind == NC_KIND_FOLDER, from.source_size,
                     from.source_modified_seconds};
    conflict.to = {from.target_kind == NC_KIND_FOLDER, from.target_size,
                   from.target_modified_seconds};
    conflict.holdsSource = from.holds_source;
    conflict.answer = static_cast<Operations::Answer>(from.answer);
    conflict.contents = static_cast<Operations::Contents>(from.contents);
    if (from.has_vanishing)
        conflict.vanishing = from.vanishing;
    conflict.question = from.question;
    return conflict;
}

struct FreeView {
    void operator()(NcPlanView *view) const { nc_plan_view_free(view); }
    void operator()(NcJobsView *view) const { nc_jobs_view_free(view); }
    void operator()(NcStepsView *view) const { nc_steps_view_free(view); }
    void operator()(NcExpectedView *view) const { nc_expected_view_free(view); }
};
template<typename View> using Held = std::unique_ptr<View, FreeView>;

QString noteText(const NcNote &note) {
    const auto text = [&]() -> QString {
        switch (note.kind) {
        case NC_NOTE_DETAILS:
            return QCoreApplication::translate("Operations",
                                               "permissions or dates could not be copied");
        case NC_NOTE_CHANGED_MEANWHILE:
            return QCoreApplication::translate("Operations", "was changed while it was copied");
        case NC_NOTE_LEFT_BEHIND:
            return QCoreApplication::translate(
                "Operations",
                "may contain an unfinished hidden file, because the disk was not connected");
        case NC_NOTE_NO_JOURNAL:
            return QCoreApplication::translate("Operations", "this cannot be undone");
        default:
            return QCoreApplication::translate(
                "Operations", "the disk has not confirmed yet that everything is stored");
        }
    }();
    QString name = readable(nameOf(exact(note.first)));
    if (note.count > 1)
        name = QCoreApplication::translate("Operations", "%1 and %2 more")
                   .arg(name, formatCount(static_cast<qint64>(note.count - 1)));
    return name + u'\n' + text;
}

/// Where the trash of this person is, as the rules of the Linux desktops say.
QByteArray trashHome() {
    const QByteArray named = qgetenv("XDG_DATA_HOME");
    return named.startsWith('/') ? named : joined(homeFolder(), ".local/share");
}

QString tr(const char *text) {
    return QCoreApplication::translate("Operations", text);
}

QString count(quint64 number) {
    return formatCount(static_cast<qint64>(number));
}

} // namespace

struct Operations::Engine {
    NcEngine *handle = nullptr;
    /// The version of each plan that the window has seen; answers are only for that one.
    mutable QHash<PlanId, quint64> versions;
    /// The size of a disk does not change, so it is asked for only once.
    QHash<QByteArray, quint64> sizes;
    std::atomic<bool> rung = false;

    quint64 sizeOf(const QByteArray &root) {
        const auto known = sizes.constFind(root);
        if (known != sizes.cend())
            return *known;
        struct statvfs info{};
        const bool answered = ::statvfs(root.constData(), &info) == 0;
        return *sizes.insert(root, answered ? quint64(info.f_blocks) * info.f_frsize : 0);
    }
};

// ---- The engine ----

Operations::Operations(const QByteArray &dataFolder, QObject *parent)
    : QObject(parent), m_engine(std::make_unique<Engine>()) {
    const QByteArray trash = trashHome();
    const auto notify = [](void *context) {
        // On a thread of the engine. Many rings before the window looks are one.
        auto *self = static_cast<Operations *>(context);
        if (!self->m_engine->rung.exchange(true))
            QMetaObject::invokeMethod(self, &Operations::look, Qt::QueuedConnection);
    };
    NcError error;
    m_engine->handle = nc_engine_new(bytesOf(dataFolder), lengthOf(dataFolder), bytesOf(trash),
                                     lengthOf(trash), notify, this, &error);
    if (!m_engine->handle)
        qWarning("native-commander: files cannot be changed: %s", error.message);
    // Jobs that a crash has cut off are there from the start.
    QMetaObject::invokeMethod(this, &Operations::look, Qt::QueuedConnection);
}

Operations::~Operations() {
    // Waits until the jobs have come to a safe point.
    nc_engine_free(m_engine->handle);
}

void Operations::look() {
    m_engine->rung = false;
    const Held<NcJobsView> view(nc_jobs_view(m_engine->handle));
    const auto label = [&](auto read) -> std::optional<Label> {
        NcLabel found;
        if (!view || !read(view.get(), &found))
            return std::nullopt;
        return Label{static_cast<JobKind>(found.kind), found.items, exact(found.first_name)};
    };
    m_undo = label(nc_jobs_view_undo);
    m_redo = label(nc_jobs_view_redo);

    QList<Job> jobs;
    const size_t count = nc_jobs_view_count(view.get());
    for (size_t place = 0; place < count; ++place) {
        NcJob from;
        if (!nc_jobs_view_job(view.get(), place, &from))
            continue;
        Job job;
        job.id = from.id;
        job.kind = static_cast<JobKind>(from.kind);
        job.state = static_cast<JobState>(from.state);
        job.waitsFor = readable(from.waits_for);
        job.counting = from.counting;
        job.folder = exact(from.folder);
        job.firstName = exact(from.first_name);
        job.items = from.items;
        job.files = amountOf(from.files);
        job.bytes = amountOf(from.bytes);
        job.current = exact(from.current);
        job.speed = from.speed;
        job.checked = from.checked;
        job.checking = from.checking;
        if (from.has_remaining)
            job.secondsLeft = static_cast<double>(from.remaining_seconds);
        job.canRetry = from.can_retry;
        job.failureCount = from.failure_count;
        for (size_t i = 0; i < qMin(from.failure_count, listMost); ++i)
            if (NcFailure failure; nc_jobs_view_failure(view.get(), place, i, &failure))
                job.failures.append(failureOf(failure));
        for (size_t i = 0; i < from.failed_source_count; ++i)
            if (NcText path; nc_jobs_view_failed_source(view.get(), place, i, &path))
                job.failedSources.append(exact(path));
        for (size_t i = 0; i < from.note_count; ++i)
            if (NcNote note; nc_jobs_view_note(view.get(), place, i, &note))
                job.notes.append(noteText(note));
        for (size_t i = 0; i < from.question_count; ++i)
            if (NcConflict question; nc_jobs_view_question(view.get(), place, i, &question))
                job.questions.append(conflictOf(question));
        // Only the first ones are of use to the window.
        for (size_t i = 0; i < qMin(from.created_count, listMost); ++i)
            if (NcText path; nc_jobs_view_created(view.get(), place, i, &path))
                job.created.append(exact(path));
        rememberSpeed(job);
        jobs.append(job);
    }
    m_jobs = jobs;
    emit changed();

    for (const Job &job : std::as_const(jobs)) {
        if (!job.isOver() || m_finished.contains(job.id))
            continue;
        m_finished.insert(job.id);
        emit finished(job);
    }
    forgetOldJobs();
}

/// Names and new folders that went well are only worth an undo, and of the rest the last ones.
void Operations::forgetOldJobs() {
    QList<JobId> over;
    QSet<JobId> there;
    for (const Job &job : std::as_const(m_jobs)) {
        there.insert(job.id);
        if (job.state != JobState::Done)
            continue;
        const bool small = job.kind == JobKind::Rename || job.kind == JobKind::MakeFolder ||
                           job.kind == JobKind::MakeFile || job.kind == JobKind::WriteFile;
        small ? dismiss(job.id) : over.append(job.id);
    }
    for (const JobId job : over.first(qMax<qsizetype>(0, over.size() - finishedMost)))
        dismiss(job);
    m_finished.intersect(there);
    m_speeds.removeIf([&](const auto &one) { return !there.contains(one.key()); });
}

/// The slowest moment of each hundredth counts, so that a short stop is seen in a long job too.
void Operations::rememberSpeed(const Job &job) {
    const auto share = job.share();
    if (!job.isAtWork() || job.checking || job.speed == 0 || !share)
        return;
    QList<quint64> &speeds = m_speeds[job.id];
    const auto place = static_cast<qsizetype>(qBound(0.0, *share, 1.0) * 99);
    if (speeds.size() <= place)
        speeds.resize(place + 1);
    quint64 &here = speeds[place];
    here = here == 0 ? job.speed : qMin(here, job.speed);
}

const QList<quint64> &Operations::speeds(JobId job) const {
    static const QList<quint64> none;
    const auto found = m_speeds.constFind(job);
    return found == m_speeds.cend() ? none : *found;
}

const Operations::Job *Operations::job(JobId id) const {
    const auto found =
        std::find_if(m_jobs.cbegin(), m_jobs.cend(), [id](const Job &job) { return job.id == id; });
    return found == m_jobs.cend() ? nullptr : &*found;
}

bool Operations::isAnythingRunning() const {
    const auto runs = [](const Job &job) {
        return !job.isOver() && job.state != JobState::Interrupted;
    };
    if (std::any_of(m_jobs.cbegin(), m_jobs.cend(), runs))
        return true;
    // One that has just begun is not among the known ones yet.
    const Held<NcJobsView> view(nc_jobs_view(m_engine->handle));
    for (size_t place = 0; place < nc_jobs_view_count(view.get()); ++place) {
        NcJob now;
        Job job;
        if (!nc_jobs_view_job(view.get(), place, &now))
            continue;
        job.state = static_cast<JobState>(now.state);
        if (runs(job))
            return true;
    }
    return false;
}

// ---- Plans ----

Operations::PlanId Operations::plan(Transfer kind, const QList<QByteArray> &sources,
                                    const QByteArray &destination, const QByteArray &newName,
                                    const Manner &manner, QString *problem) {
    const QByteArray list = sources.join('\0');
    const QByteArray without = manner.without.toUtf8();
    const NcManner exactly{{bytesOf(without), lengthOf(without)},
                           static_cast<uint8_t>(manner.check),
                           manner.makeDestination};
    NcError error;
    const PlanId plan = nc_plan_new(m_engine->handle, static_cast<uint32_t>(kind), bytesOf(list),
                                    lengthOf(list), bytesOf(destination), lengthOf(destination),
                                    bytesOf(newName), lengthOf(newName), &exactly, &error);
    if (plan == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return plan;
}

Operations::PlanId Operations::plan(const NcComparison *comparison, quint32 hand, Check check,
                                    QString *problem) {
    NcError error;
    const PlanId plan = nc_comparison_plan(m_engine->handle, comparison, hand,
                                           static_cast<uint32_t>(check), &error);
    if (plan == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return plan;
}

bool Operations::setDestination(PlanId plan, const QByteArray &folder, QString *problem) {
    NcError error;
    if (nc_plan_set_destination(m_engine->handle, plan, bytesOf(folder), lengthOf(folder), &error))
        return true;
    *problem = QString::fromUtf8(error.message);
    return false;
}

bool Operations::setNewName(PlanId plan, const QByteArray &newName, QString *problem) {
    NcError error;
    if (nc_plan_set_new_name(m_engine->handle, plan, bytesOf(newName), lengthOf(newName), &error))
        return true;
    *problem = QString::fromUtf8(error.message);
    return false;
}

void Operations::setCheck(PlanId plan, Check check) {
    nc_plan_set_check(m_engine->handle, plan, static_cast<uint32_t>(check));
}

std::optional<Operations::Plan> Operations::plan(PlanId id) const {
    const Held<NcPlanView> view(nc_plan_view(m_engine->handle, id));
    NcPlan from;
    if (!view || !nc_plan_view_plan(view.get(), &from))
        return std::nullopt;
    m_engine->versions.insert(id, from.version);
    Plan plan;
    plan.state = static_cast<Plan::State>(from.state);
    if (from.state == NC_PLAN_FAILED) {
        const Failure failure = failureOf(from.failure);
        plan.failure = u"%1: %2"_s.arg(readableShort(failure.path), failure.reason);
    }
    plan.kind = static_cast<Transfer>(from.kind);
    plan.files = from.files;
    plan.folders = from.folders;
    plan.bytes = from.bytes;
    plan.leftOut = from.left_out;
    plan.makesDestination = from.makes_destination;
    plan.filesToDo = from.files_to_do;
    plan.bytesToDo = from.bytes_to_do;
    plan.bytesNeeded = from.bytes_needed;
    plan.fits = from.fits;
    plan.hasTrash = from.has_trash;
    if (NcVolume to; nc_plan_view_to(view.get(), &to))
        plan.to = Disk{readable(to.name), to.free, m_engine->sizeOf(exact(to.root))};
    plan.problemCount = from.problem_count;
    for (size_t i = 0; i < qMin(from.problem_count, listMost); ++i)
        if (NcProblem problem; nc_plan_view_problem(view.get(), i, &problem))
            plan.problems.append({static_cast<Trouble>(problem.kind), exact(problem.path)});
    plan.conflicts = from.conflict_count;
    plan.open = from.undecided_count;
    return plan;
}

QList<Operations::Conflict> Operations::conflicts(PlanId plan, size_t from, size_t count) const {
    const Held<NcPlanView> view(nc_plan_view(m_engine->handle, plan));
    std::vector<NcConflict> found(count);
    const size_t written = nc_plan_view_conflicts(view.get(), from, count, found.data());
    QList<Conflict> conflicts;
    conflicts.reserve(static_cast<qsizetype>(written));
    for (size_t i = 0; i < written; ++i)
        conflicts.append(conflictOf(found.at(i)));
    return conflicts;
}

void Operations::answer(PlanId plan, size_t conflict, Answer answer) {
    nc_plan_answer(m_engine->handle, plan, m_engine->versions.value(plan), conflict,
                   static_cast<uint32_t>(answer));
}

void Operations::answerAll(PlanId plan, Relation relation, Answer answer) {
    nc_plan_answer_relation(m_engine->handle, plan, m_engine->versions.value(plan),
                            static_cast<uint32_t>(relation), static_cast<uint32_t>(answer));
}

void Operations::compareContents(PlanId plan, size_t conflict) {
    nc_plan_compare_contents(m_engine->handle, plan, m_engine->versions.value(plan), conflict);
}

void Operations::allowReplacingForGood(PlanId plan) {
    nc_plan_allow_replacing_for_good(m_engine->handle, plan, true);
}

void Operations::lookAgain(PlanId plan) {
    nc_plan_look_again(m_engine->handle, plan);
}

void Operations::drop(PlanId plan) {
    m_engine->versions.remove(plan);
    nc_plan_discard(m_engine->handle, plan);
}

Operations::JobId Operations::start(PlanId plan) {
    m_engine->versions.remove(plan);
    return nc_plan_start(m_engine->handle, plan);
}

// ---- Jobs without a plan ----

Operations::JobId Operations::trash(const QList<QByteArray> &paths) {
    const QByteArray list = paths.join('\0');
    return nc_engine_trash(m_engine->handle, bytesOf(list), lengthOf(list), nullptr);
}

Operations::JobId Operations::remove(const QList<QByteArray> &paths) {
    const QByteArray list = paths.join('\0');
    return nc_engine_delete_for_good(m_engine->handle, bytesOf(list), lengthOf(list), nullptr);
}

Operations::JobId Operations::rename(const QByteArray &path, const QByteArray &newName,
                                     QString *problem) {
    NcError error;
    const JobId job = nc_engine_rename(m_engine->handle, bytesOf(path), lengthOf(path),
                                       bytesOf(newName), lengthOf(newName), &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::JobId Operations::makeFolder(const QByteArray &parent, const QByteArray &inside,
                                         QString *problem) {
    NcError error;
    const JobId job = nc_engine_make_folder(m_engine->handle, bytesOf(parent), lengthOf(parent),
                                            bytesOf(inside), lengthOf(inside), &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::JobId Operations::makeFile(const QByteArray &parent, const QByteArray &name,
                                       QString *problem) {
    NcError error;
    const JobId job = nc_engine_make_file(m_engine->handle, bytesOf(parent), lengthOf(parent),
                                          bytesOf(name), lengthOf(name), &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::JobId Operations::writeFile(const QByteArray &parent, const QByteArray &name,
                                        const QByteArray &contents, QString *problem) {
    NcError error;
    const JobId job =
        nc_engine_write_file(m_engine->handle, bytesOf(parent), lengthOf(parent), bytesOf(name),
                             lengthOf(name), bytesOf(contents), lengthOf(contents), &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::JobId Operations::pack(const PackOrder &order, QString *problem) {
    const QByteArray list = order.sources.join('\0');
    const QByteArray password = order.password.toUtf8();
    NcError error;
    const JobId job =
        nc_engine_pack(m_engine->handle, bytesOf(list), lengthOf(list), bytesOf(order.folder),
                       lengthOf(order.folder), bytesOf(order.name), lengthOf(order.name),
                       bytesOf(password), lengthOf(password), static_cast<uint32_t>(order.format),
                       static_cast<uint32_t>(order.level), order.replace, &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::JobId Operations::changeModes(const QList<QByteArray> &paths, const ModeChange &change,
                                          QString *problem) {
    const QByteArray list = paths.join('\0');
    const NcModeChange wanted{change.give, change.take, change.inside};
    NcError error;
    const JobId job =
        nc_engine_change_mode(m_engine->handle, bytesOf(list), lengthOf(list), &wanted, &error);
    if (job == 0 && problem)
        *problem = QString::fromUtf8(error.message);
    return job;
}

Operations::Modes Operations::modesOf(const QList<QByteArray> &paths) {
    const QByteArray list = paths.join('\0');
    NcModeSummary found;
    if (!nc_mode_summary(bytesOf(list), lengthOf(list), &found))
        return {};
    return {found.all, found.any, found.files, found.folders, found.links, found.foreign};
}

QByteArray Operations::proposedName(const QList<QByteArray> &sources) {
    const QByteArray list = sources.join('\0');
    const NcBytes name = nc_pack_proposed_name(bytesOf(list), lengthOf(list));
    const QByteArray copy(reinterpret_cast<const char *>(name.data),
                          static_cast<qsizetype>(name.length));
    nc_bytes_free(name);
    return copy;
}

Operations::JobId Operations::undo() {
    return nc_engine_undo(m_engine->handle);
}

Operations::JobId Operations::redo() {
    return nc_engine_redo(m_engine->handle);
}

QList<Operations::Step> Operations::steps() const {
    const Held<NcStepsView> view(nc_steps_view(m_engine->handle));
    QList<Step> steps;
    const size_t count = nc_steps_view_count(view.get());
    for (size_t place = 0; place < count; ++place) {
        NcStep from;
        if (!nc_steps_view_step(view.get(), place, &from))
            continue;
        steps.append({from.id,
                      {static_cast<JobKind>(from.kind), from.items, exact(from.first_name)},
                      exact(from.new_name),
                      exact(from.from),
                      exact(from.to),
                      static_cast<qint64>(from.started),
                      static_cast<Step::State>(from.state)});
    }
    return steps;
}

Operations::JobId Operations::undo(const Step &step) {
    return nc_engine_undo_step(m_engine->handle, step.id);
}

Operations::JobId Operations::redo(const Step &step) {
    return nc_engine_redo_step(m_engine->handle, step.id);
}

// ---- Commands for jobs ----

void Operations::pause(JobId job) {
    nc_job_pause(m_engine->handle, job);
}

void Operations::resume(JobId job) {
    nc_job_resume(m_engine->handle, job);
}

void Operations::cancel(JobId id) {
    const Job *known = job(id);
    if (known && known->state == JobState::Interrupted)
        nc_job_clean_up(m_engine->handle, id);
    else
        nc_job_cancel(m_engine->handle, id);
}

void Operations::startNow(JobId job) {
    nc_job_start_now(m_engine->handle, job);
}

void Operations::retryFailed(JobId job) {
    if (nc_job_retry_failed(m_engine->handle, job) != 0)
        dismiss(job);
}

void Operations::answer(JobId job, quint32 question, Answer answer) {
    nc_job_answer(m_engine->handle, job, question, static_cast<uint32_t>(answer));
}

void Operations::dismiss(JobId job) {
    nc_job_clear(m_engine->handle, job);
}

QList<Operations::Expected> Operations::expectedIn(const QByteArray &folder) const {
    const Held<NcExpectedView> view(
        nc_expected_view(m_engine->handle, bytesOf(folder), lengthOf(folder)));
    QList<Expected> expected;
    for (size_t i = 0; i < nc_expected_view_count(view.get()); ++i) {
        NcExpected from;
        if (!nc_expected_view_item(view.get(), i, &from))
            break;
        const double done = from.bytes_total == 0 ? 0
                                                  : static_cast<double>(from.bytes_done) /
                                                        static_cast<double>(from.bytes_total);
        expected.append({exact(from.name), from.is_folder, done});
    }
    return expected;
}

// ---- What is told about a conflict and a job ----

bool Operations::Conflict::fits(Answer what) const {
    switch (what) {
    case Answer::None:
        return false;
    case Answer::Skip:
    case Answer::KeepBoth:
        return true;
    case Answer::Replace:
        return relation != Relation::BothFolders && relation != Relation::SameItem && !holdsSource;
    case Answer::Merge:
        return relation == Relation::BothFolders;
    case Answer::ReplaceWhole:
        return relation == Relation::BothFolders && !holdsSource;
    }
    return false;
}

QByteArray Operations::Plan::lockedArchive() const {
    const auto locked =
        std::find_if(problems.cbegin(), problems.cend(),
                     [](const Problem &problem) { return problem.kind == Trouble::Locked; });
    return locked == problems.cend() ? QByteArray() : locked->path;
}

bool Operations::Job::isOver() const {
    return state == JobState::Done || state == JobState::DoneWithFailures ||
           state == JobState::Cancelled;
}

std::optional<double> Operations::Job::share() const {
    const auto part = [](const Amount &amount) {
        return static_cast<double>(amount.done + amount.skipped + amount.failed) /
               static_cast<double>(amount.total);
    };
    if (counting)
        return std::nullopt;
    if (bytes.total > 0)
        return part(bytes);
    return files.total > 0 ? std::optional(part(files)) : std::nullopt;
}

// ---- Texts ----

QString durationText(double seconds) {
    const auto whole = static_cast<qint64>(seconds + 0.5);
    if (whole < 60)
        return tr("%1 s").arg(qMax<qint64>(1, whole));
    if (whole < 3600)
        return tr("%1 min").arg((whole + 30) / 60);
    const qint64 minutes = (whole % 3600) / 60;
    return minutes == 0 ? tr("%1 h").arg(whole / 3600)
                        : tr("%1 h %2 min").arg(whole / 3600).arg(minutes);
}

QString describe(const Operations::Job &job) {
    using Kind = Operations::JobKind;
    const QString what = job.items == 1 ? u"“%1”"_s.arg(readable(job.firstName))
                                        : tr("%1 items").arg(count(job.items));
    const bool over = job.isOver();
    switch (job.kind) {
    case Kind::Copy:
        return (over ? tr("Copied %1") : tr("Copying %1")).arg(what);
    case Kind::Move:
        return (over ? tr("Moved %1") : tr("Moving %1")).arg(what);
    case Kind::Trash:
        return (over ? tr("%1 moved to the trash") : tr("Moving %1 to the trash")).arg(what);
    case Kind::Delete:
        return (over ? tr("Deleted %1") : tr("Deleting %1")).arg(what);
    case Kind::Rename:
        return (over ? tr("Renamed %1") : tr("Renaming %1")).arg(what);
    case Kind::MakeFolder:
        return (over ? tr("Created folder %1") : tr("Creating folder %1")).arg(what);
    case Kind::MakeFile:
    case Kind::WriteFile:
        return (over ? tr("Created file %1") : tr("Creating file %1")).arg(what);
    case Kind::Unpack:
        return (over ? tr("Extracted %1") : tr("Extracting %1")).arg(what);
    case Kind::Pack:
        return (over ? tr("Packed %1") : tr("Packing %1")).arg(what);
    case Kind::Mode:
        return (over ? tr("Changed the permissions of %1") : tr("Changing the permissions of %1"))
            .arg(what);
    case Kind::Undo:
        return (over ? tr("Undone: %1") : tr("Undoing: %1")).arg(what);
    case Kind::Redo:
        return (over ? tr("Redone: %1") : tr("Redoing: %1")).arg(what);
    }
    return what;
}

QString describe(const Operations::Step &step) {
    Operations::Job job;
    job.kind = step.what.kind;
    job.items = step.what.items;
    job.firstName = step.what.firstName;
    job.state = Operations::JobState::Done;
    return describe(job);
}

QString progressText(const Operations::Job &job) {
    using State = Operations::JobState;
    const Operations::Amount &files = job.files;
    const auto amount = [&] {
        QStringList parts;
        if (files.total > 0)
            parts << tr("%1 of %2 files").arg(count(files.done), count(files.total));
        if (job.bytes.total > 0)
            parts << tr("%1 of %2").arg(formatSize(job.bytes.done), formatSize(job.bytes.total));
        return parts;
    };
    const auto result = [&] {
        QStringList parts;
        if (files.total > 0)
            parts << (files.done == 1 ? tr("1 file") : tr("%1 files").arg(count(files.done)));
        if (job.bytes.done > 0)
            parts << formatSize(job.bytes.done);
        if (files.skipped > 0)
            parts << tr("%1 skipped").arg(count(files.skipped));
        if (job.checked > 0)
            parts << (job.checked == files.done ? tr("checked")
                                                : tr("%1 checked").arg(count(job.checked)));
        return parts;
    };
    QStringList parts;
    switch (job.state) {
    case State::Waiting:
        parts << (job.waitsFor.isEmpty()
                      ? tr("Waiting")
                      : tr("Waiting: %1 is busy with another job").arg(job.waitsFor));
        break;
    case State::Running:
        if (job.counting) {
            parts << tr("Counting: %1 files, %2")
                         .arg(count(files.total), formatSize(job.bytes.total));
            break;
        }
        parts = amount();
        if (job.checking) {
            parts << tr("checking the copies");
            break;
        }
        if (job.speed > 0)
            parts << tr("%1/s").arg(formatSize(job.speed));
        if (job.secondsLeft)
            parts << tr("%1 left").arg(durationText(*job.secondsLeft));
        break;
    case State::Paused:
        parts << tr("Paused");
        parts += amount();
        break;
    case State::Finishing:
        parts << tr("Writing to disk…");
        break;
    case State::NeedsAnswer:
        parts << (job.questions.size() == 1
                      ? tr("One name is already taken, waiting for your answer")
                      : tr("%1 names are already taken, waiting for your answers")
                            .arg(count(static_cast<quint64>(job.questions.size()))));
        break;
    case State::Done:
        parts = result();
        if (parts.isEmpty())
            parts << tr("Done");
        break;
    case State::DoneWithFailures:
        parts << (job.failureCount == 1 ? tr("1 failed")
                                        : tr("%1 failed").arg(count(job.failureCount)));
        if (job.failures.size() == 1)
            parts.last() += u": "_s + job.failures.constFirst().reason;
        parts += result();
        break;
    case State::Cancelled:
        parts << tr("Stopped");
        parts += result();
        break;
    case State::Away:
        parts << tr("“%1” is not connected, the job continues when it is back").arg(job.waitsFor);
        parts += amount();
        break;
    case State::Interrupted:
        parts << tr("Interrupted when the program closed");
        parts += amount();
        break;
    }
    return parts.join(u"  ·  "_s);
}
