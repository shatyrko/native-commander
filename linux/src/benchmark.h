#pragma once

#include "main_window.h"
#include "stopwatch.h"

#include <QObject>

#include <vector>

/// Measures a real window with a real folder and prints the result. The macOS version does the same
/// steps and prints the same report.
class Benchmark : public QObject {
    Q_OBJECT

public:
    struct Options {
        QByteArray folder;
        double scrollSeconds = 3;
        bool json = false;
    };

    /// `sinceStart` runs since the start of the program.
    Benchmark(MainWindow &window, Options options, Stopwatch sinceStart);

    /// Ends the program with 0, or with 1 if the folder or the window did not appear.
    void start();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Line {
        QString name;
        std::vector<double> milliseconds;
    };
    struct Scroll {
        QString name;
        /// The distance to scroll in one second, in pixels.
        double speed = 0;
        std::vector<double> intervals;
        std::vector<double> work;
    };

    void onPainted();
    void measureSorting();
    void measureFiltering();
    void startScroll(const QString &name, double speed);
    void onFrame();
    void scrollStep();
    void finishScroll();
    void nextScroll();
    double refreshRate() const;
    void print() const;
    QString table() const;
    QString json() const;
    QString platform() const;
    static void fail(const QString &message);

    MainWindow &m_window;
    Options m_options;
    Stopwatch m_sinceStart;

    enum class Phase { Opening, Commands, Scrolling, Done };
    Phase m_phase = Phase::Opening;
    double m_filled = 0;
    int m_visibleRows = 0;
    std::vector<Line> m_lines;
    std::vector<Scroll> m_scrolls;
    Stopwatch m_scrollTime;
    Stopwatch m_sinceFrame;
};
