#include "files_outside.h"

#include "clipboard.h"

#include <QGuiApplication>
#include <QMimeData>
#include <QPointer>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {

/// Whoever wants more has to copy it out of the archive. Everything else would take too long.
constexpr quint64 mostGiven = quint64(2) * 1024 * 1024 * 1024;
/// Unpacked before anybody has asked, when the person goes to another program after `Copy`.
constexpr quint64 mostInAdvance = quint64(64) * 1024 * 1024;
/// How long the other program is kept waiting. Many give up after a few seconds.
constexpr auto patience = std::chrono::seconds(5);

constexpr auto uriList = "text/uri-list"_L1;
constexpr auto packedFormat = "application/x-native-commander-packed"_L1;

/// Data that is ready only when somebody asks for it.
class DataOutside : public QMimeData {
public:
    explicit DataOutside(FilesOutside *files) : m_files(files) {}
    ~DataOutside() override { m_files->letGo(); }
    DataOutside(const DataOutside &) = delete;
    DataOutside &operator=(const DataOutside &) = delete;

protected:
    QVariant retrieveData(const QString &form, QMetaType type) const override {
        if ((form == uriList || form == gnomeFormat) && !m_files->answer())
            return {};
        return QMimeData::retrieveData(form, type);
    }

private:
    FilesOutside *m_files;
};

} // namespace

FilesOutside::FilesOutside(const QList<QByteArray> &paths, Way way, QObject *parent)
    : QObject(parent), m_paths(paths), m_places(Archives::placesOutside(paths)), m_way(way) {
    // Otherwise the program would wait at its end.
    connect(qApp, &QCoreApplication::aboutToQuit, this, &FilesOutside::giveUp);
    if (way == Way::Clipboard)
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state != Qt::ApplicationActive)
                        expectQuestion();
                });
}

FilesOutside::~FilesOutside() {
    giveUp();
}

void FilesOutside::expectQuestion() {
    begin(m_way == Way::Drag ? mostGiven : mostInAdvance);
}

bool FilesOutside::answer() {
    // Programs that remember everything that was on the clipboard read it at once. Nobody has
    // pasted anything as long as the person is still here.
    if (m_way == Way::Clipboard && qGuiApp->applicationState() == Qt::ApplicationActive)
        return true;
    m_asked = true;
    // Until the next start of this program. Nobody knows when the other one reads them.
    Archives::keepCopies();
    begin(mostGiven);
    if (m_result.wait_for(patience) != std::future_status::ready) {
        m_late = true;
        return false;
    }
    if (m_result.get().code == NC_ERROR_TOO_LARGE && m_largest < mostGiven) {
        // That was only too large to do it in advance.
        begin(mostGiven);
        return answer();
    }
    const Archives::Taken result = m_result.get();
    if (result.code == NC_OK)
        return true;
    // Otherwise `finished` is still to come and says it.
    if (m_finished == m_run)
        emit refused(result.code, result.problem);
    // The next question may have more luck, for example after the password.
    m_result = {};
    return false;
}

void FilesOutside::giveUp() {
    if (m_goOn)
        *m_goOn = false;
}

void FilesOutside::letGo() {
    m_free = true;
    if (!m_late)
        delete this;
}

void FilesOutside::begin(quint64 largest) {
    if (m_result.valid()) {
        const bool over = m_result.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        // What is running or has worked is enough, and what was too large can be allowed now.
        if (!over || m_result.get().code == NC_OK || largest <= m_largest)
            return;
    }
    m_largest = largest;
    m_goOn = std::make_shared<std::atomic<bool>>(true);
    const auto promise = std::make_shared<std::promise<Archives::Taken>>();
    m_result = promise->get_future().share();
    QThreadPool::globalInstance()->start([promise, paths = m_paths, largest, goOn = m_goOn,
                                          run = ++m_run, self = QPointer<FilesOutside>(this)] {
        const Archives::Taken result = Archives::giveOut(paths, largest, goOn);
        promise->set_value(result);
        QMetaObject::invokeMethod(qApp, [self, run, result] {
            if (self)
                self->finished(run, result);
        });
    });
}

/// The person has to know why nothing has happened, but only if something should have.
void FilesOutside::finished(int run, const Archives::Taken &result) {
    m_finished = run;
    if (run != m_run || !m_asked)
        return;
    if (m_free)
        deleteLater();
    if (result.code != NC_OK)
        emit refused(result.code, result.problem);
    else if (m_late)
        emit readyTooLate();
    m_late = false;
}

QMimeData *dataOutside(FilesOutside *files, const QList<QByteArray> &paths) {
    auto *data = new DataOutside(files);
    data->setData(uriList, addressesOf(files->places()).join("\r\n") + "\r\n");
    data->setData(gnomeFormat, "copy\n" + addressesOf(files->places()).join('\n'));
    data->setData(packedFormat, "1");
    data->setData(ownPathsFormat, paths.join('\0'));
    return data;
}

bool isFromArchive(const QMimeData *data) {
    return data->hasFormat(packedFormat);
}
