#include "file_panel.h"

#include "format.h"
#include "theme.h"

#include <QBoxLayout>

using namespace Qt::StringLiterals;

FilePanel::FilePanel(QWidget *parent)
    : QWidget(parent), m_view(new FileView(this)), m_title(new Label({}, 14, Weight::Bold)),
      m_count(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_views(new Choice({tr("Page"), tr("Source")}, 0)),
      m_smaller(new IconButton(Icon::Minus, tr("Zoom Out  -"))),
      m_larger(new IconButton(Icon::Plus, tr("Zoom In  +"))), m_open(new Button(tr("Open"))),
      m_close(new IconButton(Icon::X, tr("Close  Esc"))),
      m_facts(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_hint(new Label({}, 12, Weight::Normal, Ink::Quiet)), m_top(new QHBoxLayout) {
    m_close->setDanger(true);
    m_close->setRound(true);
    m_views->setFocusPolicy(Qt::NoFocus);
    m_open->setFocusPolicy(Qt::NoFocus);
    // Nothing here may make the panel wider than its place; the name is cut instead.
    m_title->setMinimumWidth(1);
    m_facts->setMinimumWidth(1);

    m_top->setSpacing(px(4));
    m_top->addWidget(m_title, 1);
    m_top->addWidget(m_count);
    m_top->addSpacing(px(8));
    m_top->addWidget(m_views);
    m_top->addWidget(m_smaller);
    m_top->addWidget(m_larger);
    m_top->addSpacing(px(4));
    m_top->addWidget(m_open);
    m_top->addWidget(m_close);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_facts, 1);
    bottom->addWidget(m_hint);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(px(16), px(8), px(10), px(8));
    all->setSpacing(px(8));
    all->addLayout(m_top);
    all->addWidget(m_view, 1);
    all->addLayout(bottom);

    connect(m_open, &Button::clicked, this,
            [this] { isLocked() ? emit unlockWanted() : emit openWanted(); });
    connect(m_close, &IconButton::clicked, this, &FilePanel::closeWanted);
    connect(m_smaller, &IconButton::clicked, this, [this] { m_view->zoom(-1); });
    connect(m_larger, &IconButton::clicked, this, [this] { m_view->zoom(1); });
    connect(m_views, &Choice::chosen, this,
            [this](int index) { m_view->setSourceShown(index == 1); });
    connect(m_view, &FileView::changed, this, &FilePanel::updateAll);
    connect(m_view, &FileView::factsChanged, this, &FilePanel::updateFacts);
    updateAll();
}

void FilePanel::setPath(const QByteArray &path, const QString &count) {
    m_path = path;
    m_count->setText(count);
    updateTitle();
}

void FilePanel::addButton(QWidget *button) {
    m_top->insertWidget(m_top->count() - 1, button);
}

void FilePanel::setHint(const QString &hint) {
    m_hint->setText(hint);
}

void FilePanel::switchView() {
    if (m_view->hasSource()) {
        m_view->setSourceShown(!m_view->isSourceShown());
        m_views->setCurrent(m_view->isSourceShown() ? 1 : 0);
    }
}

QSize FilePanel::around() const {
    return {px(26), px(88)};
}

int FilePanel::titleHeight() const {
    return px(52);
}

bool FilePanel::isLocked() const {
    return m_view->shown() && m_view->shown()->isLocked;
}

void FilePanel::updateAll() {
    m_open->setText(isLocked() ? tr("Enter Password…") : tr("Open"));
    m_views->setVisible(m_view->hasSource());
    m_smaller->setVisible(m_view->canZoom());
    m_larger->setVisible(m_view->canZoom());
    m_open->setVisible(!m_path.isEmpty());
    updateTitle();
    updateFacts();
}

void FilePanel::updateTitle() {
    layout()->activate();
    m_title->setText(QFontMetrics(m_title->font())
                         .elidedText(readable(nameOf(m_path)), Qt::ElideMiddle, m_title->width()));
}

void FilePanel::updateFacts() {
    m_facts->setText(
        QFontMetrics(m_facts->font())
            .elidedText(m_view->facts().join(u"   ·   "_s), Qt::ElideRight, m_facts->width()));
}

void FilePanel::resizeEvent(QResizeEvent *) {
    updateTitle();
    updateFacts();
}
