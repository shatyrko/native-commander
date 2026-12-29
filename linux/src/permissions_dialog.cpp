#include "permissions_dialog.h"

#include "file_facts.h"
#include "format.h"
#include "theme.h"

#include <QBoxLayout>
#include <QFuture>
#include <QKeyEvent>
#include <QPainter>
#include <QPromise>
#include <QRegularExpressionValidator>
#include <QThreadPool>

#include <array>

using namespace Qt::StringLiterals;

namespace {

constexpr int titleHeight = 26;
constexpr int rowHeight = 40;
constexpr int nameWidth = 168;
constexpr int boxSide = 22;

/// Reading, writing and running, of everybody.
constexpr uint usualBits = 0777;
constexpr uint allBits = 07777;
/// To look into a folder and to open it.
constexpr uint openBits = 0500;

QString number(uint mode) {
    return QString::number(mode, 8).rightJustified(mode > usualBits ? 4 : 3, u'0');
}

/// What a permission means, for a file or for a folder.
QString meaningOf(uint bit, bool folder) {
    const auto who = [&]() -> QString {
        if (bit & 04700)
            return PermissionsDialog::tr("The owner");
        return bit & 02070 ? PermissionsDialog::tr("Members of the group")
                           : PermissionsDialog::tr("All others");
    };
    switch (bit) {
    case 04000:
        return folder ? PermissionsDialog::tr("Means nothing for a folder.")
                      : PermissionsDialog::tr(
                            "It runs with the rights of its owner, whoever starts it.");
    case 02000:
        return folder ? PermissionsDialog::tr("What is created in it belongs to its group.")
                      : PermissionsDialog::tr(
                            "It runs with the rights of its group, whoever starts it.");
    case 01000:
        return folder ? PermissionsDialog::tr("What is in it can only be deleted by its own owner.")
                      : PermissionsDialog::tr("Means nothing for a file.");
    default:
        break;
    }
    if (bit & 0444)
        return (folder ? PermissionsDialog::tr("%1 can see the names in it.")
                       : PermissionsDialog::tr("%1 can read it."))
            .arg(who());
    if (bit & 0222)
        return (folder ? PermissionsDialog::tr("%1 can create, rename and delete files in it.")
                       : PermissionsDialog::tr("%1 can change it."))
            .arg(who());
    return (folder ? PermissionsDialog::tr("%1 can go into it.")
                   : PermissionsDialog::tr("%1 can run it as a program."))
        .arg(who());
}

} // namespace

// ---- PermissionGrid ----

PermissionGrid::PermissionGrid(uint all, uint any, QWidget *parent)
    : QWidget(parent), m_on(all), m_mixed(any & ~all), m_wasMixed(m_mixed) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void PermissionGrid::setNames(const QString &owner, const QString &group) {
    m_names[0] = owner;
    m_names[1] = group;
    update();
}

void PermissionGrid::setThird(const QString &title) {
    m_third = title;
    update();
}

void PermissionGrid::setMode(uint mode) {
    m_on = mode;
    m_mixed = 0;
    update();
}

uint PermissionGrid::bitOf(int row, int column) {
    if (column == 3)
        return 04000U >> row;
    return 4U >> column << (6 - 3 * row);
}

uint PermissionGrid::current() const {
    const int index = m_hovered >= 0 ? m_hovered : m_at;
    return bitOf(index / columns, index % columns);
}

QRect PermissionGrid::box(int row, int column) const {
    const int wide = (width() - px(nameWidth)) / columns;
    const int side = px(boxSide);
    return {px(nameWidth) + column * wide + (wide - side) / 2,
            px(titleHeight) + row * px(rowHeight) + (px(rowHeight) - side) / 2, side, side};
}

QSize PermissionGrid::sizeHint() const {
    return {px(nameWidth) + columns * px(72), px(titleHeight) + rows * px(rowHeight)};
}

void PermissionGrid::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const int wide = (width() - px(nameWidth)) / columns;
    const std::array titles{tr("Read"), tr("Write"), m_third, tr("Special")};
    painter.setFont(uiFont(12));
    painter.setPen(colors.second);
    for (int column = 0; column < columns; ++column)
        painter.drawText(QRect(px(nameWidth) + column * wide, 0, wide, px(titleHeight)),
                         Qt::AlignCenter, titles.at(static_cast<size_t>(column)));

    const std::array people{tr("Owner"), tr("Group"), tr("Others")};
    for (int row = 0; row < rows; ++row) {
        const int top = px(titleHeight) + row * px(rowHeight);
        painter.setPen(QPen(colors.tint(0.10), 1));
        painter.drawLine(QPointF(0, top + 0.5), QPointF(width(), top + 0.5));
        const QRect line(px(4), top, px(nameWidth) - px(12), px(rowHeight));
        const QString &who = people.at(static_cast<size_t>(row));
        painter.setFont(uiFont(14));
        painter.setPen(colors.text);
        painter.drawText(line, Qt::AlignVCenter, who);
        if (row < 2 && !m_names[row].isEmpty()) {
            const int left = painter.fontMetrics().horizontalAdvance(who) + px(8);
            painter.setFont(uiFont(13));
            painter.setPen(colors.second);
            const QRect rest = line.adjusted(left, 0, 0, 0);
            painter.drawText(
                rest, Qt::AlignVCenter,
                painter.fontMetrics().elidedText(m_names[row], Qt::ElideRight, rest.width()));
        }
        for (int column = 0; column < columns; ++column) {
            const int index = row * columns + column;
            const uint bit = bitOf(row, column);
            const QRectF where = box(row, column);
            const bool on = m_on & bit;
            const bool mixed = m_mixed & bit;
            const QRectF inner = where.adjusted(0.5, 0.5, -0.5, -0.5);
            painter.setPen(on ? QPen(Qt::NoPen) : QPen(colors.tint(0.30), 1));
            painter.setBrush(on ? colors.accent : colors.tint(index == m_hovered ? 0.12 : 0.05));
            painter.drawRoundedRect(on ? where : inner, pxf(6), pxf(6));
            if (on)
                drawIcon(painter, where, Icon::Check, pxf(16), colors.onAccent);
            else if (mixed)
                drawIcon(painter, where, Icon::Minus, pxf(16), colors.second);
            if (index == m_at && hasFocus() && property("nc-key").toBool()) {
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(colors.accent, 2));
                const double gap = pxf(4);
                painter.drawRoundedRect(where.adjusted(-gap, -gap, gap, gap), pxf(9), pxf(9));
            }
        }
    }
}

int PermissionGrid::boxAt(const QPoint &point) const {
    const int wide = (width() - px(nameWidth)) / columns;
    const int left = point.x() - px(nameWidth);
    const int top = point.y() - px(titleHeight);
    if (left < 0 || top < 0 || wide <= 0)
        return -1;
    const int column = left / wide;
    const int row = top / px(rowHeight);
    return column < columns && row < rows ? row * columns + column : -1;
}

void PermissionGrid::setHovered(int index) {
    if (index == m_hovered)
        return;
    m_hovered = index;
    update();
    emit moved();
}

/// Where the files are not alike, the third click brings that back.
void PermissionGrid::toggle(int index) {
    const uint bit = bitOf(index / columns, index % columns);
    if (m_mixed & bit) {
        m_mixed &= ~bit;
        m_on |= bit;
    } else if (m_on & bit) {
        m_on &= ~bit;
    } else if (m_wasMixed & bit) {
        m_mixed |= bit;
    } else {
        m_on |= bit;
    }
    update();
    emit toggled();
}

void PermissionGrid::mouseMoveEvent(QMouseEvent *event) {
    setHovered(boxAt(event->position().toPoint()));
}

void PermissionGrid::mousePressEvent(QMouseEvent *event) {
    const int index = boxAt(event->position().toPoint());
    if (event->button() != Qt::LeftButton || index < 0)
        return;
    m_at = index;
    toggle(index);
}

void PermissionGrid::leaveEvent(QEvent *) {
    setHovered(-1);
}

void PermissionGrid::keyPressEvent(QKeyEvent *event) {
    int row = m_at / columns;
    int column = m_at % columns;
    switch (event->key()) {
    case Qt::Key_Left:
        column = qMax(0, column - 1);
        break;
    case Qt::Key_Right:
        column = qMin(columns - 1, column + 1);
        break;
    case Qt::Key_Up:
        row = qMax(0, row - 1);
        break;
    case Qt::Key_Down:
        row = qMin(rows - 1, row + 1);
        break;
    case Qt::Key_Space:
        toggle(m_at);
        return;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    m_at = row * columns + column;
    // The pointer may still lie somewhere, but the person uses the keys now.
    m_hovered = -1;
    setProperty("nc-key", true);
    update();
    emit moved();
}

void PermissionGrid::focusInEvent(QFocusEvent *event) {
    setProperty("nc-key",
                event->reason() != Qt::MouseFocusReason && event->reason() != Qt::OtherFocusReason);
    update();
}

void PermissionGrid::focusOutEvent(QFocusEvent *) {
    update();
}

// ---- PermissionsDialog ----

PermissionsDialog::PermissionsDialog(QWidget *window, Operations &operations, About about)
    : Dialog(window, tr("Permissions"), 520), m_operations(operations), m_about(std::move(about)),
      m_grid(new PermissionGrid(m_about.modes.all, m_about.modes.any)),
      m_meaning(new Label({}, 12, Weight::Normal, Ink::Second)), m_number(new TextField),
      m_letters(new Label({}, 14, Weight::Normal, Ink::Second)),
      m_inside(new Switch(m_about.modes.folders == 1 ? tr("Also for everything in the folder")
                                                     : tr("Also for everything in the folders"),
                          false)),
      m_result(new Label({}, 13, Weight::Normal, Ink::Second)),
      m_problem(new Label({}, 13, Weight::Normal, Ink::Warning)) {
    const Operations::Modes &modes = m_about.modes;
    const auto files = static_cast<qint64>(modes.files);
    const auto folders = static_cast<qint64>(modes.folders);

    QString what;
    if (files + folders == 1 && m_about.paths.size() == 1) {
        what = u"“%1”"_s.arg(readable(nameOf(m_about.paths.constFirst())));
        if (!m_about.link.isEmpty())
            what = tr("%1, where the link “%2” leads").arg(what, readable(nameOf(m_about.link)));
    } else {
        QStringList parts;
        if (files > 0)
            parts << (files == 1 ? tr("1 file") : tr("%1 files").arg(formatCount(files)));
        if (folders > 0)
            parts << (folders == 1 ? tr("1 folder") : tr("%1 folders").arg(formatCount(folders)));
        what = parts.join(tr(" and "));
        const auto links = static_cast<qint64>(modes.links);
        if (links == 1)
            what += u". "_s + tr("A link has no permissions of its own and is left out.");
        else if (links > 1)
            what += u". "_s + tr("%1 links have no permissions of their own and are left out.")
                                  .arg(formatCount(links));
    }
    auto *title = new Label(what, 14, Weight::Normal, Ink::Second);
    for (Label *label : {title, m_result, m_problem})
        label->setWordWrap(true);

    m_grid->setNames(m_about.owner, m_about.group);
    m_grid->setThird(folders == 0 ? tr("Run") : files == 0 ? tr("Go in") : tr("Run / go in"));
    m_number->setFixedWidth(px(84));
    m_number->setValidator(
        new QRegularExpressionValidator(QRegularExpression(u"[0-7]{0,4}"_s), m_number));
    m_number->setPlaceholderText(tr("mixed"));
    m_letters->setFont(monoFont(14));
    m_inside->setNote(tr("Files in there do not become programs, and programs stay programs"));

    auto *line = new QHBoxLayout;
    line->setSpacing(px(10));
    line->addWidget(new Label(tr("As a number"), 13, Weight::Normal, Ink::Second));
    line->addWidget(m_number);
    line->addWidget(m_letters);
    line->addStretch(1);

    body()->addWidget(title);
    body()->addWidget(m_grid);
    body()->addWidget(m_meaning);
    body()->addLayout(line);
    body()->addWidget(m_inside);
    m_inside->setVisible(folders > 0);
    body()->addWidget(m_result);
    body()->addWidget(m_problem);

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(tr("Change"), Button::Kind::Main, [this] { go(); });

    connect(m_grid, &PermissionGrid::moved, this, &PermissionsDialog::explain);
    connect(m_grid, &PermissionGrid::toggled, this, [this] {
        m_number->setModified(false);
        m_isHalfTyped = false;
        explain();
        updateAll();
    });
    connect(m_number, &QLineEdit::textEdited, this, &PermissionsDialog::numberTyped);
    connect(m_inside, &Switch::toggled, this, &PermissionsDialog::updateAll);
    explain();
    updateAll();
}

void PermissionsDialog::numberTyped(const QString &text) {
    // With two digits nobody knows yet what is meant.
    m_isHalfTyped = text.size() < 3;
    if (!m_isHalfTyped) {
        m_isExact = true;
        m_grid->setMode(text.toUInt(nullptr, 8) & allBits);
    }
    updateAll();
}

/// Only the boxes that are not as they were. With "everything in the folder" and no change, the
/// folder is the model for what is in it.
Operations::ModeChange PermissionsDialog::change() const {
    const Operations::Modes &modes = m_about.modes;
    const uint known = ~m_grid->mixed();
    const uint on = m_grid->on();
    uint meant = known & ((on ^ modes.all) | (modes.any & ~modes.all)) & allBits;
    const bool inside = m_inside->isVisibleTo(this) && m_inside->isOn();
    if (m_isExact)
        meant = known & allBits;
    else if (inside && meant == 0)
        meant = known & usualBits;
    return {on & meant, ~on & meant, inside};
}

/// A box in words, for the pointer and for the keys.
void PermissionsDialog::explain() {
    const uint bit = m_grid->current();
    const Operations::Modes &modes = m_about.modes;
    if (modes.files > 0 && modes.folders > 0)
        m_meaning->setText(
            tr("Files: %1 Folders: %2").arg(meaningOf(bit, false), meaningOf(bit, true)));
    else
        m_meaning->setText(meaningOf(bit, modes.folders > 0));
}

void PermissionsDialog::updateAll() {
    const Operations::Modes &modes = m_about.modes;
    const uint mode = m_grid->on();
    const bool mixed = m_grid->mixed() != 0;
    if (!m_number->hasFocus() || !m_number->isModified())
        m_number->setText(mixed ? QString() : number(mode));
    m_letters->setText(mixed ? QString() : permissionLetters(mode));

    const Operations::ModeChange change = this->change();
    const bool same = (modes.all & change.give) == change.give && (modes.any & change.take) == 0;
    m_go->setEnabled(!m_isHalfTyped && (change.inside || !same));

    QString result;
    const uint bits = change.give | change.take;
    if (change.inside && !m_isExact && same)
        result = tr("Everything in there gets the same permissions.");
    else if (m_go->isEnabled() && bits != allBits && (mixed || change.inside))
        result = tr("Only what you change here is changed. Everything else stays as it is.");
    m_result->setText(result);
    m_result->setVisible(!result.isEmpty());

    QString problem;
    if (modes.foreign > 0)
        problem = modes.files + modes.folders == 1
                      ? tr("It belongs to somebody else. Only an administrator can change it.")
                      : tr("%1 of them belong to somebody else. Only an administrator can change "
                           "those.")
                            .arg(formatCount(static_cast<qint64>(modes.foreign)));
    else if (modes.folders > 0 && (change.take & openBits) != 0)
        problem = tr("Afterwards you cannot look into the folder any more. Undo opens it again.");
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    place();
}

void PermissionsDialog::go() {
    if (!m_go->isEnabled())
        return;
    QString problem;
    if (m_operations.changeModes(m_about.paths, change(), &problem) == 0) {
        m_problem->setText(problem);
        m_problem->show();
        place();
        return;
    }
    done();
}

// ---- Opening it ----

void askForPermissions(QWidget *window, Operations &operations, const QList<QByteArray> &paths) {
    if (paths.isEmpty() || Dialog::isAnyOpen())
        return;
    auto promise = std::make_shared<QPromise<PermissionsDialog::About>>();
    promise->future().then(window, [window, &operations](const PermissionsDialog::About &about) {
        if (Dialog::isAnyOpen())
            return;
        if (about.modes.files + about.modes.folders == 0) {
            showProblem(window, PermissionsDialog::tr("No permissions to change"),
                        about.modes.links > 0
                            ? PermissionsDialog::tr("Links have no permissions of their own.")
                            : PermissionsDialog::tr("It is not there any more."));
            return;
        }
        (new PermissionsDialog(window, operations, about))->openHere();
    });
    QThreadPool::globalInstance()->start([promise, paths] {
        promise->start();
        PermissionsDialog::About about;
        about.paths = paths;
        if (paths.size() == 1) {
            const FileFacts facts = readFacts(paths.constFirst());
            about.owner = facts.owner;
            about.group = facts.group;
            // Whoever chooses one link means the file, which is also what the inspector tells
            // about.
            if (facts.exists && !facts.leadsTo.isEmpty()) {
                about.link = paths.constFirst();
                about.paths = {facts.leadsTo};
            }
        }
        about.modes = Operations::modesOf(about.paths);
        promise->addResult(about);
        promise->finish();
    });
}
