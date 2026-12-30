#include "shrink_dialog.h"

#include "file_work.h"
#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {
constexpr std::array<PdfFineness, ShrinkDialog::levels> finenesses{
    {{100, 55}, {150, 72}, {250, 88}}};
constexpr int pieceHeight = 190;
constexpr int captionHeight = 24;
constexpr int gap = 12;
/// A little larger than on paper, so that a difference can be seen.
constexpr qreal perInch = 144;
/// Longer files are made again instead of being kept.
constexpr qint64 mostKept = 100'000'000;
} // namespace

PdfFineness ShrinkDialog::finenessOf(int level) {
    return finenesses.at(static_cast<size_t>(level));
}

// ---- Before and after ----

BeforeAfter::BeforeAfter(QWidget *parent) : QWidget(parent) {
    setFixedHeight(px(pieceHeight + captionHeight));
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

QSize BeforeAfter::piece() const {
    return {(width() - px(gap)) / 2, px(pieceHeight)};
}

QSize BeforeAfter::pixels() const {
    return piece() * devicePixelRatioF();
}

void BeforeAfter::set(const QImage &before, const QImage &after, const QString &text) {
    m_before = before;
    m_after = after;
    m_text = text;
    update();
}

void BeforeAfter::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(uiFont(13));
    const QRect left({}, piece());
    if (!hasPictures()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.tint(0.05));
        const QRect all(0, 0, width(), px(pieceHeight));
        painter.drawRoundedRect(all, pxf(8), pxf(8));
        painter.setPen(colors.second);
        painter.drawText(all.adjusted(px(20), 0, -px(20), 0), Qt::AlignCenter | Qt::TextWordWrap,
                         m_text);
        return;
    }
    const auto draw = [&](const QRect &where, const QImage &picture, const QString &caption) {
        QPainterPath path;
        path.addRoundedRect(where, pxf(8), pxf(8));
        painter.save();
        painter.setClipPath(path);
        painter.drawImage(where, picture);
        painter.restore();
        painter.setPen(colors.second);
        painter.drawText(QRect(where.left(), where.bottom(), where.width(), px(captionHeight)),
                         Qt::AlignCenter, caption);
    };
    draw(left, m_before, tr("Now"));
    draw(left.translated(left.width() + px(gap), 0), m_after, tr("Then"));
}

// ---- The window ----

ShrinkDialog::ShrinkDialog(QWidget *window, Settings &settings, PdfFiles files,
                           const QStringList &problems, const QByteArray &here,
                           const QByteArray &there)
    : Dialog(window, {}, 640), m_settings(settings), m_files(std::move(files)), m_here(here),
      m_there(there == here ? QByteArray() : there),
      m_size(QFileInfo(readable(m_files.constFirst()->place())).size()),
      m_goOn(std::make_shared<std::atomic<bool>>(true)),
      m_level(new Choice({tr("Small"), tr("Medium"), tr("Large")},
                         qBound(0, settings.pdfFineness, levels - 1))),
      m_about(new Label({}, 13, Weight::Normal, Ink::Second)), m_view(new BeforeAfter),
      m_summary(new Label({}, 13, Weight::Normal, Ink::Second)) {
    setTitle(m_files.size() == 1
                 ? tr("Shrink “%1”").arg(readable(nameOf(m_files.constFirst()->path())))
                 : tr("Shrink %1 PDF Files").arg(formatCount(m_files.size())));
    const auto row = [](const QString &text, QWidget *widget, QWidget *after) {
        auto *line = new QHBoxLayout;
        line->setSpacing(px(8));
        line->setContentsMargins(0, 0, 0, 0);
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(76));
        line->addWidget(label);
        line->addWidget(widget, after ? 1 : 0);
        if (after)
            line->addWidget(after);
        else
            line->addStretch(1);
        return line;
    };
    body()->addLayout(row(tr("Size"), m_level, nullptr));
    m_about->setWordWrap(true);
    body()->addWidget(m_about);
#ifdef NC_PDF
    body()->addWidget(m_view);
#else
    m_view->setParent(this);
    m_view->hide();
#endif
    m_summary->setWordWrap(true);
    body()->addWidget(m_summary);
    if (m_files.size() == 1) {
        m_name = new TextField(tr("%1 small").arg(stemOf(m_files.constFirst()->path())));
        body()->addLayout(
            row(tr("Name"), m_name, new Label(u".pdf"_s, 14, Weight::Normal, Ink::Second)));
        connect(m_name, &QLineEdit::textEdited, this, &ShrinkDialog::updateAll);
    }
    if (m_here.isEmpty())
        m_here = std::exchange(m_there, {});
    if (!m_there.isEmpty()) {
        m_where = new Choice({tr("This Pane"), tr("Other Pane")}, settings.pdfToOther ? 1 : 0);
        body()->addLayout(row(tr("Save in"), m_where, nullptr));
    }
    if (!problems.isEmpty()) {
        auto *label = new Label(problems.join(u'\n'), 13, Weight::Normal, Ink::Warning);
        label->setWordWrap(true);
        body()->addWidget(label);
    }

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(tr("Shrink"), Button::Kind::Main, [this] { go(); });
    connect(m_level, &Choice::chosen, this, &ShrinkDialog::updateAll);
    updateAll();
}

ShrinkDialog::~ShrinkDialog() {
    *m_goOn = false;
}

void ShrinkDialog::openHere() {
    open(m_level);
    // Now the pictures know how large they are.
    QTimer::singleShot(0, this, &ShrinkDialog::tryNext);
}

/// Makes the first file as small as wanted, and then in the other ways, to show what comes out.
void ShrinkDialog::tryNext() {
    int level = m_level->current();
    if (m_tried.at(static_cast<size_t>(level)).isDone) {
        const auto next = std::ranges::find(m_tried, false, &Tried::isDone);
        if (next == m_tried.end())
            return;
        level = static_cast<int>(next - m_tried.begin());
    }
    QThreadPool::globalInstance()->start(
        [self = QPointer(this), level, goOn = m_goOn, file = m_files.constFirst(),
         pixels = m_view->pixels(), dots = perInch * devicePixelRatioF(), application = qApp] {
            Tried tried;
            tried.isDone = true;
            const PdfShrunk made = shrinkPdf(*file, finenessOf(level), goOn, tried.problem);
            tried.size = made.bytes.size();
            tried.pictures = made.pictures;
            if (made.pictures > 0 && goOn->load())
                std::tie(tried.before, tried.after) = beforeAndAfter(*file, made, pixels, dots);
            if (tried.size <= mostKept)
                tried.bytes = made.bytes;
            QMetaObject::invokeMethod(
                application,
                [self, level, tried] {
                    if (!self)
                        return;
                    self->m_tried.at(static_cast<size_t>(level)) = tried;
                    self->updateAll();
                    self->tryNext();
                },
                Qt::QueuedConnection);
        });
}

void ShrinkDialog::updateAll() {
    const auto level = static_cast<size_t>(m_level->current());
    const Tried &tried = m_tried.at(level);
    const auto isSmaller = [this](const Tried &one) { return one.size > 0 && one.size < m_size; };
    const auto size = [](qint64 bytes) { return formatSize(static_cast<quint64>(bytes)); };

    QStringList titles;
    const std::array names{tr("Small"), tr("Medium"), tr("Large")};
    for (size_t i = 0; i < names.size(); ++i) {
        const Tried &one = m_tried.at(i);
        titles << (!one.isDone      ? names.at(i)
                   : isSmaller(one) ? names.at(i) + u"  "_s + size(one.size)
                                    : names.at(i) + u"  "_s + size(m_size));
    }
    m_level->setTitles(titles);
    const int dots = finenessOf(m_level->current()).dots;
    m_about->setText((level == 0   ? tr("Enough for a look on the screen: %1 dots per inch.")
                      : level == 1 ? tr("Good for reading and sending: %1 dots per inch.")
                                   : tr("Good for printing: %1 dots per inch."))
                         .arg(dots) +
                     u' ' + tr("Letters and lines stay as sharp as they are."));

    if (!tried.isDone)
        m_view->set({}, {}, tr("Trying it…"));
    else if (tried.pictures == 0)
        m_view->set({}, {}, tr("No picture changes."));
    else
        m_view->set(tried.before, tried.after, tr("There is no preview."));

    const QString first = readable(nameOf(m_files.constFirst()->path()));
    const bool isAlone = m_files.size() == 1;
    QStringList parts;
    if (!tried.isDone) {
        parts << tr("Now it has %1.").arg(size(m_size));
    } else if (!tried.problem.isEmpty()) {
        parts << tried.problem;
    } else if (isSmaller(tried)) {
        const auto less =
            qRound(100.0 - 100.0 * static_cast<double>(tried.size) / static_cast<double>(m_size));
        parts << (isAlone ? tr("%1 become %2, that is %3 % less.")
                                .arg(size(m_size), size(tried.size))
                                .arg(qMax(1, less))
                          : tr("“%1” becomes %2 instead of %3.")
                                .arg(first, size(tried.size), size(m_size)));
        if (tried.pictures > 0)
            parts << (tried.pictures == 1
                          ? tr("One picture loses some detail.")
                          : tr("%1 pictures lose some detail.").arg(formatCount(tried.pictures)));
    } else {
        parts << (isAlone ? tr("It cannot get smaller this way.")
                          : tr("“%1” cannot get smaller this way.").arg(first));
    }
    if (std::ranges::any_of(m_files, [](const auto &one) { return one->isLocked(); }))
        parts << tr("The new file has no password.");
    m_summary->setText(parts.join(u' '));

    const QString name = m_name ? m_name->text().trimmed() : u"-"_s;
    const bool isWorth = !isAlone || !tried.isDone || isSmaller(tried);
    m_go->setEnabled(isWorth && !name.isEmpty() && !name.contains(u'/'));
}

void ShrinkDialog::go() {
    if (!m_go->isEnabled())
        return;
    m_settings.pdfFineness = m_level->current();
    Order order;
    order.fineness = finenessOf(m_level->current());
    order.folder = m_here;
    if (m_where) {
        m_settings.pdfToOther = m_where->current() == 1;
        if (m_settings.pdfToOther)
            order.folder = m_there;
    }
    for (const auto &file : std::as_const(m_files))
        order.stems << (m_name ? m_name->text().trimmed()
                               : tr("%1 small").arg(stemOf(file->path())));
    const Tried &tried = m_tried.at(static_cast<size_t>(m_level->current()));
    if (tried.size > 0 && tried.size < m_size)
        order.ready = tried.bytes;
    const PdfFiles files = m_files;
    done();
    emit chosen(files, order);
}
