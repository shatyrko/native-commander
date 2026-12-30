#pragma once

#include "archives.h"
#include "dialog.h"

#include "native_commander.h"

#include <QAbstractScrollArea>
#include <QTimer>

#include <array>
#include <atomic>
#include <optional>

/// Checksums of files.
namespace Checksums {
constexpr int ways = 4;
/// "SHA-256". See NcChecksumWay.
QString titleOf(int way);

struct Sum {
    int way = NC_CHECKSUM_SHA256;
    QByteArray bytes; ///< Nothing if there is no sum.
    QString digits() const { return QString::fromLatin1(bytes.toHex()); }
    bool operator==(const Sum &) const = default;
};
/// The one in a text that somebody has copied from a page.
Sum find(const QString &text);

struct Claim {
    QByteArray path; ///< Seen from the folder of the list. Empty if there is only a sum.
    Sum sum;
};
/// Whether this file is a list of checksums, by its name.
bool isList(const QByteArray &path);
/// Nothing if it is none after all. Takes a while.
QList<Claim> readList(const QByteArray &path);
QByteArray listOf(const QList<Claim> &claims);

/// How far the counting has come.
struct Progress {
    std::atomic<quint64> done = 0;
    Archives::GoOn goOn = std::make_shared<std::atomic<bool>>(true);
};
struct Counted {
    std::array<Sum, ways> sums;
    QString problem;
    bool isMissing = false;
};
/// Counts a file, also one in an archive. `wanted` has a bit for each way. Takes long.
Counted count(const QByteArray &path, quint32 wanted, Progress &progress);
} // namespace Checksums

/// Files with what is known about each of them.
class SumList : public QAbstractScrollArea {
    Q_OBJECT

public:
    enum class State { Waiting, Plain, Good, Bad };
    struct Line {
        State state = State::Waiting;
        QString name;
        QString text;
    };

    explicit SumList(QWidget *parent = nullptr);
    void setLines(QList<Line> lines);
    const QList<Line> &lines() const { return m_lines; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QList<Line> m_lines;
};

/// Counts the checksums of files as soon as it opens. For one file it shows all of them and
/// compares them with one from somewhere else, for several it says which ones are the same, and a
/// list of checksums is compared with the files that it names.
class ChecksumsDialog : public Dialog {
    Q_OBJECT

public:
    /// `folder`: the names in a new list are seen from here. `claims`: what a list says about the
    /// files, one for each of them; then they are checked.
    ChecksumsDialog(QWidget *window, QList<QByteArray> files, const QByteArray &folder,
                    QList<Checksums::Claim> claims = {});
    ~ChecksumsDialog() override;

    void openHere();
    /// Without a field if there are several files.
    TextField *field() const { return m_field; }
    SumList *files() const { return m_list; }
    Label *verdict() const { return m_verdict; }
    bool isDone() const { return m_isDone; }

signals:
    /// Somebody wants a file with these.
    void save(const QByteArray &list, const QString &stem, const QString &ending);

private:
    enum class Purpose { One, Several, Check };
    /// A list beside the file that says something about it.
    struct Beside {
        QString list;
        Checksums::Sum sum;
    };
    struct Row {
        Label *text;
        IconButton *copy;
    };

    void addRows();
    QByteArray nameFromFolder(const QByteArray &path) const;
    QByteArray list(int way) const;
    void start();
    void take(int index, const Checksums::Counted &counted);
    void updateAll();
    void judgeOne();
    void judgeSeveral();
    void judgeList();
    void say(const QString &text, Ink ink);

    QList<QByteArray> m_files;
    QByteArray m_folder;
    QList<Checksums::Claim> m_claims;
    Purpose m_purpose;
    QList<Beside> m_beside;
    QList<std::optional<Checksums::Counted>> m_counted;
    std::shared_ptr<Checksums::Progress> m_progress;
    quint64 m_total = 0;
    bool m_isDone = false;
    QTimer m_look;
    std::array<Row, Checksums::ways> m_rows{};
    TextField *m_field = nullptr;
    SumList *m_list = nullptr;
    Label *m_verdict;
    Button *m_save = nullptr;
    Button *m_copyAll = nullptr;
};
