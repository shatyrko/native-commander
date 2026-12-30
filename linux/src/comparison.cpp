#include "comparison.h"

#include <QFuture>
#include <QPromise>
#include <QThreadPool>

namespace {

constexpr int lookEvery = 60;

const uint8_t *bytesOf(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t lengthOf(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

Comparison::Side sideFrom(const NcSide &side) {
    return {side.is_there, side.is_there && side.kind == NC_KIND_FOLDER, side.size, side.files,
            side.modified};
}

} // namespace

Comparison::Comparison(const QByteArray &left, const QByteArray &right, bool contents,
                       const QString &without, QObject *parent)
    : QObject(parent) {
    m_timer.setInterval(lookEvery);
    connect(&m_timer, &QTimer::timeout, this, &Comparison::look);
    struct Begun {
        Handle handle;
        QString problem;
    };
    // A folder on a server can take a while to answer.
    auto promise = std::make_shared<QPromise<Begun>>();
    promise->future().then(this, [this](const Begun &begun) {
        m_handle = begun.handle;
        m_problem = begun.problem;
        if (m_handle) {
            nc_comparison_show(m_handle.get(), m_mask);
            nc_comparison_arrange(m_handle.get(), static_cast<uint32_t>(m_course), m_mirror);
            m_timer.start();
        }
        look();
    });
    QThreadPool::globalInstance()->start(
        [promise, left, right, contents, without = without.toUtf8()] {
            promise->start();
            NcError error;
            Begun begun;
            begun.handle = Handle(nc_comparison_start(bytesOf(left), lengthOf(left), bytesOf(right),
                                                      lengthOf(right), contents, bytesOf(without),
                                                      lengthOf(without), &error),
                                  nc_comparison_free);
            if (!begun.handle)
                begun.problem = QString::fromUtf8(error.message);
            promise->addResult(begun);
            promise->finish();
        });
}

Comparison::~Comparison() = default;

void Comparison::look() {
    const NcComparisonView view = nc_comparison_view(m_handle.get());
    State state;
    state.isRunning = view.running;
    state.isMatched = view.matched;
    state.files = view.files[0] + view.files[1];
    state.read =
        view.to_read == 0 ? 0 : static_cast<double>(view.read) / static_cast<double>(view.to_read);
    std::copy(std::begin(view.differences), std::end(view.differences), state.differences.begin());
    std::copy(std::begin(view.wishes), std::end(view.wishes), state.wishes.begin());
    state.newerLost = view.newer_lost;
    state.version = view.version;
    m_state = state;
    if (!state.isRunning)
        m_timer.stop();
    emit changed();
}

void Comparison::show(uint mask) {
    m_mask = mask;
    if (!m_handle)
        return;
    nc_comparison_show(m_handle.get(), mask);
    look();
}

qsizetype Comparison::count() const {
    return static_cast<qsizetype>(nc_comparison_count(m_handle.get()));
}

QList<Comparison::Line> Comparison::lines(qsizetype from, qsizetype count) const {
    const std::unique_ptr<NcComparisonLines, decltype(&nc_comparison_lines_free)> found(
        nc_comparison_lines(m_handle.get(), static_cast<size_t>(from), static_cast<size_t>(count)),
        nc_comparison_lines_free);
    QList<Line> lines;
    if (!found)
        return lines;
    lines.reserve(static_cast<qsizetype>(found->count));
    for (size_t i = 0; i < found->count; ++i) {
        const NcComparisonLine &line = found->lines[i];
        lines.append({QByteArray(reinterpret_cast<const char *>(line.below.bytes),
                                 static_cast<qsizetype>(line.below.length)),
                      sideFrom(line.left), sideFrom(line.right),
                      static_cast<Difference>(line.difference), static_cast<Wish>(line.wish),
                      line.is_open});
    }
    return lines;
}

void Comparison::arrange(Course course, bool mirror) {
    m_course = course;
    m_mirror = mirror;
    if (!m_handle)
        return;
    nc_comparison_arrange(m_handle.get(), static_cast<uint32_t>(course), mirror);
    look();
}

qsizetype Comparison::wish(const QList<qsizetype> &shown, Wish wish) {
    const QList<size_t> numbers(shown.cbegin(), shown.cend());
    const size_t fits =
        nc_comparison_wish(m_handle.get(), numbers.constData(), static_cast<size_t>(numbers.size()),
                           static_cast<uint32_t>(wish));
    look();
    return static_cast<qsizetype>(fits);
}

void Comparison::wishNext(qsizetype shown) {
    nc_comparison_wish_next(m_handle.get(), static_cast<size_t>(shown));
    look();
}

Operations::PlanId Comparison::plan(Operations &operations, Hand to, Operations::Check check,
                                    QString *problem) const {
    return operations.plan(m_handle.get(), static_cast<uint32_t>(to), check, problem);
}

QList<QByteArray> Comparison::unwanted(Hand hand) const {
    const NcBytes found = nc_comparison_unwanted(m_handle.get(), static_cast<uint32_t>(hand));
    if (found.length == 0)
        return {};
    const QByteArray list(reinterpret_cast<const char *>(found.data),
                          static_cast<qsizetype>(found.length));
    nc_bytes_free(found);
    return list.split('\0');
}
