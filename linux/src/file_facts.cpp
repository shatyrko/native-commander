#include "file_facts.h"

#include "format.h"
#include "listing.h"

#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

using namespace Qt::StringLiterals;

namespace {

FileFacts factsInArchive(const QByteArray &path) {
    FileFacts facts;
    facts.path = path;
    facts.isPacked = true;
    const Listing::Opened folder = Listing::open(parentOf(path));
    const auto id = folder.listing ? folder.listing->find(nameOf(path)) : std::nullopt;
    const auto row = id ? folder.listing->entry(*id) : std::nullopt;
    if (!row)
        return facts;
    facts.exists = true;
    facts.isFolder = isFolderLike(*row);
    facts.size = row->has_size ? row->size : 0;
    facts.modified = row->has_modified ? row->modified_seconds : 0;
    return facts;
}

} // namespace

FileFacts readFacts(const QByteArray &path) {
    FileFacts facts;
    facts.path = path;
    struct statx found{};
    constexpr unsigned wanted = STATX_BASIC_STATS | STATX_BTIME;
    if (::statx(AT_FDCWD, path.constData(), AT_SYMLINK_NOFOLLOW, wanted, &found) != 0)
        return errno == ENOTDIR ? factsInArchive(path) : facts;
    if (S_ISLNK(found.stx_mode)) {
        facts.leadsTo = QFile::encodeName(QFileInfo(readable(path)).symLinkTarget());
        // Of a link everything else is about what it leads to, if that is there.
        struct statx target{};
        if (::statx(AT_FDCWD, path.constData(), 0, wanted, &target) == 0)
            found = target;
    }
    facts.exists = true;
    facts.isFolder = S_ISDIR(found.stx_mode);
    facts.size = found.stx_size;
    facts.created = found.stx_mask & STATX_BTIME ? found.stx_btime.tv_sec : 0;
    facts.modified = found.stx_mtime.tv_sec;
    facts.read = found.stx_atime.tv_sec;
    facts.mode = found.stx_mode & 07777;
    const QFileInfo info(readable(path));
    facts.owner = info.owner();
    if (facts.owner.isEmpty())
        facts.owner = QString::number(found.stx_uid);
    facts.group = info.group();
    if (facts.group.isEmpty())
        facts.group = QString::number(found.stx_gid);
    return facts;
}

QString permissionLetters(uint mode) {
    QString letters;
    for (int shift = 6; shift >= 0; shift -= 3) {
        letters += mode >> shift & 4 ? u'r' : u'-';
        letters += mode >> shift & 2 ? u'w' : u'-';
        // The special bits are written in place of the x, as `ls` does it.
        const bool runs = mode >> shift & 1;
        const bool special = mode >> (9 + shift / 3) & 1;
        const QChar mark = shift == 0 ? u't' : u's';
        letters += special ? (runs ? mark : mark.toUpper()) : (runs ? u'x' : u'-');
    }
    return letters;
}
