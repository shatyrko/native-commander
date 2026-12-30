#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>

#include <memory>
#include <optional>

struct NcComparison;

/// The engine of the core that copies, moves, renames and throws away, as the window sees it:
/// commands go in, and pictures of what is happening come out. Nothing here waits for a disk.
class Operations : public QObject {
    Q_OBJECT

public:
    using PlanId = quint64;
    using JobId = quint64;

    enum class Transfer {
        Copy = 0,
        Move = 1,
        Unpack = 2, ///< The sources are archives, and what is in them is copied.
    };
    enum class Relation {
        Identical = 0,
        SourceNewer = 1,
        SourceOlder = 2,
        DifferentSameTime = 3,
        FolderOverFile = 4,
        FileOverFolder = 5,
        BothFolders = 6,
        SameItem = 7,
    };
    enum class Answer {
        None = 0,
        Skip = 1,
        Replace = 2,
        KeepBoth = 3,
        Merge = 4,
        ReplaceWhole = 5
    };
    enum class Contents { Unknown = 0, Comparing = 1, Same = 2, Different = 3, Unreadable = 4 };

    /// Which copies are read back from the disk and compared with their originals.
    enum class Check {
        Never = 0,
        Moves = 1, ///< Of a move to another disk, before the originals go.
        Always = 2,
    };
    /// How exactly to copy or to move.
    struct Manner {
        /// Names in the folders that are left out: node_modules; *.tmp. Not for a move.
        QString without;
        Check check = Check::Moves;
        /// The destination is made if it does not exist.
        bool makeDestination = false;
    };

    struct Side {
        bool folder = false;
        quint64 size = 0;
        qint64 modified = 0;
    };
    struct Conflict {
        QByteArray source;
        QByteArray target;
        Relation relation = Relation::Identical;
        Side from;
        Side to;
        bool holdsSource = false;
        Answer answer = Answer::None;
        Contents contents = Contents::Unknown;
        /// Files that would go away with the whole folder; nothing while they are counted.
        std::optional<quint64> vanishing;
        /// Of a job that asks; 0 in a plan.
        quint32 question = 0;

        bool fits(Answer what) const;
    };

    enum class Trouble {
        IntoItself = 0,
        AlreadyThere = 1,
        NameNotPossible = 2,
        SameName = 3,
        Unreadable = 4,
        TooLarge = 5,
        NotAFile = 6,
        Missing = 7,
        NoTrash = 8,
        LeadsOut = 9, ///< A link or a path in an archive that leads out of it.
        Locked = 10,  ///< An archive that needs a password.
        NotAnArchive = 11,
    };
    struct Problem {
        Trouble kind = Trouble::Missing;
        QByteArray path;
    };
    struct Disk {
        QString name;
        quint64 free = 0;
        quint64 total = 0;
    };
    struct Plan {
        enum class State { Counting, Ready, Failed } state = State::Counting;
        QString failure;
        Transfer kind = Transfer::Copy;
        quint64 files = 0;
        quint64 folders = 0;
        quint64 bytes = 0;
        quint64 leftOut = 0; ///< Files and folders that Manner::without takes away.
        quint64 filesToDo = 0;
        quint64 bytesToDo = 0;
        quint64 bytesNeeded = 0;
        bool fits = true;
        std::optional<Disk> to;
        bool makesDestination = false;
        bool hasTrash = true;
        QList<Problem> problems;
        /// How many problems there are; the list holds only the first ones.
        quint64 problemCount = 0;
        size_t conflicts = 0;
        /// Without an answer.
        size_t open = 0;

        /// The first archive that needs a password; empty if there is none.
        QByteArray lockedArchive() const;
    };

    enum class JobKind {
        Copy = 0,
        Move = 1,
        Trash = 2,
        Delete = 3,
        Rename = 4,
        MakeFolder = 5,
        MakeFile = 6,
        Undo = 7,
        Redo = 8,
        Unpack = 9,
        Pack = 10,
        WriteFile = 11, ///< A file with contents from the memory.
        Mode = 12,      ///< Permissions.
    };
    enum class JobState {
        Waiting = 0,
        Running = 1,
        Paused = 2,
        Finishing = 3,
        NeedsAnswer = 4,
        Done = 5,
        DoneWithFailures = 6,
        Cancelled = 7,
        Interrupted = 8,
        Away = 9, ///< Its disk is not there any more. It goes on when that is back.
    };
    struct Amount {
        quint64 total = 0;
        quint64 done = 0;
        quint64 skipped = 0;
        quint64 failed = 0;
    };
    struct Failure {
        enum class Kind {
            System = 0,
            NoTrash = 1,
            Changed = 2,
            Taken = 3,
            NotPossible = 4,
            Missing = 5,
            Locked = 6,
            Damaged = 7, ///< The copy was not the same as the original.
        };
        Kind kind = Kind::System;
        QByteArray path;
        QString reason;
    };
    struct Job {
        JobId id = 0;
        JobKind kind = JobKind::Copy;
        JobState state = JobState::Waiting;
        QString waitsFor; ///< The name of the disk.
        bool counting = false;
        QByteArray folder;
        QByteArray firstName;
        quint64 items = 0;
        Amount files;
        Amount bytes;
        quint64 checked = 0; ///< Copies that were read back and are right.
        bool checking = false;
        QByteArray current;
        quint64 speed = 0;
        std::optional<double> secondsLeft;
        QList<Failure> failures;
        quint64 failureCount = 0;
        QList<QByteArray> failedSources;
        QStringList notes;
        QList<Conflict> questions;
        QList<QByteArray> created;
        bool canRetry = false;

        bool isOver() const;
        bool isAtWork() const { return state == JobState::Running || state == JobState::Finishing; }
        /// From 0 to 1; nothing while it cannot be known.
        std::optional<double> share() const;
    };
    struct Expected {
        QByteArray name;
        bool folder = false;
        double done = 0;
    };
    struct Label {
        JobKind kind = JobKind::Copy;
        quint64 items = 0;
        QByteArray firstName;
    };

    /// Something that was done, now or in an earlier run of the program.
    struct Step {
        enum class State {
            CanUndo = 0,
            CanRedo = 1,
            Undone = 2, ///< And something else was done after that.
            Final = 3,
            Busy = 4,
        };
        quint64 id = 0;
        Label what;
        QByteArray newName; ///< The name that the first item was to get in `to`.
        QByteArray from;
        QByteArray to; ///< Empty for a job that brings nothing anywhere.
        qint64 started = 0;
        State state = State::Final;
    };

    /// What the permissions of several files have in common, with the bits of chmod.
    struct Modes {
        uint all = 0; ///< Bits that all of them have.
        uint any = 0; ///< Bits that at least one of them has.
        quint64 files = 0;
        quint64 folders = 0;
        quint64 links = 0;   ///< They have no permissions of their own.
        quint64 foreign = 0; ///< Those of somebody else.
    };
    /// Which permissions to give and which to take. All others stay as they are.
    struct ModeChange {
        uint give = 0;
        uint take = 0;
        bool inside = false; ///< Also for everything in the folders.
    };

    enum class PackFormat { Zip = 0, SevenZip = 1, TarGz = 2, TarXz = 3, TarZst = 4, Tar = 5 };
    enum class PackLevel { Fast = 0, Normal = 1, Best = 2 };
    struct PackOrder {
        QList<QByteArray> sources;
        QByteArray folder;
        QByteArray name; ///< With its ending.
        PackFormat format = PackFormat::Zip;
        PackLevel level = PackLevel::Normal;
        QString password; ///< Only for a zip; empty for none.
        /// What has the name now goes to the trash; otherwise the archive gets a free name.
        bool replace = false;
    };

    /// `dataFolder` keeps the journal, which survives a crash.
    explicit Operations(const QByteArray &dataFolder, QObject *parent = nullptr);
    ~Operations() override;

    // ---- Copying and moving: first a plan, then a job ----

    /// 0 if this is impossible; `problem` then says why.
    PlanId plan(Transfer kind, const QList<QByteArray> &sources, const QByteArray &destination,
                const QByteArray &newName, const Manner &manner, QString *problem);
    /// The same for what is wanted on one side (NcHand) of a comparison.
    PlanId plan(const NcComparison *comparison, quint32 hand, Check check, QString *problem);
    /// Another folder or another name; the sources are not counted again. False if it is
    /// impossible.
    bool setDestination(PlanId plan, const QByteArray &folder, QString *problem);
    bool setNewName(PlanId plan, const QByteArray &newName, QString *problem);
    /// The answers stay.
    void setCheck(PlanId plan, Check check);
    std::optional<Plan> plan(PlanId plan) const;
    QList<Conflict> conflicts(PlanId plan, size_t from, size_t count) const;
    void answer(PlanId plan, size_t conflict, Answer answer);
    /// Every conflict of this relation.
    void answerAll(PlanId plan, Relation relation, Answer answer);
    void compareContents(PlanId plan, size_t conflict);
    /// Where there is no trash, nothing can be replaced before the person has agreed to this.
    void allowReplacingForGood(PlanId plan);
    /// Compares again, after an archive was unlocked. The answers are forgotten.
    void lookAgain(PlanId plan);
    /// Reads all jobs again and says what is new. This also happens by itself, soon after something
    /// has changed.
    void look();
    void drop(PlanId plan);
    /// 0 if the plan cannot start.
    JobId start(PlanId plan);

    // ---- Everything else is a job at once; 0 if it is impossible ----

    JobId trash(const QList<QByteArray> &paths);
    JobId remove(const QList<QByteArray> &paths);
    JobId rename(const QByteArray &path, const QByteArray &newName, QString *problem = nullptr);
    /// `inside` may name folders in folders: a/b/c.
    JobId makeFolder(const QByteArray &parent, const QByteArray &inside,
                     QString *problem = nullptr);
    JobId makeFile(const QByteArray &parent, const QByteArray &name, QString *problem = nullptr);
    /// If the name is taken, the file gets a free one.
    JobId writeFile(const QByteArray &parent, const QByteArray &name, const QByteArray &contents,
                    QString *problem = nullptr);
    JobId pack(const PackOrder &order, QString *problem = nullptr);
    JobId changeModes(const QList<QByteArray> &paths, const ModeChange &change,
                      QString *problem = nullptr);
    /// Asks the disk.
    static Modes modesOf(const QList<QByteArray> &paths);
    /// A name for a new archive, without an ending. Asks the disk.
    static QByteArray proposedName(const QList<QByteArray> &sources);
    JobId undo();
    JobId redo();
    /// The newest first. Any of them can be undone, whatever was done after it.
    QList<Step> steps() const;
    JobId undo(const Step &step);
    JobId redo(const Step &step);
    const std::optional<Label> &undoLabel() const { return m_undo; }
    const std::optional<Label> &redoLabel() const { return m_redo; }

    // ---- Jobs ----

    /// Reads all jobs again now. It happens by itself soon after every change.
    void refresh() { look(); }
    /// The oldest first.
    const QList<Job> &jobs() const { return m_jobs; }
    const Job *job(JobId id) const;
    /// How fast a job was on its way, in bytes per second: one value for each hundredth of the way,
    /// and nothing for those that it jumped over.
    const QList<quint64> &speeds(JobId job) const;
    void pause(JobId job);
    void resume(JobId job);
    void cancel(JobId job);
    void startNow(JobId job);
    void retryFailed(JobId job);
    void answer(JobId job, quint32 question, Answer answer);
    /// Forgets a job that is over.
    void dismiss(JobId job);
    bool isAnythingRunning() const;

    /// What jobs are going to create directly in this folder.
    QList<Expected> expectedIn(const QByteArray &folder) const;

signals:
    /// Something about a plan or a job is different; at most about 20 times a second.
    void changed();
    /// Once for each job.
    void finished(const Operations::Job &job);

private:
    struct Engine;
    void forgetOldJobs();
    void rememberSpeed(const Job &job);

    std::unique_ptr<Engine> m_engine;
    QList<Job> m_jobs;
    QSet<JobId> m_finished;
    QHash<JobId, QList<quint64>> m_speeds;
    std::optional<Label> m_undo;
    std::optional<Label> m_redo;
};

/// "Copying 3 items", "Copied photo.jpg".
QString describe(const Operations::Job &job);
QString describe(const Operations::Step &step);
/// "3 of 20 files · 1.2 GB of 4 GB · 120 MB/s · 2 min left"
QString progressText(const Operations::Job &job);
QString durationText(double seconds);
