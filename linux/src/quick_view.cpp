#include "quick_view.h"

#include "file_list.h"
#include "format.h"
#include "highlighter.h"
#include "latin_key.h"
#include "picture_view.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QBoxLayout>
#include <QFuture>
#include <QKeyEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPromise>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QThreadPool>

#ifdef NC_PDF
#include <QPdfDocument>
#include <QPdfView>
#endif

using namespace Qt::StringLiterals;

namespace {

constexpr int openingTime = 200;
constexpr int closingTime = 140;
constexpr qsizetype mostKept = 6;
/// Colouring a longer text would hold up the window.
constexpr qsizetype mostColoured = 400'000;

/// Pages from files show pictures of the disk beside them, and nothing from the network.
class Page : public QTextBrowser {
public:
    using QTextBrowser::QTextBrowser;
    QByteArray folder;

protected:
    QVariant loadResource(int type, const QUrl &name) override {
        if (type != QTextDocument::ImageResource || !(name.isRelative() || name.isLocalFile()))
            return {};
        const QString path = name.isLocalFile() ? name.toLocalFile()
                                                : QUrl::fromPercentEncoding(name.path().toUtf8());
        const Preview picture =
            loadPreview(path.startsWith(u'/') ? path.toUtf8() : joined(folder, path.toUtf8()));
        const int most = qMax(px(200), viewport()->width() - px(80));
        return picture.picture.width() > most
                   ? picture.picture.scaledToWidth(most, Qt::SmoothTransformation)
                   : picture.picture;
    }
};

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

} // namespace

QuickView::QuickView(QWidget *window, FileList *list)
    : QWidget(window), m_window(window), m_list(list), m_card(new ViewCard(this)),
      m_title(new Label({}, 14, Weight::Bold)),
      m_count(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_views(new Choice({tr("Page"), tr("Source")}, 0)),
      m_smaller(new IconButton(Icon::Minus, tr("Zoom Out  -"))),
      m_larger(new IconButton(Icon::Plus, tr("Zoom In  +"))), m_openButton(new Button(tr("Open"))),
      m_wideButton(new IconButton(Icon::OnePane, tr("Fill Window  F"))),
      m_close(new IconButton(Icon::X, tr("Close  Esc"))),
      m_facts(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_hint(new Label({}, 12, Weight::Normal, Ink::Quiet)), m_picture(new PictureView(m_card)),
      m_text(new QPlainTextEdit(m_card)), m_highlighter(new Highlighter(m_text->document())),
      m_page(new Page(m_card)), m_message(new Label({}, 14, Weight::Normal, Ink::Second, m_card)) {
    setFocusPolicy(Qt::StrongFocus);
    m_card->hide();
    m_close->setDanger(true);
    m_close->setRound(true);
    m_views->setFocusPolicy(Qt::NoFocus);
    m_openButton->setFocusPolicy(Qt::NoFocus);

    auto *top = new QHBoxLayout;
    top->setSpacing(px(4));
    top->addWidget(m_title, 1);
    top->addWidget(m_count);
    top->addSpacing(px(8));
    top->addWidget(m_views);
    top->addWidget(m_smaller);
    top->addWidget(m_larger);
    top->addSpacing(px(4));
    top->addWidget(m_openButton);
    top->addWidget(m_wideButton);
    top->addWidget(m_close);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_facts, 1);
    bottom->addWidget(m_hint);
    auto *all = new QVBoxLayout(m_card);
    all->setContentsMargins(px(16), px(8), px(10), px(8));
    all->setSpacing(px(8));
    all->addLayout(top);
    all->addWidget(m_picture, 1);
    all->addWidget(m_text, 1);
    all->addWidget(m_page, 1);
    all->addWidget(m_message, 1);
#ifdef NC_PDF
    m_document = new QPdfDocument(this);
    m_pages = new QPdfView(m_card);
    m_pages->setDocument(m_document);
    m_pages->setPageMode(QPdfView::PageMode::MultiPage);
    m_pages->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    all->addWidget(m_pages, 1);
#endif
    all->addLayout(bottom);
    m_title->setMinimumWidth(px(60));
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);

    m_text->setReadOnly(true);
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_page->setOpenLinks(false);
    m_page->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QList<QAbstractScrollArea *> areas{m_text, m_page};
#ifdef NC_PDF
    areas.append(m_pages);
#endif
    for (QAbstractScrollArea *area : std::as_const(areas)) {
        area->setFrameShape(QFrame::NoFrame);
        area->setFocusPolicy(Qt::NoFocus);
        area->setContextMenuPolicy(Qt::NoContextMenu);
        new ThinScrollBar(area);
    }
    applyLooks();

    connect(m_close, &IconButton::clicked, this, &QuickView::done);
    connect(m_openButton, &Button::clicked, this, [this] {
        const QByteArray path = m_path;
        done();
        emit openWanted(path);
    });
    connect(m_wideButton, &IconButton::clicked, this, [this] { setWide(!m_wide); });
    connect(m_smaller, &IconButton::clicked, this, [this] { zoom(-1); });
    connect(m_larger, &IconButton::clicked, this, [this] { zoom(1); });
    connect(m_views, &Choice::chosen, this, [this](int index) {
        m_asSource = index == 1;
        presentText();
    });
    connect(m_picture, &PictureView::zoomed, this, &QuickView::updateFacts);
    connect(m_picture, &PictureView::wholeWanted, this, [this] {
        if (!m_shown || !m_shown->isPictureReduced())
            return;
        const int request = m_request;
        read(m_path, true, [this, request](const Loaded &whole) {
            if (request == m_request && whole->kind == Preview::Kind::Picture) {
                m_shown = whole;
                m_picture->setWholePicture(whole->picture);
            }
        });
    });
    connect(&Theme::the(), &Theme::changed, this, &QuickView::applyLooks);
    window->installEventFilter(this);

    m_wait.setSingleShot(true);
    m_wait.setInterval(90);
    connect(&m_wait, &QTimer::timeout, this, &QuickView::look);
    m_slow.setSingleShot(true);
    m_slow.setInterval(350);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        m_message->setText(tr("Loading…"));
        showOnly(m_message);
        place();
        if (!m_opened)
            move(true);
    });
    connect(&m_motion, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
    connect(&m_motion, &QVariantAnimation::finished, this, [this] {
        m_moving = {};
        if (m_closing) {
            hide();
            deleteLater();
            return;
        }
        m_card->show();
        update();
    });
}

QuickView::~QuickView() = default;

void QuickView::applyLooks() {
    const Colors &colors = Theme::the().colors();
    m_text->setFont(monoFont(13 + m_textZoom));
    m_page->document()->setDefaultFont(uiFont(16 + m_textZoom));
    for (QWidget *widget : QList<QWidget *>{m_text, m_page}) {
        QPalette palette = widget->palette();
        palette.setColor(QPalette::Base, Qt::transparent);
        palette.setColor(QPalette::Text, colors.text);
        palette.setColor(QPalette::Link, colors.accent);
        palette.setColor(QPalette::Highlight, colors.accent);
        palette.setColor(QPalette::HighlightedText, colors.onAccent);
        widget->setPalette(palette);
    }
#ifdef NC_PDF
    QPalette palette = m_pages->palette();
    palette.setColor(QPalette::Dark, colors.raised);
    m_pages->setPalette(palette);
#endif
    if (m_shown)
        m_highlighter->rehighlight();
}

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
    m_closing = true;
    ++m_request;
    m_wait.stop();
    m_slow.stop();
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

void QuickView::go(int by, bool repeated) {
    if (!m_list || !m_list->moveCursor(by))
        return;
    m_direction = by;
    // A key that is held down goes past files without reading each of them.
    if (repeated) {
        m_path = joined(m_list->folder(), m_list->cursorPath());
        updateTitle();
        m_wait.start();
    } else {
        look();
    }
}

/// Reads the file under the cursor, or takes it from those that are kept.
void QuickView::look() {
    if (!m_list || !m_list->cursor())
        return;
    m_wait.stop();
    m_path = joined(m_list->folder(), m_list->cursorPath());
    updateTitle();
    ++m_request;
    for (const Loaded &kept : std::as_const(m_kept)) {
        if (kept->path == m_path) {
            present(kept);
            return;
        }
    }
    m_slow.start();
    const int request = m_request;
    read(m_path, false, [this, request](const Loaded &preview) {
        if (request == m_request)
            present(preview);
    });
}

void QuickView::read(const QByteArray &path, bool whole, std::function<void(Loaded)> done) {
    auto promise = std::make_shared<QPromise<Loaded>>();
    promise->future().then(this, [this, done = std::move(done)](const Loaded &preview) {
        m_kept.removeIf([&](const Loaded &kept) { return kept->path == preview->path; });
        m_kept.append(preview);
        if (m_kept.size() > mostKept)
            m_kept.removeFirst();
        done(preview);
    });
    QThreadPool::globalInstance()->start([promise, path, whole] {
        promise->start();
        promise->addResult(std::make_shared<const Preview>(loadPreview(path, whole)));
        promise->finish();
    });
}

/// The next file in the same direction is probably wanted next.
void QuickView::readNeighbours() {
    if (!m_list)
        return;
    const QByteArray next = m_list->pathBeside(m_direction);
    if (next.isEmpty())
        return;
    const QByteArray path = joined(m_list->folder(), next);
    for (const Loaded &kept : std::as_const(m_kept))
        if (kept->path == path)
            return;
    read(path, false, [](const Loaded &) {});
}

// ---- Showing ----

void QuickView::present(const Loaded &preview) {
    m_slow.stop();
    m_shown = preview;
    switch (preview->kind) {
    case Preview::Kind::Picture:
        m_picture->setPicture(preview->picture, preview->pictureSize);
        showOnly(m_picture);
        break;
    case Preview::Kind::Markdown:
    case Preview::Kind::Text:
    case Preview::Kind::Bytes:
        presentText();
        break;
    case Preview::Kind::Pdf:
        presentPdf();
        break;
    case Preview::Kind::Folder:
        m_message->setText(tr("%1 folders and %2 files")
                               .arg(formatCount(static_cast<qint64>(preview->folders)),
                                    formatCount(static_cast<qint64>(preview->files))));
        showOnly(m_message);
        break;
    case Preview::Kind::Problem:
        m_message->setText(preview->text);
        showOnly(m_message);
        break;
    }
    updateTitle();
    updateFacts();
    place();
    if (!m_opened)
        move(true);
    readNeighbours();
}

void QuickView::showOnly(QWidget *widget) {
    m_content = widget;
    for (QWidget *one : QList<QWidget *>{m_picture, m_text, m_page, m_message})
        one->setVisible(one == widget);
#ifdef NC_PDF
    m_pages->setVisible(m_pages == widget);
#endif
    const bool markdown =
        m_shown && m_shown->kind == Preview::Kind::Markdown && widget != m_message;
    m_views->setVisible(markdown);
    m_smaller->setVisible(widget != m_message);
    m_larger->setVisible(widget != m_message);
}

void QuickView::presentText() {
    const Preview &preview = *m_shown;
    if (preview.kind == Preview::Kind::Markdown && !m_asSource) {
        m_page->clear();
        static_cast<Page *>(m_page)->folder = parentOf(preview.path);
        m_page->document()->setMarkdown(preview.text);
        styleMarkdown();
        showOnly(m_page);
        // The page scrolls to its text cursor, which stands at the end of what was put in.
        m_page->setTextCursor(QTextCursor(m_page->document()));
        m_page->verticalScrollBar()->setValue(0);
        return;
    }
    const bool prose = preview.language.isEmpty() && preview.kind == Preview::Kind::Text;
    m_text->clear();
    m_highlighter->setLanguage(preview.text.size() > mostColoured ? QString() : preview.language);
    m_text->setLineWrapMode(prose || preview.kind == Preview::Kind::Markdown
                                ? QPlainTextEdit::WidgetWidth
                                : QPlainTextEdit::NoWrap);
    m_text->setPlainText(preview.text);
    showOnly(m_text);
}

/// Air between the lines, coloured headings, plates behind code.
void QuickView::styleMarkdown() {
    const Colors &colors = Theme::the().colors();
    const CodeColors code = codeColors(colors.dark);
    const std::array<QColor, 6> headings{code.name,   code.keyword, code.string,
                                         code.number, code.name,    code.comment};
    QTextDocument *document = m_page->document();
    document->setDocumentMargin(px(12));
    QTextCursor cursor(document);
    const auto isCodeBlock = [](const QTextBlock &block) {
        const QTextBlockFormat format = block.blockFormat();
        return block.isValid() &&
               (format.hasProperty(QTextFormat::BlockCodeFence) ||
                format.hasProperty(QTextFormat::BlockCodeLanguage) || format.nonBreakableLines());
    };
    cursor.beginEditBlock();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        cursor.setPosition(block.position());
        QTextBlockFormat format = block.blockFormat();
        const int level = format.headingLevel();
        const bool isCode = isCodeBlock(block);
        if (level > 0) {
            format.setTopMargin(px(level <= 2 ? 22 : 16));
            format.setBottomMargin(px(8));
            QTextCharFormat text;
            constexpr std::array sizes{28, 23, 19, 17, 16, 15};
            const auto index = static_cast<size_t>(qBound(1, level, 6) - 1);
            text.setProperty(QTextFormat::FontPixelSize, px(sizes.at(index) + m_textZoom));
            text.setForeground(headings.at(index));
            text.setFontWeight(QFont::DemiBold);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(text);
        } else if (isCode) {
            format.setBackground(colors.tint(0.06));
            format.setLeftMargin(px(8));
            format.setBottomMargin(isCodeBlock(block.next()) ? 0 : px(14));
            QTextCharFormat text;
            text.setFont(monoFont(13 + m_textZoom));
            text.setForeground(code.string);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(text);
        } else {
            if (!block.textList())
                format.setBottomMargin(px(10));
            format.setLineHeight(140, QTextBlockFormat::ProportionalHeight);
        }
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    // Code inside of a line.
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            if (!part.charFormat().fontFixedPitch() || block.blockFormat().nonBreakableLines())
                continue;
            cursor.setPosition(part.position());
            cursor.setPosition(part.position() + part.length(), QTextCursor::KeepAnchor);
            QTextCharFormat text;
            text.setFontFamilies(monoFont(13).families());
            text.setForeground(code.string);
            text.setBackground(colors.tint(0.08));
            cursor.mergeCharFormat(text);
        }
    }
    cursor.endEditBlock();
}

void QuickView::presentPdf() {
#ifdef NC_PDF
    m_document->close();
    const QPdfDocument::Error error = m_document->load(readable(m_shown->path));
    if (error == QPdfDocument::Error::None) {
        m_pages->setZoomMode(QPdfView::ZoomMode::FitToWidth);
        showOnly(m_pages);
        m_pages->verticalScrollBar()->setValue(0);
        return;
    }
    m_message->setText(
        error == QPdfDocument::Error::IncorrectPassword
            ? tr("This PDF is protected by a password. Press O to open it in another application.")
            : tr("This PDF cannot be read. It may be damaged."));
#else
    m_message->setText(
        tr("This build cannot show PDF files. Press O to open the file in another application."));
#endif
    showOnly(m_message);
}

void QuickView::updateTitle() {
    const QString name = readable(nameOf(m_path));
    m_title->setText(
        QFontMetrics(m_title->font())
            .elidedText(name, Qt::ElideMiddle, qMax(px(120), cardRect().width() - px(430))));
    if (m_list && m_list->listing() && m_list->cursor()) {
        const auto row = m_list->listing()->rowOfId(*m_list->cursor());
        m_count->setText(
            row ? tr("%1 of %2")
                      .arg(formatCount(static_cast<qint64>(*row) + 1),
                           formatCount(static_cast<qint64>(m_list->listing()->count())))
                : QString());
    }
}

void QuickView::updateFacts() {
    if (!m_shown)
        return;
    QStringList facts;
    const Preview &preview = *m_shown;
    if (preview.kind == Preview::Kind::Picture)
        facts << u"%1 × %2"_s.arg(preview.pictureSize.width()).arg(preview.pictureSize.height())
              << u"%1 %"_s.arg(m_picture->percent());
#ifdef NC_PDF
    if (m_content == m_pages)
        facts << (m_document->pageCount() == 1 ? tr("1 page")
                                               : tr("%1 pages").arg(m_document->pageCount()));
#endif
    if (preview.lines > 0)
        facts << (preview.lines == 1 ? tr("1 line")
                                     : tr("%1 lines")
                                           .arg(formatCount(preview.lines) +
                                                (preview.isCut ? u"+"_s : QString())));
    if (preview.kind != Preview::Kind::Folder && preview.kind != Preview::Kind::Problem)
        facts << formatSize(static_cast<quint64>(preview.size));
    if (preview.modified != 0)
        facts << formatDate(preview.modified);
    if (preview.isCut)
        facts << tr("only the beginning is shown");
    m_facts->setText(facts.join(u"   ·   "_s));
    m_hint->setText(tr("←  →  next file     O  open     F  fill the window"));
}

// ---- Size and motion ----

/// The shape follows the file: a picture by its proportions, a text by its length.
QSize QuickView::wantedSize() const {
    const int around = px(44 + 8 + 8 + 28);
    const QSize most = size() - QSize(px(48), px(48));
    if (m_wide || !m_shown)
        return most;
    QSize wanted(px(900), most.height());
    if (m_content == m_message) {
        wanted = {px(560), px(280)};
    } else if (m_shown->kind == Preview::Kind::Picture) {
        const double ratio = devicePixelRatioF();
        QSizeF picture = QSizeF(m_shown->pictureSize) / ratio;
        const QSizeF room = most - QSize(px(26), around);
        if (picture.width() > room.width() || picture.height() > room.height())
            picture.scale(room, Qt::KeepAspectRatio);
        wanted = picture.toSize() + QSize(px(26), around);
    } else if (m_content == m_text) {
        const int line = QFontMetrics(m_text->font()).lineSpacing();
        const auto lines = static_cast<int>(qMin<qsizetype>(2000, m_shown->text.count(u'\n') + 2));
        wanted.setHeight(lines * line + around + px(16));
#ifdef NC_PDF
    } else if (m_content == m_pages && m_document->pageCount() > 0) {
        const QSizeF page = m_document->pagePointSize(0);
        const int height = most.height() - around;
        wanted.setWidth(qRound(height * page.width() / qMax(1.0, page.height())) + px(40));
#endif
    }
    return wanted.expandedTo({px(640), px(260)}).boundedTo(most);
}

QRect QuickView::cardRect() const {
    const QSize wanted = wantedSize();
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
    updateTitle();
    updateFacts();
}

void QuickView::setWide(bool wide) {
    m_wide = wide;
    m_wideButton->setOn(wide);
    place();
}

/// Grows out of the icon of the file, and goes back into the one that was reached.
void QuickView::move(bool opening) {
    m_opened = true;
    const QRect icon = m_list ? m_list->cursorIconRect() : QRect();
    const QPoint corner = m_list ? m_list->viewport()->mapTo(m_window, icon.topLeft()) : QPoint();
    m_from = icon.isValid() ? QRect(corner, icon.size()) : QRect(rect().center(), QSize(1, 1));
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

void QuickView::zoom(int by) {
    if (m_content == m_picture) {
        by == 0 ? m_picture->resetZoom() : m_picture->zoom(by > 0 ? 1.25 : 0.8);
#ifdef NC_PDF
    } else if (m_content == m_pages) {
        if (by == 0) {
            m_pages->setZoomMode(QPdfView::ZoomMode::FitToWidth);
            return;
        }
        double factor = m_pages->zoomFactor();
        if (m_pages->zoomMode() == QPdfView::ZoomMode::FitToWidth) {
            const double page = m_document->pagePointSize(0).width() * m_pages->logicalDpiX() / 72;
            factor = (m_pages->viewport()->width() - px(12)) / qMax(1.0, page);
        }
        m_pages->setZoomMode(QPdfView::ZoomMode::Custom);
        m_pages->setZoomFactor(qBound(0.2, factor * (by > 0 ? 1.2 : 1 / 1.2), 8.0));
#endif
    } else if (m_content != m_message) {
        m_textZoom = by == 0 ? 0 : qBound(-5, m_textZoom + by, 24);
        applyLooks();
        if (m_content == m_page)
            presentText();
    }
}

void QuickView::switchView() {
    if (!m_shown || m_shown->kind != Preview::Kind::Markdown)
        return;
    m_asSource = !m_asSource;
    m_views->setCurrent(m_asSource ? 1 : 0);
    presentText();
}

void QuickView::keyPressEvent(QKeyEvent *event) {
    event->accept();
    auto *area = qobject_cast<QAbstractScrollArea *>(m_content);
    QScrollBar *bar = area ? area->verticalScrollBar() : nullptr;
    const auto scroll = [bar](int to) {
        if (bar)
            bar->setValue(to);
    };
    if (event->matches(QKeySequence::Copy)) {
        if (m_content == m_text)
            m_text->copy();
        else if (m_content == m_page)
            m_page->copy();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        if (m_content == m_text)
            m_text->selectAll();
        else if (m_content == m_page)
            m_page->selectAll();
        return;
    }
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
    case Qt::Key_PageUp:
        scroll(bar ? bar->value() - bar->pageStep() : 0);
        return;
    case Qt::Key_PageDown:
        scroll(bar ? bar->value() + bar->pageStep() : 0);
        return;
    case Qt::Key_Home:
        scroll(0);
        return;
    case Qt::Key_End:
        scroll(bar ? bar->maximum() : 0);
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoom(1);
        return;
    case Qt::Key_Minus:
    case Qt::Key_Underscore:
        zoom(-1);
        return;
    case Qt::Key_0:
        zoom(0);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_O:
        emit m_openButton->clicked();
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
        switchView();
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
    m_grabbed =
        event->button() == Qt::LeftButton && event->position().y() < card.top() + px(52) && !m_wide;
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
    if (card.contains(event->position().toPoint()) && event->position().y() < card.top() + px(52))
        setWide(!m_wide);
}

bool QuickView::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Resize) {
        setGeometry(m_window->rect());
        place();
    }
    return QWidget::eventFilter(watched, event);
}
