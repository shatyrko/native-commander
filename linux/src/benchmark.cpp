#include "benchmark.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QScrollBar>
#include <QSysInfo>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr int rounds = 5;
constexpr int patienceMilliseconds = 60'000;

double median(std::vector<double> values) {
    if (values.empty())
        return 0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

double worst(const std::vector<double> &values) {
    return values.empty() ? 0 : *std::max_element(values.begin(), values.end());
}

QString fixed(double value, int decimals = 2) {
    return QString::number(value, 'f', decimals);
}

} // namespace

Benchmark::Benchmark(MainWindow &window, Options options, Stopwatch sinceStart)
    : m_window(window), m_options(std::move(options)), m_sinceStart(sinceStart) {}

void Benchmark::start() {
    connect(m_window.active(), &Pane::opened, this, [](const QString &error) {
        if (!error.isEmpty())
            fail(error);
    });
    connect(m_window.list(), &FileList::painted, this, &Benchmark::onPainted);
    // A window that is covered or minimised is not drawn, and would be waited for forever.
    QTimer::singleShot(patienceMilliseconds, this,
                       [] { fail(QStringLiteral("the window was not drawn; is it visible?")); });
    // The other pane shows the same folder: this is what two panes cost.
    m_window.start(m_options.folder, m_options.folder);
}

void Benchmark::onPainted() {
    const FileList *list = m_window.list();
    if (m_phase != Phase::Opening || !list->listing() || list->listing()->count() == 0)
        return;
    m_filled = m_sinceStart.milliseconds();
    m_visibleRows = list->linesOnScreen();
    m_phase = Phase::Commands;
    // Not inside of the paint event: the commands paint the view themselves.
    QTimer::singleShot(0, this, [this] {
        measureSorting();
        measureFiltering();
        m_window.windowHandle()->installEventFilter(this);
        nextScroll();
    });
}

/// From the click on a header until the rows are drawn again.
void Benchmark::measureSorting() {
    FileList *view = m_window.list();
    const auto measure = [&](const QString &name, Column column) {
        Line up{QStringLiteral("sort by %1, up").arg(name), {}};
        Line down{QStringLiteral("sort by %1, down").arg(name), {}};
        for (int round = 0; round < rounds; ++round) {
            for (const auto order : {Qt::DescendingOrder, Qt::AscendingOrder}) {
                const Stopwatch stopwatch;
                view->sortBy(column, order);
                view->viewport()->repaint();
                (order == Qt::AscendingOrder ? up : down)
                    .milliseconds.push_back(stopwatch.milliseconds());
            }
        }
        m_lines.push_back(up);
        m_lines.push_back(down);
    };
    measure(QStringLiteral("name"), Column::Name);
    measure(QStringLiteral("size"), Column::Size);
    measure(QStringLiteral("modified"), Column::Modified);
    measure(QStringLiteral("kind"), Column::Kind);
    view->sortBy(Column::Name, Qt::AscendingOrder);
}

/// From a change of the text until the rows are drawn again.
void Benchmark::measureFiltering() {
    const auto measure = [&](const QString &name, const QString &text) {
        Line line{QStringLiteral("filter, %1").arg(name), {}};
        for (int round = 0; round < rounds; ++round) {
            m_window.filter()->clear();
            const Stopwatch stopwatch;
            m_window.filter()->setText(text);
            m_window.list()->viewport()->repaint();
            line.milliseconds.push_back(stopwatch.milliseconds());
        }
        m_lines.push_back(line);
    };
    measure(QStringLiteral("a letter"), QStringLiteral("e"));
    measure(QStringLiteral("a word"), QStringLiteral("report"));
    measure(QStringLiteral("no match"), QStringLiteral("zzzz"));
    m_window.filter()->clear();
}

void Benchmark::startScroll(const QString &name, double speed) {
    m_scrolls.push_back({name, speed, {}, {}});
    m_window.list()->verticalScrollBar()->setValue(0);
    m_window.list()->viewport()->repaint();
    m_phase = Phase::Scrolling;
    m_scrollTime = Stopwatch();
    m_sinceFrame = Stopwatch();
    scrollStep();
}

/// The window system answers QWindow::requestUpdate when it is time to draw the next frame. Asking
/// a widget to update would not wait for that, and would count frames that no screen ever shows.
bool Benchmark::eventFilter(QObject *watched, QEvent *event) {
    if (m_phase != Phase::Scrolling || event->type() != QEvent::UpdateRequest ||
        watched != m_window.windowHandle())
        return QObject::eventFilter(watched, event);
    onFrame();
    return true;
}

void Benchmark::onFrame() {
    m_scrolls.back().intervals.push_back(m_sinceFrame.milliseconds());
    m_sinceFrame = Stopwatch();
    if (m_scrollTime.milliseconds() < m_options.scrollSeconds * 1000)
        scrollStep();
    else
        finishScroll();
}

/// Moves the list to where it should be by now and draws what has changed.
void Benchmark::scrollStep() {
    const Stopwatch stopwatch;
    Scroll &scroll = m_scrolls.back();
    QScrollBar *bar = m_window.list()->verticalScrollBar();
    // Down and up again, so that a short list does not end before the time is over.
    const double range = std::max(1, bar->maximum());
    const double way = std::fmod(m_scrollTime.milliseconds() / 1000 * scroll.speed, 2 * range);
    bar->setValue(static_cast<int>(way <= range ? way : 2 * range - way));
    // The view has asked for an update; deliver it now, so that its whole cost is measured.
    QCoreApplication::sendPostedEvents(&m_window, QEvent::UpdateRequest);
    scroll.work.push_back(stopwatch.milliseconds());
    m_window.windowHandle()->requestUpdate();
}

void Benchmark::finishScroll() {
    m_phase = Phase::Commands;
    nextScroll();
}

/// Every view slowly and fast. In the grid the pictures are made and drawn on the way.
void Benchmark::nextScroll() {
    const auto view = [this](FileList::View wanted) {
        m_window.active()->setView(wanted);
        QCoreApplication::processEvents();
    };
    const auto whole = [this] {
        return m_window.list()->verticalScrollBar()->maximum() / m_options.scrollSeconds;
    };
    switch (m_scrolls.size()) {
    case 0:
        return startScroll(QStringLiteral("slow, like a wheel"), 2'000);
    case 1:
        return startScroll(QStringLiteral("fast, the whole list"), whole());
    case 2:
        view(FileList::View::Grid);
        return startScroll(QStringLiteral("the grid, slow"), 2'000);
    case 3:
        return startScroll(QStringLiteral("the grid, fast"), whole());
    case 4:
        view(FileList::View::Columns);
        return startScroll(QStringLiteral("columns, slow"), 2'000);
    default:
        m_phase = Phase::Done;
        print();
        QCoreApplication::exit(0);
    }
}

double Benchmark::refreshRate() const {
    const QScreen *screen = m_window.screen();
    return screen && screen->refreshRate() > 1 ? screen->refreshRate() : 60;
}

QString Benchmark::platform() const {
    return QStringLiteral("Qt %1, %2, %3 Hz")
        .arg(QLatin1StringView(qVersion()), QGuiApplication::platformName(),
             QString::number(qRound(refreshRate())));
}

void Benchmark::print() const {
    const QByteArray text = (m_options.json ? json() : table()).toUtf8();
    std::fwrite(text.constData(), 1, static_cast<size_t>(text.size()), stdout);
    std::fflush(stdout);
}

QString Benchmark::table() const {
    const auto cell = [](double value) {
        return (fixed(value) + QStringLiteral(" ms")).rightJustified(12);
    };
    const auto name = [](const QString &text) { return text.leftJustified(30); };

    QString out = QStringLiteral("Window: %1 entries, %2 rows visible (%3)\n")
                      .arg(m_window.list()->listing()->total())
                      .arg(m_visibleRows)
                      .arg(platform());
    out += name({}) + QStringLiteral("      median       worst\n");
    out += name(QStringLiteral("start to filled window")) + cell(m_filled) + u'\n';
    out += name(QStringLiteral("  of that, reading the folder")) +
           cell(m_window.active()->readMilliseconds()) + u'\n';
    for (const Line &line : m_lines)
        out += name(line.name) + cell(median(line.milliseconds)) + cell(worst(line.milliseconds)) +
               u'\n';

    out += name(QStringLiteral("Scrolling")) +
           QStringLiteral("      frames  late       every       worst        work       worst\n");
    for (const Scroll &scroll : m_scrolls) {
        const double limit = 1.5 * 1000 / refreshRate();
        const auto late = std::count_if(scroll.intervals.begin(), scroll.intervals.end(),
                                        [=](double interval) { return interval > limit; });
        out += name(scroll.name) + QString::number(scroll.intervals.size()).rightJustified(12) +
               QString::number(late).rightJustified(6) + cell(median(scroll.intervals)) +
               cell(worst(scroll.intervals)) + cell(median(scroll.work)) +
               cell(worst(scroll.work)) + u'\n';
    }
    return out;
}

/// All names are made in this file from plain letters, so nothing has to be escaped.
QString Benchmark::json() const {
    QStringList lines;
    for (const Line &line : m_lines)
        lines << QStringLiteral("    {\"name\": \"%1\", \"median_ms\": %2, \"worst_ms\": %3}")
                     .arg(line.name, fixed(median(line.milliseconds), 3),
                          fixed(worst(line.milliseconds), 3));
    QStringList scrolls;
    for (const Scroll &scroll : m_scrolls) {
        const double limit = 1.5 * 1000 / refreshRate();
        const auto late = std::count_if(scroll.intervals.begin(), scroll.intervals.end(),
                                        [=](double interval) { return interval > limit; });
        scrolls << QStringLiteral(
                       "    {\"name\": \"%1\", \"frames\": %2, \"late\": %3, "
                       "\"interval_median_ms\": %4, "
                       "\"interval_worst_ms\": %5, \"work_median_ms\": %6, \"work_worst_ms\": %7}")
                       .arg(scroll.name, QString::number(scroll.intervals.size()),
                            QString::number(late), fixed(median(scroll.intervals), 3),
                            fixed(worst(scroll.intervals), 3), fixed(median(scroll.work), 3),
                            fixed(worst(scroll.work), 3));
    }
    return QStringLiteral("{\n  \"benchmark\": \"window\",\n  \"system\": \"linux-%1\",\n  "
                          "\"toolkit\": \"%2\",\n"
                          "  \"entries\": %3,\n  \"rows_visible\": %4,\n  \"filled_ms\": %5,\n  "
                          "\"read_ms\": %6,\n"
                          "  \"results\": [\n%7\n  ],\n  \"scrolling\": [\n%8\n  ]\n}\n")
        .arg(QSysInfo::currentCpuArchitecture(), platform(),
             QString::number(m_window.list()->listing()->total()), QString::number(m_visibleRows),
             fixed(m_filled, 3), fixed(m_window.active()->readMilliseconds(), 3),
             lines.join(QStringLiteral(",\n")), scrolls.join(QStringLiteral(",\n")));
}

void Benchmark::fail(const QString &message) {
    std::fprintf(stderr, "native-commander: %s\n", qUtf8Printable(message));
    QCoreApplication::exit(1);
}
