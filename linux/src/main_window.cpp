#include "main_window.h"

#include <QAction>
#include <QFile>
#include <QFuture>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPromise>
#include <QStatusBar>
#include <QThreadPool>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_view(new FileView), m_filter(new QLineEdit), m_path(new QLabel),
      m_status(new QLabel) {
    m_filter->setPlaceholderText(tr("Filter by name"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(280);
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_path->setTextFormat(Qt::PlainText);
    m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto *top = new QHBoxLayout;
    top->addWidget(m_path, 1);
    top->addWidget(m_filter);

    auto *layout = new QVBoxLayout;
    layout->addLayout(top);
    layout->addWidget(m_view);
    auto *content = new QWidget;
    content->setLayout(layout);
    setCentralWidget(content);
    statusBar()->addWidget(m_status, 1);

    m_view->setModel(&m_model);
    QHeaderView *header = m_view->header();
    header->setSectionResizeMode(FileModel::Name, QHeaderView::Stretch);
    header->resizeSection(FileModel::Size, 100);
    header->resizeSection(FileModel::Modified, 170);
    header->resizeSection(FileModel::Kind, 110);

    connect(m_filter, &QLineEdit::textChanged, this, &MainWindow::applyFilter);
    connect(&m_model, &QAbstractItemModel::layoutChanged, this, &MainWindow::updateStatus);

    const auto shortcut = [this](const QKeySequence &keys, auto &&reaction) {
        auto *action = new QAction(this);
        action->setShortcut(keys);
        connect(action, &QAction::triggered, this, reaction);
        addAction(action);
    };
    shortcut(QKeySequence::Find, [this] { m_filter->setFocus(Qt::ShortcutFocusReason); });
    shortcut(Qt::Key_Escape, [this] {
        m_filter->clear();
        m_view->setFocus();
    });
    shortcut(QKeySequence::Close, [this] { close(); });
    shortcut(QKeySequence::Quit, [this] { close(); });

    resize(1000, 700);
    m_view->setFocus();
}

void MainWindow::openFolder(const QByteArray &path) {
    const QString name = QFile::decodeName(path);
    setWindowTitle(name + tr(" – Native Commander"));
    m_path->setText(name);
    m_status->setText(tr("Reading ..."));

    const int request = ++m_request;
    auto promise = std::make_shared<QPromise<Listing::Opened>>();
    // `then` with a context runs on the thread of the window, and not at all if the window is gone.
    promise->future().then(this, [this, request](const Listing::Opened &result) {
        if (request == m_request)
            present(result);
    });
    QThreadPool::globalInstance()->start([promise, path] {
        promise->start();
        promise->addResult(Listing::open(path));
        promise->finish();
    });
}

void MainWindow::present(const Listing::Opened &result) {
    m_readMilliseconds = result.milliseconds;
    if (result.listing && !m_filter->text().isEmpty())
        result.listing->filter(m_filter->text());
    m_model.setListing(result.listing);
    const QHeaderView *header = m_view->header();
    // A new listing is in name order already.
    if (header->sortIndicatorSection() != FileModel::Name ||
        header->sortIndicatorOrder() != Qt::AscendingOrder)
        m_model.sort(header->sortIndicatorSection(), header->sortIndicatorOrder());
    m_view->setCurrentIndex(m_model.index(0, FileModel::Name));

    if (result.listing)
        updateStatus();
    else
        m_status->setText(tr("Cannot read this folder: %1").arg(result.error));
    emit opened(result.error);
}

void MainWindow::applyFilter(const QString &text) {
    const auto current = m_model.idAt(m_view->currentIndex());
    m_model.setFilter(text);
    QModelIndex index = current ? m_model.indexOfId(*current) : QModelIndex();
    if (!index.isValid())
        index = m_model.index(0, FileModel::Name);
    m_view->setCurrentIndex(index);
    updateStatus();
}

void MainWindow::updateStatus() {
    const Listing *listing = m_model.listing();
    if (!listing)
        return;
    const QLocale locale;
    const auto number = [&](size_t count) { return locale.toString(qulonglong(count)); };
    const auto time = [&](double milliseconds) {
        return tr("%1 ms").arg(locale.toString(milliseconds, 'f', 1));
    };

    QStringList parts;
    parts << tr("%1 entries, %2 folders")
                 .arg(number(listing->total()), number(listing->totalFolders()));
    if (!m_filter->text().isEmpty())
        parts << tr("%1 shown").arg(number(listing->count()));
    if (!listing->isComplete())
        parts << tr("the folder could not be read to its end");
    parts << tr("read in %1").arg(time(m_readMilliseconds));
    if (m_model.lastSortMilliseconds() > 0)
        parts << tr("sorted in %1").arg(time(m_model.lastSortMilliseconds()));
    if (m_model.lastFilterMilliseconds() > 0)
        parts << tr("filtered in %1").arg(time(m_model.lastFilterMilliseconds()));
    m_status->setText(parts.join(QStringLiteral("   ·   ")));
}
