#include "pdf_dialog.h"

#include "archive_dialogs.h"
#include "file_work.h"
#include "format.h"
#include "theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QIntValidator>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {
/// The pictures get what the rest of the window leaves over.
constexpr int leastHeight = 180;
constexpr int mostHeight = 560;
constexpr int otherHeight = 420;
/// What takes longer than this gets a window.
constexpr int slowOpening = 500;
constexpr auto ending = ".pdf"_L1;
} // namespace

// ---- Opening ----

PdfOpening::PdfOpening(QWidget *window, QList<QByteArray> files, Keeps keeps)
    : QObject(window), m_window(window), m_paths(std::move(files)), m_keeps(keeps) {
    m_slow.setSingleShot(true);
    m_slow.setInterval(slowOpening);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        m_waiting = new Dialog(m_window, tr("Reading the Pages"), 420);
        m_waiting->body()->addWidget(
            new Label(readable(nameOf(m_paths.at(m_at))), 14, Weight::Normal, Ink::Second));
        m_waiting->addButton(tr("Cancel"), Button::Kind::Usual, [this] {
            m_waiting->done();
            deleteLater();
        });
        m_waiting->open();
    });
    next();
}

PdfOpening::~PdfOpening() {
    if (m_waiting)
        m_waiting->done();
}

void PdfOpening::next() {
    if (m_at == m_paths.size()) {
        m_slow.stop();
        if (m_waiting)
            m_waiting->done();
        emit finished(m_files, m_problems);
        deleteLater();
        return;
    }
    if (!m_waiting && !m_slow.isActive())
        m_slow.start();
    QThreadPool::globalInstance()->start(
        [self = QPointer(this), path = m_paths.at(m_at), application = qApp] {
            const PdfFile::Opened opened = PdfFile::open(path);
            QMetaObject::invokeMethod(
                application,
                [self, opened] {
                    if (self)
                        self->take(opened);
                },
                Qt::QueuedConnection);
        });
}

void PdfOpening::add(const std::shared_ptr<const PdfFile> &file) {
    m_files << (m_keeps == Keeps::All || m_files.isEmpty() ? file : file->light());
}

void PdfOpening::take(const PdfFile::Opened &opened) {
    if (opened.code == NC_ERROR_LOCKED) {
        ask();
        return;
    }
    if (opened.file)
        add(opened.file);
    else
        m_problems << readable(nameOf(m_paths.at(m_at))) + u": "_s + opened.problem;
    ++m_at;
    next();
}

void PdfOpening::ask() {
    m_slow.stop();
    if (m_waiting)
        m_waiting->done();
    const QByteArray path = m_paths.at(m_at);
    const auto attempt = [self = QPointer(this), path](QObject *context, const QString &password,
                                                       std::function<void(const QString &)> done) {
        QThreadPool::globalInstance()->start([self, path, password, done = std::move(done),
                                              context = QPointer(context), application = qApp] {
            const PdfFile::Opened opened = PdfFile::open(path, password);
            QMetaObject::invokeMethod(
                application,
                [self, context, opened, done] {
                    if (self && opened.file)
                        self->add(opened.file);
                    if (context)
                        done(opened.problem);
                },
                Qt::QueuedConnection);
        });
    };
    const auto goOn = [self = QPointer(this)] {
        if (self) {
            ++self->m_at;
            self->next();
        }
    };
    const bool isAlone = m_paths.size() == 1;
    Dialog *dialog = askForPassword(m_window, path, attempt, goOn, tr("Leave It Out"),
                                    isAlone ? std::function<void()>() : goOn);
    // Closed without an answer: the person does not want this any more.
    connect(dialog, &Dialog::closed, this, [this, at = m_at] {
        QTimer::singleShot(0, this, [this, at] {
            if (m_at == at)
                deleteLater();
        });
    });
}

// ---- The window ----

PdfDialog::PdfDialog(QWidget *window, Settings &settings, PdfFiles files,
                     const QStringList &problems, const QByteArray &here, const QByteArray &there)
    : Dialog(window, {}, 760), m_settings(settings), m_files(std::move(files)), m_here(here),
      m_there(there == here ? QByteArray() : there), m_numbers(new TextField),
      m_view(new PagesView), m_summary(new Label({}, 13, Weight::Normal, Ink::Second)),
      m_parts(new Choice({tr("One File"), tr("One per Page"), tr("Every")}, 0)),
      m_each(new TextField(u"10"_s)),
      m_eachText(new Label(tr("pages"), 13, Weight::Normal, Ink::Second)), m_name(new TextField),
      m_problem(new Label({}, 13, Weight::Normal, Ink::Warning)) {
    setTitle(m_files.size() == 1
                 ? tr("Pages of “%1”").arg(readable(nameOf(m_files.constFirst()->path())))
                 : tr("Pages of %1 PDF Files").arg(formatCount(m_files.size())));
    const auto row = [](const QString &text, std::initializer_list<QWidget *> widgets,
                        QWidget *wide) {
        auto *line = new QHBoxLayout;
        line->setSpacing(px(8));
        line->setContentsMargins(0, 0, 0, 0);
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(76));
        line->addWidget(label);
        for (QWidget *widget : widgets)
            line->addWidget(widget, widget == wide ? 1 : 0);
        if (!wide)
            line->addStretch(1);
        return line;
    };

    const auto tool = [this](Icon icon, const QString &tip, std::function<void()> run) {
        auto *button = new IconButton(icon, tip);
        connect(button, &IconButton::clicked, this, [this, run = std::move(run)] {
            m_view->setFocus();
            run();
        });
        return button;
    };
    m_numbers->setPlaceholderText(tr("Such as 1-3, 7"));
    m_numbers->setToolTip(tr("The pages that will be in the new file, in this order"));
    body()->addLayout(row(
        tr("Pages"),
        {m_numbers,
         tool(Icon::TurnLeft, tr("Turn to the Left (Shift+R)"), [this] { m_view->turn(-1); }),
         tool(Icon::TurnRight, tr("Turn to the Right (R)"), [this] { m_view->turn(1); }),
         tool(Icon::Trash, tr("Leave Out or Take Again (Del)"), [this] { m_view->switchIn(); })},
        m_numbers));
    m_view->setFixedHeight(
        qBound(px(leastHeight), window->height() - px(otherHeight), px(mostHeight)));
    m_view->setMinimumWidth(px(300));
    body()->addWidget(m_view);
    body()->addWidget(m_summary);
    m_each->setFixedWidth(px(56));
    m_each->setValidator(new QIntValidator(1, 100'000, m_each));
    body()->addLayout(row(tr("Make"), {m_parts, m_each, m_eachText}, nullptr));
    m_name->setText(m_files.size() == 1 ? stemOf(m_files.constFirst()->path()) : tr("Merged"));
    body()->addLayout(
        row(tr("Name"), {m_name, new Label(ending, 14, Weight::Normal, Ink::Second)}, m_name));
    if (m_here.isEmpty())
        m_here = std::exchange(m_there, {});
    if (!m_there.isEmpty()) {
        m_where = new Choice({tr("This Pane"), tr("Other Pane")}, settings.pdfToOther ? 1 : 0);
        body()->addLayout(row(tr("Save in"), {m_where}, nullptr));
        connect(m_where, &Choice::chosen, this, &PdfDialog::look);
    }
    m_problem->setWordWrap(true);
    m_problem->setText(problems.join(u'\n'));
    m_problem->setVisible(!problems.isEmpty());
    body()->addWidget(m_problem);

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(tr("Make PDF"), Button::Kind::Main, [this] { go(); });

    connect(m_view, &PagesView::changed, this, [this] {
        // While somebody writes there, the text stays as it is.
        if (!m_numbers->hasFocus())
            m_numbers->setText(textOfPages(m_view->numbersIn()));
        updateAll();
    });
    connect(m_numbers, &QLineEdit::textEdited, this, [this](const QString &text) {
        if (const auto pages = pagesOfText(text, static_cast<int>(m_view->pages().size())))
            m_view->setNumbersIn(*pages);
        updateAll();
    });
    connect(m_numbers, &QLineEdit::editingFinished, this, [this] {
        if (pagesOfText(m_numbers->text(), static_cast<int>(m_view->pages().size())))
            m_numbers->setText(textOfPages(m_view->numbersIn()));
    });
    connect(m_parts, &Choice::chosen, this, &PdfDialog::updateAll);
    connect(m_each, &QLineEdit::textEdited, this, &PdfDialog::updateAll);
    connect(m_name, &QLineEdit::textEdited, this, &PdfDialog::updateAll);
    m_view->setFiles(m_files);
    look();
}

void PdfDialog::openHere() {
    open(m_view);
}

QByteArray PdfDialog::folder() const {
    return m_where && m_where->current() == 1 ? m_there : m_here;
}

/// Reads the names in the folder. It may be on a slow server.
void PdfDialog::look() {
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
                self->updateAll();
            },
            Qt::QueuedConnection);
    });
}

int PdfDialog::pagesEach() const {
    switch (static_cast<Parts>(m_parts->current())) {
    case Parts::One:
        break;
    case Parts::Each:
        return 1;
    case Parts::Some:
        return m_each->text().toInt();
    }
    return std::numeric_limits<int>::max();
}

PdfDialog::Order PdfDialog::order() const {
    Order order;
    order.folder = folder();
    const int each = pagesEach();
    if (each < 1)
        return order;
    QList<PdfPage> pages;
    for (const PagesView::Page &page : m_view->pages())
        if (page.isIn)
            pages.append({page.file, page.page, page.turns});
    for (qsizetype from = 0; from < pages.size(); from += each)
        order.files << pages.sliced(from, qMin<qsizetype>(each, pages.size() - from));
    const QString name = m_name->text().trimmed();
    // All numbers have the same length, so the files stand in their order everywhere.
    const auto digits = static_cast<int>(QString::number(order.files.size()).size());
    for (qsizetype i = 0; i < order.files.size(); ++i)
        order.stems << (static_cast<Parts>(m_parts->current()) == Parts::One
                            ? name
                            : name + u' ' + QString::number(i + 1).rightJustified(digits, u'0'));
    return order;
}

void PdfDialog::updateAll() {
    const bool isSome = static_cast<Parts>(m_parts->current()) == Parts::Some;
    m_each->setVisible(isSome);
    m_eachText->setVisible(isSome);

    const qsizetype count = m_view->pages().size();
    const auto turned = std::ranges::count_if(
        m_view->pages(), [](const PagesView::Page &page) { return page.isIn && page.turns != 0; });
    const auto in = std::ranges::count(m_view->pages(), true, &PagesView::Page::isIn);
    const Order wanted = order();
    const QString name = m_name->text().trimmed();
    const bool isName = !name.isEmpty() && !name.contains(u'/');
    const bool isText = pagesOfText(m_numbers->text(), static_cast<int>(count)).has_value();

    QStringList parts;
    if (!isText)
        parts << tr("There are only the pages 1 to %1.").arg(count);
    else if (in == 0)
        parts << tr("All pages are left out.");
    else
        parts << (in == count
                      ? (count == 1 ? tr("One page.") : tr("All %1 pages.").arg(formatCount(count)))
                      : tr("%1 of %2 pages.").arg(formatCount(in), formatCount(count)));
    if (isText && turned > 0)
        parts << tr("%1 turned.").arg(formatCount(turned));
    const auto nameOfNew = [this](const QString &stem) {
        int number = 1;
        while (m_names.contains(numberedName(stem, ending, number)))
            ++number;
        return numberedName(stem, ending, number);
    };
    if (isName && !wanted.files.isEmpty()) {
        const QString first = nameOfNew(wanted.stems.constFirst());
        parts << (wanted.files.size() == 1 ? tr("The new file is “%1”.").arg(first)
                                           : tr("%1 new files, from “%2” to “%3”.")
                                                 .arg(formatCount(wanted.files.size()), first,
                                                      nameOfNew(wanted.stems.constLast())));
    }
    const bool isLocked =
        std::ranges::any_of(m_files, [](const auto &one) { return one->isLocked(); });
    if (isLocked)
        parts << tr("It will have no password.");
    m_summary->setInk(isText && in > 0 ? Ink::Second : Ink::Warning);
    m_summary->setText(parts.join(u' '));
    m_go->setText(wanted.files.size() > 1
                      ? tr("Make %1 PDF Files").arg(formatCount(wanted.files.size()))
                      : tr("Make PDF"));
    m_go->setEnabled(isText && isName && !wanted.files.isEmpty());
}

void PdfDialog::go() {
    if (!m_go->isEnabled())
        return;
    if (m_where)
        m_settings.pdfToOther = m_where->current() == 1;
    const Order wanted = order();
    const PdfFiles files = m_files;
    done();
    emit chosen(files, wanted);
}
