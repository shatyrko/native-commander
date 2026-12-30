#include "checksums_dialog.h"

#include "format.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QThreadPool>

#include <cerrno>
#include <sys/stat.h>

using namespace Qt::StringLiterals;
using Checksums::Claim;
using Checksums::Counted;
using Checksums::Sum;

namespace {
constexpr int lineHeight = 30;
constexpr int mostLines = 9;
/// Bytes of a file in an archive.
constexpr quint64 mostUnpacked = quint64(4) << 30;
/// Longer lists are no lists.
constexpr qint64 longestList = 64 << 20;
/// Lists beside a file are read without being asked for, so they have to be short, and few.
constexpr qint64 longestBeside = 4 << 20;
constexpr int mostBeside = 30;
constexpr quint32 allWays = (1U << Checksums::ways) - 1;
/// The usual one comes first.
constexpr std::array<int, Checksums::ways> order{NC_CHECKSUM_SHA256, NC_CHECKSUM_SHA512,
                                                 NC_CHECKSUM_SHA1, NC_CHECKSUM_MD5};

const uint8_t *bytesOf(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

Sum sumOf(const NcChecksum &sum) {
    return {sum.way, QByteArray(reinterpret_cast<const char *>(sum.bytes), sum.length)};
}

bool isPacked(const QByteArray &path) {
    struct stat facts{};
    return ::lstat(path.constData(), &facts) != 0 && errno == ENOTDIR;
}

/// "2cf24dba…938b9824"
QString shortened(const Sum &sum) {
    const QString digits = sum.digits();
    return digits.first(8) + u'…' + digits.last(8);
}
} // namespace

// ---- Counting ----

namespace Checksums {

QString titleOf(int way) {
    static const std::array names{"MD5"_L1, "SHA-1"_L1, "SHA-256"_L1, "SHA-512"_L1};
    return names.at(static_cast<size_t>(way));
}

Sum find(const QString &text) {
    const QByteArray bytes = text.toUtf8();
    NcChecksum sum{};
    nc_checksum_find(bytesOf(bytes), static_cast<size_t>(bytes.size()), &sum);
    return sumOf(sum);
}

bool isList(const QByteArray &path) {
    const QByteArray name = nameOf(path);
    return nc_claims_is_name(bytesOf(name), static_cast<size_t>(name.size()));
}

QList<Claim> readList(const QByteArray &path) {
    QByteArray place = path;
    if (isPacked(path))
        place = Archives::takeOut(path, longestList).file;
    QFile file(readable(place));
    if (place.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > longestList)
        return {};
    const QByteArray text = file.read(longestList);
    NcClaims *found = nc_claims_read(bytesOf(text), static_cast<size_t>(text.size()));
    QList<Claim> claims;
    for (size_t i = 0; found && i < found->count; ++i) {
        const NcClaim &one = found->claims[i];
        QByteArray name(reinterpret_cast<const char *>(one.path.bytes),
                        static_cast<qsizetype>(one.path.length));
        while (name.startsWith("./"))
            name.remove(0, 2);
        claims.append({name, sumOf(one.sum)});
    }
    nc_claims_free(found);
    // One without names belongs to the file that is called like it: "film.mkv.md5".
    for (Claim &claim : claims)
        if (claim.path.isEmpty())
            claim.path = QFileInfo(readable(path)).completeBaseName().toUtf8();
    return claims;
}

QByteArray listOf(const QList<Claim> &claims) {
    QList<NcClaim> all;
    for (const Claim &claim : claims) {
        NcClaim one{};
        one.path = {bytesOf(claim.path), static_cast<size_t>(claim.path.size())};
        one.sum.way = static_cast<uint8_t>(claim.sum.way);
        one.sum.length = static_cast<uint8_t>(claim.sum.bytes.size());
        std::copy(claim.sum.bytes.cbegin(), claim.sum.bytes.cend(), one.sum.bytes);
        all.append(one);
    }
    const NcBytes text = nc_claims_write(all.constData(), static_cast<size_t>(all.size()));
    QByteArray copy(reinterpret_cast<const char *>(text.data), static_cast<qsizetype>(text.length));
    nc_bytes_free(text);
    return copy;
}

Counted count(const QByteArray &path, quint32 wanted, Progress &progress) {
    Counted counted;
    QByteArray place = path;
    if (isPacked(path)) {
        const Archives::Taken taken = Archives::takeOutForMyself(path, mostUnpacked, progress.goOn);
        if (taken.file.isEmpty()) {
            counted.problem = taken.problem;
            counted.isMissing = taken.code == NC_ERROR_NOT_FOUND;
            return counted;
        }
        place = taken.file;
    }
    struct Context {
        Progress *progress;
        quint64 before;
    } context{&progress, progress.done.load()};
    std::array<NcChecksum, ways> sums{};
    NcError error{};
    nc_checksums(
        bytesOf(place), static_cast<size_t>(place.size()), wanted, sums.data(),
        [](void *raw, uint64_t done) {
            const auto *here = static_cast<Context *>(raw);
            here->progress->done = here->before + done;
            return here->progress->goOn->load();
        },
        &context, &error);
    if (place != path)
        QFile::remove(readable(place));
    counted.isMissing = error.code == NC_ERROR_NOT_FOUND;
    if (error.code != NC_OK && error.code != NC_ERROR_STOPPED)
        counted.problem = QString::fromUtf8(error.message);
    for (size_t way = 0; way < sums.size(); ++way)
        counted.sums.at(way) = {static_cast<int>(way), sumOf(sums.at(way)).bytes};
    return counted;
}

} // namespace Checksums

// ---- The list ----

SumList::SumList(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(px(lineHeight));
    new ThinScrollBar(this);
}

void SumList::setLines(QList<Line> lines) {
    m_lines = std::move(lines);
    setFixedHeight(px(lineHeight) * qBound(1, static_cast<int>(m_lines.size()), mostLines));
    verticalScrollBar()->setRange(
        0, qMax(0, static_cast<int>(m_lines.size()) * px(lineHeight) - height()));
    viewport()->update();
}

void SumList::resizeEvent(QResizeEvent *) {
    verticalScrollBar()->setPageStep(viewport()->height());
}

void SumList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setFont(uiFont(13));
    const QFontMetrics metrics = painter.fontMetrics();
    const int height = px(lineHeight);
    const int offset = verticalScrollBar()->value();
    for (int i = qMax(0, (event->rect().top() + offset) / height); i < m_lines.size(); ++i) {
        const int top = i * height - offset;
        if (top > event->rect().bottom())
            break;
        const Line &line = m_lines.at(i);
        const bool isBad = line.state == State::Bad;
        const bool isGood = line.state == State::Good;
        const QColor ink = isBad ? colors.danger : isGood ? colors.good : colors.second;
        const Icon icon = isBad ? Icon::X : isGood ? Icon::CheckCircle : Icon::File;
        drawIcon(painter, QRect(0, top, px(20), height), icon, pxf(15), ink);
        const int right = viewport()->width() - px(12);
        const int width = qMin(metrics.horizontalAdvance(line.text) + 2, right / 2);
        painter.setPen(ink);
        painter.drawText(QRect(right - width, top, width, height),
                         Qt::AlignVCenter | Qt::AlignRight,
                         metrics.elidedText(line.text, Qt::ElideMiddle, width));
        const QRect name(px(28), top, right - width - px(44), height);
        painter.setPen(colors.text);
        painter.drawText(name, Qt::AlignVCenter,
                         metrics.elidedText(line.name, Qt::ElideMiddle, name.width()));
    }
}

// ---- The window ----

ChecksumsDialog::ChecksumsDialog(QWidget *window, QList<QByteArray> files, const QByteArray &folder,
                                 QList<Claim> claims)
    : Dialog(window, {}, 620), m_files(std::move(files)), m_folder(folder),
      m_claims(std::move(claims)), m_purpose(!m_claims.isEmpty()  ? Purpose::Check
                                             : m_files.size() > 1 ? Purpose::Several
                                                                  : Purpose::One),
      m_progress(std::make_shared<Checksums::Progress>()),
      m_verdict(new Label({}, 14, Weight::Medium, Ink::Second)) {
    m_counted.resize(m_files.size());
    m_verdict->setWordWrap(true);
    switch (m_purpose) {
    case Purpose::One:
        setTitle(tr("Checksums of “%1”").arg(readable(nameOf(m_files.constFirst()))));
        addRows();
        break;
    case Purpose::Several:
        setTitle(tr("Compare %1 Files").arg(formatCount(m_files.size())));
        break;
    case Purpose::Check:
        setTitle(m_files.size() == 1 ? tr("Check One File")
                                     : tr("Check %1 Files").arg(formatCount(m_files.size())));
        break;
    }
    if (m_purpose != Purpose::One) {
        m_list = new SumList;
        body()->addWidget(m_list);
    }
    body()->addWidget(m_verdict);
    if (m_purpose == Purpose::Several)
        m_copyAll = addButton(tr("Copy All"), Button::Kind::Usual, [this] {
            QGuiApplication::clipboard()->setText(QString::fromUtf8(list(NC_CHECKSUM_SHA256)));
        });
    if (m_purpose != Purpose::Check)
        m_save = addButton(tr("Save as File"), Button::Kind::Usual, [this] {
            const QByteArray text = list(NC_CHECKSUM_SHA256);
            const bool isOne = m_files.size() == 1;
            done();
            emit save(text, isOne ? readable(nameOf(m_files.constFirst())) : u"SHA256SUMS"_s,
                      isOne ? u".sha256"_s : QString());
        });
    addButton(tr("Close"), Button::Kind::Main, [this] { done(); });
    m_look.setInterval(60);
    connect(&m_look, &QTimer::timeout, this, &ChecksumsDialog::updateAll);
    // Behind the labels, which take the usual letters then.
    connect(&Theme::the(), &Theme::changed, this, &ChecksumsDialog::updateAll);
    updateAll();
}

QByteArray ChecksumsDialog::nameFromFolder(const QByteArray &path) const {
    const QByteArray start = m_folder.endsWith('/') ? m_folder : m_folder + '/';
    return path.startsWith(start) ? path.sliced(start.size()) : nameOf(path);
}

QByteArray ChecksumsDialog::list(int way) const {
    QList<Claim> claims;
    for (qsizetype i = 0; i < m_files.size(); ++i)
        if (m_counted.at(i))
            claims.append({nameFromFolder(m_files.at(i)),
                           m_counted.at(i)->sums.at(static_cast<size_t>(way))});
    return Checksums::listOf(claims);
}

ChecksumsDialog::~ChecksumsDialog() {
    *m_progress->goOn = false;
}

void ChecksumsDialog::addRows() {
    const auto row = [](const QString &name, QWidget *widget, QWidget *after) {
        auto *line = new QHBoxLayout;
        line->setSpacing(px(8));
        line->setContentsMargins(0, 0, 0, 0);
        auto *label = new Label(name, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(76));
        line->addWidget(label);
        line->addWidget(widget, 1);
        if (after)
            line->addWidget(after);
        return line;
    };
    for (const int way : order) {
        Row &one = m_rows.at(static_cast<size_t>(way));
        one.text = new Label({}, 13);
        one.text->setMinimumWidth(px(100));
        one.text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        one.copy = new IconButton(Icon::Copy, tr("Copy %1").arg(Checksums::titleOf(way)));
        connect(one.copy, &IconButton::clicked, this, [this, way] {
            const auto &counted = m_counted.constFirst();
            if (counted)
                QGuiApplication::clipboard()->setText(
                    counted->sums.at(static_cast<size_t>(way)).digits());
        });
        body()->addLayout(row(Checksums::titleOf(way), one.text, one.copy));
    }
    m_field = new TextField;
    m_field->setPlaceholderText(tr("Paste the checksum from the page here"));
    body()->addLayout(row(tr("Compare"), m_field, nullptr));
    connect(m_field, &QLineEdit::textChanged, this, &ChecksumsDialog::updateAll);
    // Most people have copied it already.
    const Sum copied = Checksums::find(QGuiApplication::clipboard()->text().left(2000));
    if (!copied.bytes.isEmpty()) {
        m_field->setText(copied.digits());
        m_field->setCursorPosition(0);
    }
}

void ChecksumsDialog::openHere() {
    open(m_field);
    start();
    m_look.start();
}

void ChecksumsDialog::start() {
    QThreadPool::globalInstance()->start([self = QPointer(this), files = m_files,
                                          purpose = m_purpose, claims = m_claims,
                                          progress = m_progress, application = qApp] {
        const auto tell = [&](auto what) {
            QMetaObject::invokeMethod(
                application,
                [self, what] {
                    if (self)
                        what(self.data());
                },
                Qt::QueuedConnection);
        };
        quint64 total = 0;
        for (const QByteArray &file : files)
            total += static_cast<quint64>(QFileInfo(readable(file)).size());
        QList<Beside> beside;
        if (purpose == Purpose::One) {
            const QByteArray file = files.constFirst();
            const QDir folder(readable(parentOf(file)));
            int count = 0;
            for (const QFileInfo &one : folder.entryInfoList(QDir::Files)) {
                const QByteArray path = QFile::encodeName(one.filePath());
                if (one.size() > longestBeside || !Checksums::isList(path) || path == file)
                    continue;
                if (++count > mostBeside)
                    break;
                for (const Claim &claim : Checksums::readList(path))
                    if (claim.path == nameOf(file))
                        beside.append({one.fileName(), claim.sum});
            }
        }
        tell([total, beside](ChecksumsDialog *dialog) {
            dialog->m_total = total;
            dialog->m_beside = beside;
        });
        for (qsizetype i = 0; i < files.size() && *progress->goOn; ++i) {
            const quint32 wanted = purpose == Purpose::One       ? allWays
                                   : purpose == Purpose::Several ? 1U << NC_CHECKSUM_SHA256
                                                                 : 1U << claims.at(i).sum.way;
            const Counted counted = Checksums::count(files.at(i), wanted, *progress);
            tell([i, counted](ChecksumsDialog *dialog) {
                dialog->take(static_cast<int>(i), counted);
            });
        }
    });
}

void ChecksumsDialog::take(int index, const Counted &counted) {
    m_counted[index] = counted;
    m_isDone = std::ranges::all_of(m_counted, [](const auto &one) { return one.has_value(); });
    if (m_isDone)
        m_look.stop();
    updateAll();
}

void ChecksumsDialog::say(const QString &text, Ink ink) {
    m_verdict->setInk(ink);
    m_verdict->setText(text);
}

void ChecksumsDialog::updateAll() {
    const bool isFine = m_isDone && std::ranges::all_of(m_counted, [](const auto &one) {
                            return one->problem.isEmpty();
                        });
    if (m_save)
        m_save->setEnabled(isFine);
    if (m_copyAll)
        m_copyAll->setEnabled(isFine);
    if (m_purpose == Purpose::One)
        judgeOne();
    else if (m_purpose == Purpose::Several)
        judgeSeveral();
    else
        judgeList();
    if (m_isDone)
        return;
    const quint64 done = m_progress->done;
    say(m_total == 0
            ? tr("Counting…")
            : tr("Counting, %1 of %2…").arg(formatSize(qMin(done, m_total)), formatSize(m_total)),
        Ink::Second);
}

void ChecksumsDialog::judgeOne() {
    const auto &counted = m_counted.constFirst();
    const Sum wanted = Checksums::find(m_field->text());
    for (const int way : order) {
        const Row &row = m_rows.at(static_cast<size_t>(way));
        const Sum sum = counted ? counted->sums.at(static_cast<size_t>(way)) : Sum{};
        row.copy->setEnabled(!sum.bytes.isEmpty());
        row.text->setFont(monoFont(13));
        const QString digits = !counted ? u"…"_s : sum.digits();
        row.text->setText(
            QFontMetrics(monoFont(13)).elidedText(digits, Qt::ElideMiddle, row.text->width()));
        const bool isIt = !wanted.bytes.isEmpty() && wanted == sum;
        row.text->setInk(isIt ? Ink::Good : Ink::Text);
        row.text->setFont(monoFont(13));
    }
    if (!counted)
        return;
    if (!counted->problem.isEmpty()) {
        say(counted->problem, Ink::Danger);
        return;
    }
    const auto isRight = [&](const Sum &sum) {
        return counted->sums.at(static_cast<size_t>(sum.way)) == sum;
    };
    if (!wanted.bytes.isEmpty()) {
        const QString name = Checksums::titleOf(wanted.way);
        if (!isRight(wanted))
            say(tr("%1 is different: this is another file, or it is damaged.").arg(name),
                Ink::Danger);
        else if (wanted.way == NC_CHECKSUM_MD5 || wanted.way == NC_CHECKSUM_SHA1)
            say(tr("%1 is the same: the file is complete. Somebody who wants to cheat could forge "
                   "this old kind of checksum.")
                    .arg(name),
                Ink::Good);
        else
            say(tr("%1 is the same: this is exactly that file.").arg(name), Ink::Good);
    } else if (!m_field->text().trimmed().isEmpty()) {
        say(tr("This is no MD5, SHA-1, SHA-256 or SHA-512."), Ink::Warning);
    } else if (!m_beside.isEmpty()) {
        const auto wrong =
            std::ranges::find_if(m_beside, [&](const Beside &one) { return !isRight(one.sum); });
        if (wrong == m_beside.end())
            say(tr("It is what “%1” in this folder says.").arg(m_beside.constFirst().list),
                Ink::Good);
        else
            say(tr("“%1” in this folder says something else: this is another file, or it is "
                   "damaged.")
                    .arg(wrong->list),
                Ink::Danger);
    } else {
        say({}, Ink::Second);
    }
}

void ChecksumsDialog::judgeSeveral() {
    QHash<QByteArray, int> firsts;
    QHash<QByteArray, int> counts;
    for (const auto &one : std::as_const(m_counted))
        if (one)
            ++counts[one->sums.at(NC_CHECKSUM_SHA256).bytes];
    QList<SumList::Line> lines;
    int problems = 0;
    int same = 0;
    for (int i = 0; i < m_files.size(); ++i) {
        SumList::Line line{SumList::State::Waiting, readable(nameFromFolder(m_files.at(i))),
                           u"…"_s};
        if (const auto &counted = m_counted.at(i)) {
            const Sum &sum = counted->sums.at(NC_CHECKSUM_SHA256);
            if (sum.bytes.isEmpty()) {
                line.state = SumList::State::Bad;
                line.text = counted->problem;
                ++problems;
            } else if (counts.value(sum.bytes) > 1) {
                line.state = SumList::State::Good;
                line.text = firsts.contains(sum.bytes)
                                ? tr("same as “%1”").arg(lines.at(firsts.value(sum.bytes)).name)
                                : shortened(sum);
                ++same;
            } else {
                line.state = SumList::State::Plain;
                line.text = shortened(sum);
            }
            if (!sum.bytes.isEmpty() && !firsts.contains(sum.bytes))
                firsts.insert(sum.bytes, i);
        }
        lines.append(line);
    }
    m_list->setLines(lines);
    if (!m_isDone)
        return;
    if (problems > 0)
        say(problems == 1 ? tr("One file cannot be read.")
                          : tr("%1 files cannot be read.").arg(formatCount(problems)),
            Ink::Danger);
    else if (firsts.size() == 1)
        say(m_files.size() == 2 ? tr("Both files are the same.")
                                : tr("All %1 files are the same.").arg(formatCount(m_files.size())),
            Ink::Good);
    else if (same > 0)
        say(tr("Some files are the same: %1 of %2 are there more than once.")
                .arg(formatCount(same), formatCount(m_files.size())),
            Ink::Text);
    else
        say(m_files.size() == 2 ? tr("The files are different.") : tr("All files are different."),
            Ink::Text);
}

void ChecksumsDialog::judgeList() {
    QList<SumList::Line> lines;
    int missing = 0;
    int wrong = 0;
    for (int i = 0; i < m_files.size(); ++i) {
        const Claim &claim = m_claims.at(i);
        SumList::Line line{SumList::State::Waiting, readable(claim.path), u"…"_s};
        if (const auto &counted = m_counted.at(i)) {
            const bool isRight = counted->sums.at(static_cast<size_t>(claim.sum.way)) == claim.sum;
            line.state = isRight              ? SumList::State::Good
                         : counted->isMissing ? SumList::State::Plain
                                              : SumList::State::Bad;
            line.text = isRight                       ? tr("right")
                        : counted->isMissing          ? tr("not there")
                        : !counted->problem.isEmpty() ? counted->problem
                                                      : tr("different");
            missing += counted->isMissing ? 1 : 0;
            wrong += isRight || counted->isMissing ? 0 : 1;
        }
        lines.append(line);
    }
    m_list->setLines(lines);
    if (!m_isDone)
        return;
    QStringList parts;
    if (wrong > 0)
        parts << (wrong == 1
                      ? tr("One file is damaged, or it is another one.")
                      : tr("%1 files are damaged, or they are others.").arg(formatCount(wrong)));
    if (missing > 0)
        parts << (missing == 1 ? tr("One file is not there.")
                               : tr("%1 files are not there.").arg(formatCount(missing)));
    if (parts.isEmpty())
        parts << (m_files.size() == 1
                      ? tr("The file is right.")
                      : tr("All %1 files are right.").arg(formatCount(m_files.size())));
    else if (const qsizetype right = m_files.size() - wrong - missing; right > 0)
        parts << tr("%1 of %2 are right.").arg(formatCount(right), formatCount(m_files.size()));
    say(parts.join(u' '), wrong > 0 ? Ink::Danger : missing > 0 ? Ink::Warning : Ink::Good);
}
