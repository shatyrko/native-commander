#include "quick_view.h"

#include "file_list.h"
#include "format.h"
#include "latin_key.h"
#include "shelf_view.h"
#include "theme.h"

#include <QBoxLayout>
#include <QKeyEvent>
#include <QPainter>

using namespace Qt::StringLiterals;

namespace {

constexpr int openingTime = 200;
constexpr int closingTime = 140;

class ViewCard : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(colors.raised);
        painter.setPen(QPen(colors.tint(0.14), 1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(14), px(14));
    }
};

QString positionOf(qint64 index, qint64 count) {
    return QuickView::tr("%1 of %2").arg(formatCount(index + 1), formatCount(count));
}

QRect inWindow(const QAbstractScrollArea *area, const QRect &icon, const QWidget *window) {
    if (!icon.isValid())
        return {};
    return {area->viewport()->mapTo(window, icon.topLeft()), icon.size()};
}

/// The list goes along with its cursor.
class ViewedInList : public ViewedFiles {
public:
    explicit ViewedInList(FileList *list) : m_list(list) {}

    QByteArray path() const override {
        return m_list && m_list->cursor() ? joined(m_list->folder(), m_list->cursorPath())
                                          : QByteArray();
    }
    QString position() const override {
        if (!m_list || !m_list->listing() || !m_list->cursor())
            return {};
        const auto row = m_list->listing()->rowOfId(*m_list->cursor());
        return row ? positionOf(static_cast<qint64>(*row),
                                static_cast<qint64>(m_list->listing()->count()))
                   : QString();
    }
    bool go(int by) override { return m_list && m_list->moveCursor(by); }
    bool isPane() const override { return true; }
    QByteArray beside(int direction) const override {
        if (!m_list || !m_list->listing())
            return {};
        const QByteArray next = m_list->pathBeside(direction);
        const auto id = m_list->listing()->find(next);
        const bool quick = id && m_list->listing()->isQuick(*id);
        return quick ? joined(m_list->folder(), next) : QByteArray();
    }
    QRect icon(const QWidget *window) const override {
        return m_list ? inWindow(m_list, m_list->cursorIconRect(), window) : QRect();
    }

private:
    QPointer<FileList> m_list;
};

class ViewedOnShelf : public ViewedFiles {
public:
    explicit ViewedOnShelf(ShelfView *view) : m_view(view) {}

    QByteArray path() const override { return m_view ? m_view->cursor() : QByteArray(); }
    QString position() const override {
        return m_view ? positionOf(m_view->position(), m_view->visibleCount()) : QString();
    }
    bool go(int by) override { return m_view && m_view->moveCursor(by); }
    bool isPane() const override { return false; }
    QByteArray beside(int direction) const override {
        return m_view ? m_view->beside(direction) : QByteArray();
    }
    QRect icon(const QWidget *window) const override {
        return m_view && m_view->isVisible() ? inWindow(m_view, m_view->iconRect(), window)
                                             : QRect();
    }

private:
    QPointer<ShelfView> m_view;
};

} // namespace

std::unique_ptr<ViewedFiles> viewedIn(FileList *list) {
    return std::make_unique<ViewedInList>(list);
}

std::unique_ptr<ViewedFiles> viewedIn(ShelfView *view) {
    return std::make_unique<ViewedOnShelf>(view);
}

QuickView::QuickView(QWidget *window, std::unique_ptr<ViewedFiles> files)
    : QWidget(window), m_window(window), m_files(std::move(files)), m_card(new ViewCard(this)),
      m_panel(new FilePanel(m_card)),
      m_wideButton(new IconButton(Icon::OnePane, tr("Fill Window  F"))) {
    setFocusPolicy(Qt::StrongFocus);
    auto *all = new QVBoxLayout(m_card);
    all->setContentsMargins(0, 0, 0, 0);
    all->addWidget(m_panel);
    m_card->hide();
    m_panel->addButton(m_wideButton);
    updateHint();

    connect(m_panel, &FilePanel::closeWanted, this, &QuickView::done);
    connect(m_panel, &FilePanel::openWanted, this, &QuickView::openIt);
    connect(m_panel, &FilePanel::unlockWanted, this, [this] { emit unlockWanted(m_path); });
    connect(m_wideButton, &IconButton::clicked, this, [this] { setWide(!m_wide); });
    connect(m_panel->view(), &FileView::changed, this, &QuickView::presented);
    connect(m_panel->view(), &FileView::pathWanted, this, &QuickView::pathWanted);
    connect(m_panel->view(), &FileView::editingChanged, this, [this] {
        updateHint();
        if (!m_panel->isEditing() && !m_closing)
            setFocus();
    });
    window->installEventFilter(this);

    m_wait.setSingleShot(true);
    m_wait.setInterval(90);
    connect(&m_wait, &QTimer::timeout, this, &QuickView::look);
    connect(&m_motion, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
    connect(&m_motion, &QVariantAnimation::finished, this, [this] {
        m_moving = {};
        if (m_closing) {
            hide();
            deleteLater();
            return;
        }
        m_card->show();
        // A field that nobody sees cannot have the keys.
        if (m_panel->isEditing())
            m_panel->view()->editor()->takeKeys();
        update();
    });
}

QuickView::~QuickView() = default;

// ---- Going from file to file ----

void QuickView::open() {
    m_before = m_window->focusWidget();
    setGeometry(m_window->rect());
    show();
    raise();
    setFocus();
    look();
}

void QuickView::done() {
    if (m_closing)
        return;
    if (m_panel->isEditing()) {
        m_panel->leaveEditor([this] { done(); });
        return;
    }
    m_closing = true;
    m_wait.stop();
    if (m_before)
        m_before->setFocus();
    emit closed();
    if (m_opened) {
        move(false);
    } else {
        hide();
        deleteLater();
    }
}

void QuickView::openIt() {
    if (m_panel->isLocked()) {
        emit unlockWanted(m_path);
        return;
    }
    const QByteArray path = m_path;
    done();
    emit openWanted(path);
}

void QuickView::updateHint() {
    if (m_panel->isEditing()) {
        m_panel->setHint(tr("Ctrl+S  save     Esc  back to reading"));
        return;
    }
    if (m_panel->view()->mediaView()) {
        m_panel->setHint(
            tr("←  →  next file     P  pause     Shift+←  →  10 seconds     S  sound"));
        return;
    }
    if (shown() && shown()->kind == Preview::Kind::Model) {
        m_panel->setHint(tr("←  →  next file     Drag or Shift+arrows  turn     0  as at first"));
        return;
    }
    const bool folder = shown() && shown()->kind == Preview::Kind::Folder;
    m_panel->setHint(folder && followsPane()
                         ? tr("←  →  next file     Backspace  the folder around it     O  open")
                     : m_panel->view()->canEdit()
                         ? tr("←  →  next file     O  open     E  edit     F  fill the window")
                         : tr("←  →  next file     O  open     F  fill the window"));
}

void QuickView::catchUp() {
    if (!m_going && !m_closing && !m_panel->isEditing() && !m_files->path().isEmpty() &&
        m_files->path() != m_path)
        look();
}

void QuickView::go(int by, bool repeated) {
    m_going = true;
    const bool moved = m_files->go(by);
    m_going = false;
    if (!moved)
        return;
    m_direction = by;
    // A key that is held down goes past files without reading each of them.
    if (repeated) {
        nameIt();
        m_wait.start();
    } else {
        look();
    }
}

void QuickView::look() {
    if (m_files->path().isEmpty())
        return;
    m_wait.stop();
    nameIt();
    m_panel->view()->showFile(m_path);
}

/// The name of the file under the cursor, and which one it is.
void QuickView::nameIt() {
    if (const QByteArray path = m_files->path(); !path.isEmpty()) {
        m_path = path;
        m_panel->setPath(m_path, m_files->position());
    }
}

void QuickView::presented() {
    if (m_closing)
        return;
    updateHint();
    place();
    if (!m_opened)
        move(true);
    // The next file in the same direction is probably wanted next.
    if (const QByteArray next = m_files->beside(m_direction); shown() && !next.isEmpty())
        m_panel->view()->readAhead(next);
}

// ---- Size and motion ----

QRect QuickView::cardRect() const {
    const QSize most = size() - QSize(px(48), px(48));
    QSize wanted = most;
    if (!m_wide)
        wanted = (m_panel->view()->wantedSize(most - m_panel->around()) + m_panel->around())
                     .expandedTo({px(640), px(260)})
                     .boundedTo(most);
    QPoint at((width() - wanted.width()) / 2, (height() - wanted.height()) / 2);
    if (!m_wide)
        at += m_moved;
    at.setX(qBound(px(80) - wanted.width(), at.x(), width() - px(80)));
    at.setY(qBound(0, at.y(), qMax(0, height() - px(48))));
    return {at, wanted};
}

void QuickView::place() {
    m_card->setGeometry(cardRect());
    m_card->layout()->activate();
}

void QuickView::setWide(bool wide) {
    m_wide = wide;
    m_wideButton->setOn(wide);
    place();
}

/// Grows out of the icon of the file, and goes back into the one that was reached.
void QuickView::move(bool opening) {
    m_opened = true;
    const QRect icon = m_files->icon(m_window);
    m_from = icon.isValid() ? icon : QRect(rect().center(), QSize(1, 1));
    m_card->layout()->activate();
    m_moving = m_card->grab();
    m_card->hide();
    m_motion.stop();
    m_motion.setDuration(opening ? openingTime : closingTime);
    m_motion.setStartValue(opening ? 0.0 : 1.0);
    m_motion.setEndValue(opening ? 1.0 : 0.0);
    m_motion.setEasingCurve(opening ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    m_motion.start();
}

void QuickView::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    const double share =
        m_moving.isNull() ? (m_opened ? 1 : 0) : m_motion.currentValue().toDouble();
    const double dark = Theme::the().colors().dark ? 0.5 : 0.3;
    painter.fillRect(rect(), QColor::fromRgbF(0, 0, 0, static_cast<float>(dark * share)));
    if (m_moving.isNull())
        return;
    const QRectF to = m_card->geometry();
    const QRectF from = m_from;
    const auto between = [share](double a, double b) { return a + (b - a) * share; };
    const QRectF now(between(from.x(), to.x()), between(from.y(), to.y()),
                     between(from.width(), to.width()), between(from.height(), to.height()));
    painter.setOpacity(qMin(1.0, share * 2));
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawPixmap(now, m_moving, QRectF(m_moving.rect()));
}

// ---- Keys and the mouse ----

bool QuickView::event(QEvent *event) {
    // The keys of the commands do nothing while this is open.
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void QuickView::keyPressEvent(QKeyEvent *event) {
    event->accept();
    // The rest of the keys would do something else than whoever writes expects.
    if (m_panel->isEditing() || m_panel->view()->handleKey(event))
        return;
    switch (latinKey(event)) {
    case Qt::Key_Escape:
    case Qt::Key_Space:
        if (!event->isAutoRepeat())
            done();
        return;
    case Qt::Key_Left:
    case Qt::Key_Up:
        go(-1, event->isAutoRepeat());
        return;
    case Qt::Key_Right:
    case Qt::Key_Down:
        go(1, event->isAutoRepeat());
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_O:
        openIt();
        return;
    case Qt::Key_E:
        m_panel->view()->edit();
        return;
    case Qt::Key_Backspace:
        if (followsPane() && m_path != "/")
            emit pathWanted(parentOf(m_path));
        return;
    case Qt::Key_F4: {
        const QByteArray path = m_path;
        done();
        emit editWanted(path);
        return;
    }
    case Qt::Key_F:
        setWide(!m_wide);
        return;
    case Qt::Key_M:
        m_panel->switchView();
        return;
    default:
        return;
    }
}

void QuickView::mousePressEvent(QMouseEvent *event) {
    const QRect card = m_card->geometry();
    if (!card.contains(event->position().toPoint())) {
        done();
        return;
    }
    m_grabbed = event->button() == Qt::LeftButton &&
                event->position().y() < card.top() + m_panel->titleHeight() && !m_wide;
    m_grabbedAt = event->position().toPoint() - m_moved;
}

void QuickView::mouseMoveEvent(QMouseEvent *event) {
    if (!m_grabbed)
        return;
    m_moved = event->position().toPoint() - m_grabbedAt;
    m_card->setGeometry(cardRect());
}

void QuickView::mouseReleaseEvent(QMouseEvent *) {
    m_grabbed = false;
}

void QuickView::mouseDoubleClickEvent(QMouseEvent *event) {
    const QRect card = m_card->geometry();
    if (card.contains(event->position().toPoint()) &&
        event->position().y() < card.top() + m_panel->titleHeight())
        setWide(!m_wide);
}

bool QuickView::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        place();
    }
    return QWidget::eventFilter(watched, event);
}
