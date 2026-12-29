#include "key_set_dialog.h"

#include "theme.h"

#include <QKeyEvent>
#include <QPainter>

#include <memory>

using namespace Qt::StringLiterals;

namespace {

int rowHeight() {
    return px(28);
}

} // namespace

KeySetCards::KeySetCards(const Commands &commands, KeySet current) : m_current(current) {
    setFocusPolicy(Qt::StrongFocus);
    const auto card = [&commands](KeySet set, const QString &title, const QString &known,
                                  const QStringList &ids) {
        Card one{set, title, known, {}};
        for (const QString &id : ids)
            if (const Command *command = commands.find(id))
                one.keys.append({Commands::tellingKeyText(*command, set), command->title});
        return one;
    };
    m_cards = {
        card(KeySet::Commander, tr("Commander"), tr("As in Total Commander and mc"),
             {u"file.view"_s, u"file.edit"_s, u"file.copy"_s, u"file.move"_s, u"file.newFolder"_s,
              u"view.filter"_s}),
        card(KeySet::Desktop, tr("Desktop"), tr("As in GNOME Files and Dolphin"),
             {u"pane.add"_s, u"terminal.toggle"_s, u"go.refresh"_s, u"file.copy"_s,
              u"file.newFolder"_s, u"go.search"_s}),
    };
}

void KeySetCards::setCurrent(KeySet set) {
    m_current = set;
    update();
}

QSize KeySetCards::sizeHint() const {
    return {px(560), px(84) + 6 * rowHeight()};
}

QRect KeySetCards::rectOf(int index) const {
    const int gap = px(12);
    const int wide = (width() - gap) / 2;
    return {index * (wide + gap), 0, wide, height()};
}

void KeySetCards::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < m_cards.size(); ++i) {
        const Card &card = m_cards.at(i);
        const QRect where = rectOf(i);
        const bool chosen = card.set == m_current;
        painter.setPen(chosen ? QPen(colors.accent, pxf(hasFocus() ? 2 : 1.5))
                              : QPen(colors.tint(0.14), 1));
        painter.setBrush(colors.tint(chosen ? 0.06 : 0.025));
        painter.drawRoundedRect(QRectF(where).adjusted(1, 1, -1, -1), px(10), px(10));

        const QRect inside = where.adjusted(px(16), px(12), -px(12), 0);
        painter.setPen(colors.text);
        painter.setFont(uiFont(15, Weight::Bold));
        painter.drawText(QRect(inside.left(), inside.top(), inside.width(), px(24)),
                         Qt::AlignVCenter, card.title);
        const auto line = [&painter](const QRect &room, const QFont &font, const QString &text) {
            painter.setFont(font);
            painter.drawText(room, Qt::AlignVCenter,
                             QFontMetrics(font).elidedText(text, Qt::ElideRight, room.width()));
        };
        painter.setPen(colors.second);
        line({inside.left(), inside.top() + px(24), inside.width(), px(20)}, uiFont(12),
             card.known);
        int top = inside.top() + px(56);
        const int keyWidth = px(104);
        for (const auto &[key, title] : card.keys) {
            painter.setPen(colors.text);
            line({inside.left(), top, keyWidth, rowHeight()}, uiFont(13, Weight::Medium), key);
            painter.setPen(colors.second);
            line({inside.left() + keyWidth, top, inside.width() - keyWidth, rowHeight()},
                 uiFont(13), title);
            top += rowHeight();
        }
    }
}

void KeySetCards::mousePressEvent(QMouseEvent *event) {
    for (int i = 0; i < m_cards.size(); ++i)
        if (rectOf(i).contains(event->position().toPoint()))
            setCurrent(m_cards.at(i).set);
}

void KeySetCards::mouseDoubleClickEvent(QMouseEvent *event) {
    mousePressEvent(event);
    emit taken();
}

void KeySetCards::keyPressEvent(QKeyEvent *event) {
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Up:
        setCurrent(KeySet::Commander);
        return;
    case Qt::Key_Right:
    case Qt::Key_Down:
        setCurrent(KeySet::Desktop);
        return;
    default:
        QWidget::keyPressEvent(event);
    }
}

void KeySetCards::focusInEvent(QFocusEvent *) {
    update();
}

void KeySetCards::focusOutEvent(QFocusEvent *) {
    update();
}

void askForKeySet(QWidget *window, const Commands &commands, std::function<void(KeySet)> chosen) {
    auto *dialog = new Dialog(window, KeySetCards::tr("Which keys do you know?"), 620);
    auto *cards = new KeySetCards(commands, commands.set());
    dialog->body()->addWidget(cards);
    auto *later =
        new Label(KeySetCards::tr("Every key can be changed at any time in Settings > Shortcuts."),
                  13, Weight::Normal, Ink::Second);
    later->setWordWrap(true);
    dialog->body()->addWidget(later);
    const auto answer = std::make_shared<KeySet>(commands.set());
    const auto take = [dialog, cards, answer] {
        *answer = cards->current();
        dialog->done();
    };
    dialog->addButton(KeySetCards::tr("Use These Keys"), Button::Kind::Main, take);
    QObject::connect(cards, &KeySetCards::taken, dialog, take);
    QObject::connect(dialog, &Dialog::closed, window,
                     [answer, chosen = std::move(chosen)] { chosen(*answer); });
    dialog->open(cards);
}
