#include "package.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <span>

using namespace Qt::StringLiterals;

namespace {

QByteArray plain(const NcText &text) {
    return {reinterpret_cast<const char *>(text.bytes), static_cast<qsizetype>(text.length)};
}

QString told(const NcText &text) {
    return QString::fromUtf8(plain(text)).trimmed();
}

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

struct Waiting {
    Archives::GoOn goOn;
    QElapsedTimer since;
    qint64 patience;
};

QString translated(const char *text) {
    return QCoreApplication::translate("Package", text);
}

} // namespace

bool Package::isName(const QByteArray &name) {
    return nc_about_is_name(bytes(name), static_cast<size_t>(name.size()));
}

std::shared_ptr<const Package> Package::read(const QByteArray &path, const Archives::GoOn &goOn,
                                             qint64 patience, NcErrorCode &code) {
    Waiting waiting{goOn, {}, patience};
    waiting.since.start();
    const NcGoOn ask = [](void *context) {
        const auto *mine = static_cast<const Waiting *>(context);
        return (!mine->goOn || mine->goOn->load()) && !mine->since.hasExpired(mine->patience);
    };
    NcError error{};
    const std::unique_ptr<NcAbout, decltype(&nc_about_free)> about(
        nc_about_read(bytes(path), static_cast<size_t>(path.size()), ask, &waiting, &error),
        nc_about_free);
    code = static_cast<NcErrorCode>(error.code);
    if (!about)
        return nullptr;
    auto package = std::make_shared<Package>();
    package->sort = static_cast<NcSort>(about->sort);
    package->name = told(about->name);
    package->version = told(about->version);
    package->summary = told(about->summary);
    package->description = told(about->description);
    package->maker = told(about->maker);
    package->license = told(about->license);
    package->homepage = told(about->homepage);
    package->architecture = told(about->architecture);
    for (const NcText &need : std::span(about->needs, about->need_count))
        package->needs << told(need);
    for (const NcTop &top : std::span(about->top, about->top_count))
        package->parts.append({plain(top.name), top.is_folder, top.files, top.size});
    for (const NcText &file : std::span(about->paths, about->path_count))
        package->paths << plain(file);
    package->installed = about->installed;
    package->files = about->files;
    package->folders = about->folders;
    package->size = about->size;
    package->isLocked = about->is_locked;
    package->isCut = about->is_cut;
    return package;
}

QString Package::kind() const {
    switch (sort) {
    case NC_SORT_ARCHIVE:
        return translated("Archive");
    case NC_SORT_ONE_FILE:
        return translated("Compressed file");
    case NC_SORT_DEBIAN:
        return translated("Package for Debian and Ubuntu");
    case NC_SORT_RPM:
        return translated("Package for Fedora and openSUSE");
    case NC_SORT_ARCH:
        return translated("Package for Arch Linux");
    case NC_SORT_JAVA:
        return translated("Java program");
    case NC_SORT_ANDROID:
        return translated("Android app");
    case NC_SORT_PYTHON:
        return translated("Python package");
    case NC_SORT_DISC:
        return translated("Disc image");
    }
    return {};
}
