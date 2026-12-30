#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QTimer>

#include <array>
#include <functional>
#include <memory>
#include <optional>

class Listing;
struct NcDigest;

/// Whether a folder or file comes over a network, or from another program. Asks the disk.
bool isFarAway(const QByteArray &path);

/// What is in a folder and everything below it, as far as it is known.
struct FolderFacts {
    struct Sum {
        quint64 files = 0;
        quint64 bytes = 0;
    };
    struct Entry {
        QByteArray below; ///< The path from the folder.
        Sum sum;
        qint64 modified = 0; ///< Only of one of the latest or largest files.
        bool isFolder = false;
    };
    enum Class { Pictures, Video, Audio, Documents, Code, Archives, Programs, Other };

    bool isKnown = false; ///< Something was counted already.
    bool isRunning = false;
    Sum total;
    quint64 onDisk = 0;
    quint64 folders = 0;
    quint64 unreadable = 0;
    quint64 otherDisks = 0;
    std::array<Sum, 8> classes;
    QList<Entry> parts; ///< The largest things that lie directly in the folder.
    QList<Entry> largest;
    QList<Entry> latest;
};

/// Counts what is in a folder. That happens on threads of the core; this object says on the thread
/// of the window what is new. Whoever deletes it ends the counting.
class FolderDigest : public QObject {
    Q_OBJECT

public:
    /// Whether to count everywhere, or not in a folder that comes over a network: there it costs
    /// much, and somebody should have asked for it.
    enum class Reach { Everywhere, NotFar };
    /// Only how large these folders inside are; `takeInto` tells that.
    struct Inside {
        QList<QByteArray> folders;
        bool otherDisks = false; ///< Also folders that belong to another disk.
    };

    FolderDigest(const QByteArray &folder, Reach reach, QObject *parent = nullptr);
    FolderDigest(const QByteArray &folder, Reach reach, const Inside &inside,
                 QObject *parent = nullptr);
    ~FolderDigest() override;

    const QByteArray &folder() const { return m_folder; }
    const FolderFacts &facts() const { return m_facts; }
    /// The folder is on a network, and nobody asked to count there.
    bool isLeftOut() const { return m_leftOut; }
    bool isDone() const { return m_done; }
    /// Fills the sizes of the folders in a listing of the same folder; says whether one is new.
    bool takeInto(Listing &listing) const;

signals:
    void progressed();

private:
    using Handle = std::shared_ptr<NcDigest>;

    void begin(Reach reach, const std::function<NcDigest *()> &start);
    void look();

    QByteArray m_folder;
    FolderFacts m_facts;
    Handle m_handle;
    QTimer m_timer;
    bool m_leftOut = false;
    bool m_done = false;
};
