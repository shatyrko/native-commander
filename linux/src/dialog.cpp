#include "dialog.h"

#include "theme.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <utility>

using namespace Qt::StringLiterals;

namespace {

int openDialogs = 0;

/// The card itself. It is a widget of its own so that a click on it does not count as one beside
/// it.
class Card : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(colors.raised);
        painter.setPen(QPen(colors.tint(0.14), 1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(16), px(16));
    }
};

} // namespace

Dialog::Dialog(QWidget *window, const QString &title, int width)
    : QWidget(window), m_window(window), m_card(new Card(this)),
      m_title(new Label(title, 16, Weight::Bold)),
      m_close(new IconButton(Icon::X, tr("Close  Esc"))) {
    ++openDialogs;
    setFocusPolicy(Qt::StrongFocus);
    m_close->setDanger(true);
    m_close->setRound(true);
    connect(m_close, &IconButton::clicked, this, &Dialog::done);

    m_body = new QVBoxLayout;
    m_body->setSpacing(px(10));
    m_buttons = new QHBoxLayout;
    m_buttons->setSpacing(px(8));
    m_buttons->addStretch(1);
    auto *top = new QHBoxLayout;
    top->addWidget(m_title, 1);
    top->addWidget(m_close);
    auto *all = new QVBoxLayout(m_card);
    all->setContentsMargins(px(22), px(14), px(16), px(18));
    all->setSpacing(px(12));
    all->addLayout(top);
    auto *inside = new QVBoxLayout;
    inside->setContentsMargins(0, 0, px(6), 0);
    inside->setSpacing(px(18));
    inside->addLayout(m_body, 1);
    inside->addLayout(m_buttons);
    all->addLayout(inside, 1);
    m_card->setFixedWidth(qMin(px(width), window->width() - px(40)));
    window->installEventFilter(this);
}

Dialog::~Dialog() {
    leave();
}

/// It lives a little longer than it is open.
void Dialog::leave() {
    if (std::exchange(m_open, false))
        --openDialogs;
}

bool Dialog::isAnyOpen() {
    return openDialogs > 0;
}

void Dialog::setTitle(const QString &title) {
    m_title->setText(title);
}

Button *Dialog::addButton(const QString &text, Button::Kind kind, std::function<void()> run) {
    auto *button = new Button(text, kind);
    connect(button, &Button::clicked, this, std::move(run));
    m_buttons->addWidget(button);
    if (!m_default && kind != Button::Kind::Usual)
        m_default = button;
    return button;
}

void Dialog::addBesideButtons(QWidget *widget) {
    m_buttons->insertWidget(0, widget);
}

void Dialog::setExtraKey(int key, std::function<void()> run) {
    m_extraKeys.insert(key, std::move(run));
}

bool Dialog::event(QEvent *event) {
    // The keys of the commands do nothing while a dialog is open.
    if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void Dialog::open(QWidget *focus) {
    m_before = m_window->focusWidget();
    setGeometry(m_window->rect());
    show();
    raise();
    place();
    (focus ? focus : this)->setFocus();
}

void Dialog::done() {
    if (m_before)
        m_before->setFocus();
    hide();
    leave();
    deleteLater();
    emit closed();
}

void Dialog::place() {
    // Before that it has no size of its own that would mean anything.
    if (!isVisible())
        return;
    m_card->setMaximumHeight(height() - px(24));
    m_card->adjustSize();
    QSize size = m_card->size();
    // The size of its own knows nothing about lines that wrap at this width.
    if (m_card->layout()->hasHeightForWidth())
        size.setHeight(m_card->layout()->totalHeightForWidth(size.width()));
    size = size.boundedTo({width(), height() - px(24)});
    // A little above the middle, where the eyes are.
    QPoint at((width() - size.width()) / 2, (height() - size.height()) * 2 / 5);
    at += m_moved;
    at.setX(qBound(px(80) - size.width(), at.x(), width() - px(80)));
    at.setY(qBound(0, at.y(), qMax(0, height() - px(48))));
    m_card->setGeometry(QRect(at, size));
}

void Dialog::paintEvent(QPaintEvent *) {
    QPainter(this).fillRect(rect(), QColor(0, 0, 0, Theme::the().colors().dark ? 120 : 70));
}

void Dialog::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        done();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_default && m_default->isEnabled())
            emit m_default->clicked();
        return;
    }
    if (const auto extra = m_extraKeys.constFind(event->key()); extra != m_extraKeys.cend()) {
        (*extra)();
        return;
    }
    // Nothing goes on to the window behind.
    event->accept();
}

bool Dialog::focusNextPrevChild(bool next) {
    QWidget *const start = focusWidget() ? focusWidget() : this;
    QWidget *widget = start;
    do {
        widget = next ? widget->nextInFocusChain() : widget->previousInFocusChain();
        if (widget != this && isAncestorOf(widget) && widget->isVisibleTo(this) &&
            widget->isEnabled() && widget->focusPolicy() & Qt::TabFocus) {
            widget->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
            break;
        }
    } while (widget != start);
    return true;
}

void Dialog::mousePressEvent(QMouseEvent *event) {
    const QRect card = m_card->geometry();
    const QRect title(card.topLeft(), QSize(card.width(), px(56)));
    m_grabbed = event->button() == Qt::LeftButton && title.contains(event->position().toPoint());
    m_grabbedAt = event->position().toPoint() - m_moved;
}

void Dialog::mouseMoveEvent(QMouseEvent *event) {
    if (!m_grabbed)
        return;
    m_moved = event->position().toPoint() - m_grabbedAt;
    place();
}

void Dialog::mouseReleaseEvent(QMouseEvent *) {
    m_grabbed = false;
}

bool Dialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        place();
    }
    return QWidget::eventFilter(watched, event);
}

// ---- Small dialogs ----

void askForText(QWidget *window, const QString &title, const QString &label, const QString &text,
                const QString &button, std::function<QString(const QString &)> check,
                std::function<void(const QString &)> accepted, const QString &hint) {
    auto *dialog = new Dialog(window, title, 460);
    auto *field = new TextField(text);
    auto *problem = new Label(hint, 12, Weight::Normal, Ink::Second);
    problem->setWordWrap(true);
    if (!label.isEmpty())
        dialog->body()->addWidget(new Label(label, 13, Weight::Medium, Ink::Second));
    dialog->body()->addWidget(field);
    dialog->body()->addWidget(problem);

    dialog->addButton(Dialog::tr("Cancel"), Button::Kind::Usual, [dialog] { dialog->done(); });
    const auto accept = [=] {
        const QString wrong = check ? check(field->text()) : QString();
        if (!wrong.isEmpty()) {
            problem->setText(wrong);
            problem->setInk(Ink::Danger);
            return;
        }
        const QString value = field->text();
        dialog->done();
        accepted(value);
    };
    dialog->addButton(button, Button::Kind::Main, accept);
    QObject::connect(field, &QLineEdit::textEdited, dialog, [=] {
        problem->setText(hint);
        problem->setInk(Ink::Second);
    });
    dialog->open(field);
    field->selectAll();
}

void askToConfirm(QWidget *window, const QString &title, const QString &text,
                  const QStringList &items, const QString &button, Button::Kind kind,
                  std::function<void()> accepted) {
    auto *dialog = new Dialog(window, title, 460);
    if (!text.isEmpty()) {
        auto *label = new Label(text, 14, Weight::Normal, Ink::Second);
        label->setWordWrap(true);
        dialog->body()->addWidget(label);
    }
    constexpr qsizetype most = 6;
    for (const QString &item : items.first(qMin(items.size(), most))) {
        auto *label = new Label(
            QFontMetrics(uiFont(14, Weight::Medium)).elidedText(item, Qt::ElideMiddle, px(400)), 14,
            Weight::Medium);
        dialog->body()->addWidget(label);
    }
    if (items.size() > most)
        dialog->body()->addWidget(new Label(Dialog::tr("and %1 more").arg(items.size() - most), 13,
                                            Weight::Normal, Ink::Second));
    dialog->addButton(Dialog::tr("Cancel"), Button::Kind::Usual, [dialog] { dialog->done(); });
    Button *main = dialog->addButton(button, kind, [dialog, accepted = std::move(accepted)] {
        dialog->done();
        accepted();
    });
    dialog->open(main);
}

void showProblem(QWidget *window, const QString &title, const QString &text) {
    auto *dialog = new Dialog(window, title, 460);
    auto *label = new Label(text, 14, Weight::Normal, Ink::Second);
    label->setWordWrap(true);
    dialog->body()->addWidget(label);
    Button *button =
        dialog->addButton(Dialog::tr("OK"), Button::Kind::Main, [dialog] { dialog->done(); });
    dialog->open(button);
}
