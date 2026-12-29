#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

/// A program that uses something on a disk.
struct DiskUser {
    enum class Whose { Other = 0, Ours = 1, Started = 2 };

    QString name;
    /// Something that it has open there.
    QByteArray file;
    int processes = 1;
    Whose whose = Whose::Other;

    bool operator==(const DiskUser &) const = default;
};

/// Asks every program, which can take a tenth of a second.
QList<DiskUser> usersOfDisk(const QByteArray &mounted);

/// What became of the wish to take a disk out.
struct Ejection {
    enum class Outcome {
        Done,
        InUse,
        Failed,
    };
    Outcome outcome = Outcome::Failed;
    /// Why it did not work, in the words of the system.
    QString reason;
    /// The disk that is in use. It may be another part of the same stick.
    QByteArray inUse;
};

/// Stores what is still to be stored, takes all parts of the disk out of the file system and lets
/// go of it, with the service UDisks. Waits for all of that, so it is for another thread.
Ejection ejectDisk(const QByteArray &mounted);
