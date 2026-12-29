#include "file_view.h"

#include "controls.h"
#include "format.h"
#include "highlighter.h"
#include "latin_key.h"
#include "picture_view.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QBoxLayout>
#include <QFuture>
#include <QKeyEvent>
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

constexpr qsizetype mostKept = 6;
/// Colouring a longer text would hold up the window.
constexpr qsizetype mostColoured = 400'000;

/// Pages from files show pictures of the disk beside them, and nothing from the network.
class Page : public QTextBrowser {
public:
    using QTextBrowser::QTextBrowser;
    QByteArray folder; ///< Empty for a page in an archive: unpacking here would hold up the window.

protected:
    QVariant loadResource(int type, const QUrl &name) override {
        if (type != QTextDocument::ImageResource || folder.isEmpty() ||
            !(name.isRelative() || name.isLocalFile()))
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

} // namespace

FileView::FileView(QWidget *parent)
    : QWidget(parent), m_picture(new PictureView(this)), m_text(new QPlainTextEdit(this)),
      m_highlighter(new Highlighter(m_text->document())), m_page(new Page(this)),
      m_message(new Label({}, 14, Weight::Normal, Ink::Second, this)) {
    setFocusPolicy(Qt::NoFocus);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    all->addWidget(m_picture);
    all->addWidget(m_text);
    all->addWidget(m_page);
    all->addWidget(m_message);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_picture->setFocusPolicy(Qt::NoFocus);

    m_text->setReadOnly(true);
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_page->setOpenLinks(false);
    m_page->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QList<QAbstractScrollArea *> areas{m_text, m_page};
#ifdef NC_PDF
    m_document = new QPdfDocument(this);
    m_pages = new QPdfView(this);
    m_pages->setDocument(m_document);
    m_pages->setPageMode(QPdfView::PageMode::MultiPage);
    m_pages->setZoomMode(QPdfView::ZoomMode::FitToWidth);
    all->addWidget(m_pages);
    areas.append(m_pages);
#endif
    for (QAbstractScrollArea *area : std::as_const(areas)) {
        area->setFrameShape(QFrame::NoFrame);
        area->setFocusPolicy(Qt::NoFocus);
        area->setContextMenuPolicy(Qt::NoContextMenu);
        new ThinScrollBar(area);
    }
    applyLooks();
    showOnly(m_message);

    connect(m_picture, &PictureView::zoomed, this, &FileView::factsChanged);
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
    connect(&Theme::the(), &Theme::changed, this, &FileView::applyLooks);

    m_slow.setSingleShot(true);
    m_slow.setInterval(350);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        m_shown.reset();
        m_message->setText(tr("Loading…"));
        showOnly(m_message);
        emit changed();
    });
}

FileView::~FileView() {
    stopReading();
}

/// Only an archive makes this worthwhile; everything else is read in a moment.
void FileView::stopReading() {
    if (m_goOn)
        *m_goOn = false;
    m_goOn = std::make_shared<std::atomic<bool>>(true);
}

void FileView::applyLooks() {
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
    palette.setColor(QPalette::Dark, Qt::transparent);
    m_pages->setPalette(palette);
#endif
    if (m_shown)
        m_highlighter->rehighlight();
}

// ---- Reading ----

void FileView::showFile(const QByteArray &path) {
    stopReading();
    m_path = path;
    ++m_request;
    for (const Loaded &kept : std::as_const(m_kept)) {
        if (kept->path == path) {
            const Loaded before = kept;
            if (before != m_shown)
                present(before);
            checkAgain(before);
            return;
        }
    }
    m_slow.start();
    readNow();
}

void FileView::readNow() {
    const int request = m_request;
    read(m_path, false, [this, request](const Loaded &preview) {
        if (request == m_request)
            present(preview);
    });
}

/// Somebody may have changed the file since it was read. What is known stays until then.
void FileView::checkAgain(const Loaded &kept) {
    const int request = m_request;
    auto promise = std::make_shared<QPromise<bool>>();
    promise->future().then(this, [this, request](bool outdated) {
        if (outdated && request == m_request)
            readNow();
    });
    QThreadPool::globalInstance()->start([promise, kept] {
        promise->start();
        promise->addResult(isOutdated(*kept));
        promise->finish();
    });
}

void FileView::showNothing(const QString &text) {
    stopReading();
    ++m_request;
    m_slow.stop();
    m_path.clear();
    m_shown.reset();
    m_message->setText(text);
    showOnly(m_message);
    emit changed();
}

void FileView::read(const QByteArray &path, bool whole, std::function<void(Loaded)> done) {
    auto promise = std::make_shared<QPromise<Loaded>>();
    promise->future().then(this, [this, done = std::move(done)](const Loaded &preview) {
        if (preview->isGivenUp)
            return;
        m_kept.removeIf([&](const Loaded &kept) { return kept->path == preview->path; });
        // A password may come at any time.
        if (!preview->isLocked)
            m_kept.append(preview);
        if (m_kept.size() > mostKept)
            m_kept.removeFirst();
        done(preview);
    });
    QThreadPool::globalInstance()->start([promise, path, whole, goOn = m_goOn] {
        promise->start();
        promise->addResult(std::make_shared<const Preview>(loadPreview(path, whole, goOn)));
        promise->finish();
    });
}

void FileView::readAhead(const QByteArray &path) {
    for (const Loaded &kept : std::as_const(m_kept))
        if (kept->path == path)
            return;
    read(path, false, [](const Loaded &) {});
}

// ---- Showing ----

void FileView::present(const Loaded &preview) {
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
    emit changed();
}

void FileView::showOnly(QWidget *widget) {
    m_content = widget;
    for (QWidget *one : QList<QWidget *>{m_picture, m_text, m_page, m_message})
        one->setVisible(one == widget);
#ifdef NC_PDF
    m_pages->setVisible(m_pages == widget);
#endif
}

void FileView::presentText() {
    const Preview &preview = *m_shown;
    if (preview.kind == Preview::Kind::Markdown && !m_asSource) {
        m_page->clear();
        static_cast<Page *>(m_page)->folder =
            preview.archive.isEmpty() ? parentOf(preview.path) : QByteArray();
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
void FileView::styleMarkdown() {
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

void FileView::presentPdf() {
#ifdef NC_PDF
    m_document->close();
    const QPdfDocument::Error error = m_document->load(readable(m_shown->file));
    if (error == QPdfDocument::Error::None) {
        m_pages->setZoomMode(QPdfView::ZoomMode::FitToWidth);
        showOnly(m_pages);
        m_pages->verticalScrollBar()->setValue(0);
        return;
    }
    m_message->setText(
        error == QPdfDocument::Error::IncorrectPassword
            ? tr("This PDF is protected by a password. Open it in another application to read it.")
            : tr("This PDF cannot be read. It may be damaged."));
#else
    m_message->setText(
        tr("This build cannot show PDF files. Open the file in another application."));
#endif
    showOnly(m_message);
}

// ---- What is known about it ----

QStringList FileView::details() const {
    QStringList details;
    if (!m_shown)
        return details;
    const Preview &preview = *m_shown;
    if (preview.kind == Preview::Kind::Picture)
        details << u"%1 × %2"_s.arg(preview.pictureSize.width()).arg(preview.pictureSize.height());
#ifdef NC_PDF
    if (m_content == m_pages)
        details << (m_document->pageCount() == 1 ? tr("1 page")
                                                 : tr("%1 pages").arg(m_document->pageCount()));
#endif
    if (preview.lines > 0)
        details << (preview.lines == 1 ? tr("1 line")
                                       : tr("%1 lines")
                                             .arg(formatCount(preview.lines) +
                                                  (preview.isCut ? u"+"_s : QString())));
    return details;
}

QStringList FileView::facts() const {
    QStringList facts = details();
    if (!m_shown)
        return facts;
    const Preview &preview = *m_shown;
    if (preview.kind == Preview::Kind::Picture)
        facts << u"%1 %"_s.arg(m_picture->percent());
    if (preview.kind != Preview::Kind::Folder && preview.kind != Preview::Kind::Problem)
        facts << formatSize(static_cast<quint64>(preview.size));
    if (preview.modified != 0)
        facts << formatDate(preview.modified);
    if (preview.isCut)
        facts << tr("only the beginning is shown");
    return facts;
}

bool FileView::hasSource() const {
    return m_shown && m_shown->kind == Preview::Kind::Markdown;
}

void FileView::setSourceShown(bool source) {
    if (source == m_asSource)
        return;
    m_asSource = source;
    if (hasSource()) {
        presentText();
        emit changed();
    }
}

/// The shape follows the file: a picture by its proportions, a text by its length.
QSize FileView::wantedSize(const QSize &room) const {
    if (!m_shown || m_content == m_message)
        return {px(534), px(192)};
    if (m_shown->kind == Preview::Kind::Picture) {
        QSizeF picture = QSizeF(m_shown->pictureSize) / devicePixelRatioF();
        if (picture.width() > room.width() || picture.height() > room.height())
            picture.scale(room, Qt::KeepAspectRatio);
        return picture.toSize();
    }
    QSize wanted(px(874), room.height());
    if (m_content == m_text) {
        const int line = QFontMetrics(m_text->font()).lineSpacing();
        const auto lines = static_cast<int>(qMin<qsizetype>(2000, m_shown->text.count(u'\n') + 2));
        wanted.setHeight(lines * line + px(16));
#ifdef NC_PDF
    } else if (m_content == m_pages && m_document->pageCount() > 0) {
        const QSizeF page = m_document->pagePointSize(0);
        wanted.setWidth(qRound(room.height() * page.width() / qMax(1.0, page.height())) + px(14));
#endif
    }
    return wanted;
}

// ---- Keys ----

bool FileView::canZoom() const {
    return m_content != m_message;
}

void FileView::zoom(int by) {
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

bool FileView::handleKey(QKeyEvent *event) {
    auto *area = qobject_cast<QAbstractScrollArea *>(m_content);
    QScrollBar *bar = area ? area->verticalScrollBar() : nullptr;
    const auto scroll = [bar](int to) {
        if (bar)
            bar->setValue(to);
        return bar != nullptr;
    };
    if (event->matches(QKeySequence::Copy)) {
        if (m_content == m_text)
            m_text->copy();
        else if (m_content == m_page)
            m_page->copy();
        return true;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        if (m_content == m_text)
            m_text->selectAll();
        else if (m_content == m_page)
            m_page->selectAll();
        return true;
    }
    switch (latinKey(event)) {
    case Qt::Key_PageUp:
        return scroll(bar ? bar->value() - bar->pageStep() : 0);
    case Qt::Key_PageDown:
        return scroll(bar ? bar->value() + bar->pageStep() : 0);
    case Qt::Key_Home:
        return scroll(0);
    case Qt::Key_End:
        return scroll(bar ? bar->maximum() : 0);
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoom(1);
        return true;
    case Qt::Key_Minus:
    case Qt::Key_Underscore:
        zoom(-1);
        return true;
    case Qt::Key_0:
        zoom(0);
        return true;
    default:
        return false;
    }
}
