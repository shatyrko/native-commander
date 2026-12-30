#include "pictures_dialog.h"

#include "file_work.h"
#include "format.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QThreadPool>

#include <array>

using namespace Qt::StringLiterals;
using PictureFiles::Format;
using PictureFiles::Order;

namespace {
constexpr int lineHeight = 30;
constexpr int mostLines = 6;
constexpr std::array qualities{60, 80, 92, 100};
constexpr std::array sizes{0, 3840, 1920, 1280, 640};
} // namespace

// ---- What was and what will be ----

ChangeList::ChangeList(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(px(lineHeight));
    new ThinScrollBar(this);
}

void ChangeList::setLines(QList<Line> lines) {
    m_lines = std::move(lines);
    setFixedHeight(px(lineHeight) * qBound(1, static_cast<int>(m_lines.size()), mostLines));
    verticalScrollBar()->setRange(
        0, qMax(0, static_cast<int>(m_lines.size()) * px(lineHeight) - height()));
    viewport()->update();
}

void ChangeList::resizeEvent(QResizeEvent *) {
    verticalScrollBar()->setPageStep(viewport()->height());
}

void ChangeList::paintEvent(QPaintEvent *event) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(viewport());
    painter.setFont(uiFont(13));
    const QFontMetrics metrics = painter.fontMetrics();
    const int height = px(lineHeight);
    const int half = viewport()->width() / 2;
    const int offset = verticalScrollBar()->value();
    for (int i = qMax(0, (event->rect().top() + offset) / height); i < m_lines.size(); ++i) {
        const int top = i * height - offset;
        if (top > event->rect().bottom())
            break;
        const Line &line = m_lines.at(i);
        const QRect before(0, top, half - px(34), height);
        painter.setPen(colors.second);
        painter.drawText(before, Qt::AlignVCenter,
                         metrics.elidedText(line.before, Qt::ElideMiddle, before.width()));
        drawIcon(painter, QRect(half - px(28), top, px(24), height), Icon::Go, pxf(14),
                 colors.second);
        const QRect after(half + px(4), top, viewport()->width() - half - px(12), height);
        painter.setPen(line.after.isEmpty() ? colors.second : colors.text);
        const QString text = line.after.isEmpty() ? line.note : line.after;
        painter.drawText(after, Qt::AlignVCenter,
                         metrics.elidedText(text, Qt::ElideMiddle, after.width()));
    }
}

// ---- The window ----

PicturesDialog::PicturesDialog(QWidget *window, Settings &settings, QList<QByteArray> files,
                               const QByteArray &here, const QByteArray &there)
    : Dialog(window, {}, 600), m_settings(settings), m_files(std::move(files)), m_here(here),
      m_there(there == here ? QByteArray() : there), m_formats(PictureFiles::formats()),
      m_qualities(new QWidget), m_list(new ChangeList),
      m_example(new Label({}, 13, Weight::Normal, Ink::Second)) {
    setTitle(m_files.size() == 1 ? tr("Convert Picture")
                                 : tr("Convert %1 Pictures").arg(formatCount(m_files.size())));
    QStringList titles;
    for (const Format one : std::as_const(m_formats))
        titles << PictureFiles::titleOf(one);
    const qsizetype before = m_formats.indexOf(static_cast<Format>(settings.pictureFormat));
    m_format = new Choice(titles, static_cast<int>(qMax<qsizetype>(0, before)));
    m_quality = new Choice({tr("Small"), tr("Normal"), tr("High"), tr("Best")},
                           qBound(0, settings.pictureQuality, 3));
    m_size = new Choice({tr("As It Is"), u"3840"_s, u"1920"_s, u"1280"_s, u"640"_s},
                        qBound(0, settings.pictureSize, 4));
    m_taken =
        new Choice({tr("Add a Number"), tr("Leave It Out")}, settings.pictureLeavesOut ? 1 : 0);
    const auto row = [](const QString &text, QWidget *widget) {
        auto *line = new QHBoxLayout;
        line->setSpacing(px(8));
        line->setContentsMargins(0, 0, 0, 0);
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(116));
        line->addWidget(label);
        line->addWidget(widget);
        line->addStretch(1);
        return line;
    };
    body()->addLayout(row(tr("Format"), m_format));
    m_qualities->setLayout(row(tr("Quality"), m_quality));
    body()->addWidget(m_qualities);
    body()->addLayout(row(tr("Longer side"), m_size));
    if (m_here.isEmpty())
        m_here = std::exchange(m_there, {});
    if (!m_there.isEmpty()) {
        m_where = new Choice({tr("This Pane"), tr("Other Pane")}, settings.picturesToOther ? 1 : 0);
        body()->addLayout(row(tr("Save in"), m_where));
        connect(m_where, &Choice::chosen, this, &PicturesDialog::look);
    }
    body()->addLayout(row(tr("Taken names"), m_taken));
    body()->addSpacing(px(4));
    body()->addWidget(m_list);
    m_example->setWordWrap(true);
    body()->addWidget(m_example);

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(tr("Convert"), Button::Kind::Main, [this] { go(); });
    for (Choice *one : {m_format, m_quality, m_size, m_taken})
        connect(one, &Choice::chosen, this, &PicturesDialog::updateAll);
    m_later.setSingleShot(true);
    m_later.setInterval(200);
    connect(&m_later, &QTimer::timeout, this, &PicturesDialog::tryFirst);
    updateAll();
    look();
}

void PicturesDialog::openHere() {
    open(m_format);
}

Order PicturesDialog::order() const {
    return {m_formats.at(m_format->current()),
            qualities.at(static_cast<size_t>(m_quality->current())),
            sizes.at(static_cast<size_t>(m_size->current()))};
}

QByteArray PicturesDialog::folder() const {
    return m_where && m_where->current() == 1 ? m_there : m_here;
}

void PicturesDialog::updateAll() {
    m_qualities->setVisible(PictureFiles::hasQuality(order().format));
    plan();
    m_later.start();
}

/// Reads the names in the folder. It may be on a slow server.
void PicturesDialog::look() {
    QThreadPool::globalInstance()->start([self = QPointer(this), folder = folder(),
                                          application = qApp] {
        const QStringList names =
            QDir(readable(folder))
                .entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        QMetaObject::invokeMethod(
            application,
            [self, folder, names] {
                if (!self || self->folder() != folder)
                    return;
                self->m_names = QSet<QString>(names.cbegin(), names.cend());
                self->plan();
            },
            Qt::QueuedConnection);
    });
}

void PicturesDialog::plan() {
    const QString ending = PictureFiles::endingOf(order().format);
    const bool leavesOut = m_taken->current() == 1;
    QSet<QString> names = m_names;
    QList<ChangeList::Line> lines;
    m_chosen.clear();
    for (const QByteArray &file : std::as_const(m_files)) {
        const QString stem = stemOf(file);
        ChangeList::Line line{readable(nameOf(file)), {}, {}};
        int number = 1;
        while (names.contains(numberedName(stem, ending, number)))
            ++number;
        if (number > 1 && leavesOut) {
            line.note = tr("left out, the name is taken");
        } else {
            line.after = numberedName(stem, ending, number);
            names.insert(line.after);
            m_chosen.append(file);
        }
        lines.append(line);
    }
    m_list->setLines(lines);
    m_go->setEnabled(!m_chosen.isEmpty());
}

/// Makes the first new file, but only in the memory, to show how large it is.
void PicturesDialog::tryFirst() {
    if (m_isTrying)
        return; // It looks again when it is done.
    m_isTrying = true;
    m_tried = order();
    QThreadPool::globalInstance()->start([self = QPointer(this), file = m_files.constFirst(),
                                          order = m_tried, first = m_first, application = qApp] {
        QString problem;
        const QImage picture = first.isNull() ? PictureFiles::read(file, {}, problem) : first;
        const QByteArray bytes =
            picture.isNull() ? QByteArray() : PictureFiles::write(picture, order, problem);
        const qint64 before = QFileInfo(readable(file)).size();
        QMetaObject::invokeMethod(
            application,
            [self, file, picture, order, before, problem, after = bytes.size()] {
                if (!self)
                    return;
                self->m_isTrying = false;
                self->m_first = picture;
                if (!(self->order() == order)) {
                    self->tryFirst();
                    return;
                }
                const QString name = readable(nameOf(file));
                self->m_example->setText(
                    after == 0   ? name + u": "_s + problem
                    : before > 0 ? tr("“%1” becomes %2 instead of %3.")
                                       .arg(name, formatSize(static_cast<quint64>(after)),
                                            formatSize(static_cast<quint64>(before)))
                                 : tr("“%1” becomes %2.")
                                       .arg(name, formatSize(static_cast<quint64>(after))));
            },
            Qt::QueuedConnection);
    });
}

void PicturesDialog::go() {
    if (m_chosen.isEmpty())
        return;
    m_settings.pictureFormat = static_cast<int>(order().format);
    m_settings.pictureQuality = m_quality->current();
    m_settings.pictureSize = m_size->current();
    m_settings.pictureLeavesOut = m_taken->current() == 1;
    if (m_where)
        m_settings.picturesToOther = m_where->current() == 1;
    const QList<QByteArray> files = m_chosen;
    const Order wanted = order();
    const QByteArray place = folder();
    done();
    emit chosen(files, wanted, place);
}
