#include "file_view.h"

#include "controls.h"
#include "dialog.h"
#include "folder_view.h"
#include "format.h"
#include "highlighter.h"
#include "latin_key.h"
#include "markdown.h"
#include "picture_view.h"
#include "sheet_view.h"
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
    QHash<QString, QImage> pictures; ///< Those that a document brings with it.

protected:
    QVariant loadResource(int type, const QUrl &name) override {
        if (type != QTextDocument::ImageResource)
            return {};
        const int widest = qMax(px(200), viewport()->width() - px(80));
        if (const QImage mine = pictures.value(name.toString(QUrl::FullyDecoded)); !mine.isNull())
            return mine.width() > widest ? mine.scaledToWidth(widest, Qt::SmoothTransformation)
                                         : mine;
        return pictureForPage(folder, name, widest);
    }
};

/// Whether the file is a text that a person can change.
bool isWritten(const Preview &preview) {
    return preview.kind == Preview::Kind::Text || preview.kind == Preview::Kind::Markdown ||
           !preview.source.isEmpty();
}

} // namespace

FileView::FileView(QWidget *parent)
    : QWidget(parent), m_picture(new PictureView(this)), m_text(new QPlainTextEdit(this)),
      m_highlighter(new Highlighter(m_text->document())), m_page(new Page(this)),
      m_sheets(new SheetView(this)), m_folder(new FolderView(this)),
      m_message(new Label({}, 14, Weight::Normal, Ink::Second, this)) {
    setFocusPolicy(Qt::NoFocus);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    all->addWidget(m_picture);
    all->addWidget(m_text);
    all->addWidget(m_page);
    all->addWidget(m_sheets);
    all->addWidget(m_folder);
    all->addWidget(m_message);
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_picture->setFocusPolicy(Qt::NoFocus);

    m_text->setReadOnly(true);
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_page->setOpenLinks(false);
    m_page->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_sheets->setFocusPolicy(Qt::NoFocus);
    m_sheets->setContextMenuPolicy(Qt::NoContextMenu);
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
    connect(m_folder, &FolderView::wanted, this, &FileView::pathWanted);
    connect(m_folder, &FolderView::counted, this, &FileView::factsChanged);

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
    if (m_isEditing && path == m_path) {
        m_editor->lookAgain();
        return;
    }
    if (path != m_path)
        m_isEditWanted = false;
    if (m_isEditing) {
        m_isEditing = false;
        emit editingChanged();
    }
    stopReading();
    if (path != m_path)
        m_folder->leave();
    m_path = path;
    ++m_request;
    for (const Loaded &kept : std::as_const(m_kept)) {
        if (kept->path == path) {
            const Loaded before = kept;
            // A folder may have been left before it was counted.
            if (before != m_shown ||
                (before->kind == Preview::Kind::Folder && m_folder->isInterrupted()))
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
    m_isEditWanted = false;
    if (m_isEditing) {
        m_isEditing = false;
        emit editingChanged();
    }
    stopReading();
    m_folder->leave();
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
    m_folder->leave();
    if (preview->kind == Preview::Kind::Folder) {
        // What was shown stays until the first things are counted.
        disconnect(m_folder, &FolderView::ready, this, nullptr);
        connect(m_folder, &FolderView::ready, this, [this, preview] {
            m_slow.stop();
            m_shown = preview;
            showOnly(m_folder);
            emit changed();
        });
        m_folder->showFolder(preview);
        return;
    }
    m_slow.stop();
    m_shown = preview;
    switch (preview->kind) {
    case Preview::Kind::Picture:
        m_picture->setPicture(preview->picture, preview->pictureSize);
        showOnly(m_picture);
        break;
    case Preview::Kind::Markdown:
    case Preview::Kind::Document:
    case Preview::Kind::Text:
    case Preview::Kind::Bytes:
        presentText();
        break;
    case Preview::Kind::Pdf:
        presentPdf();
        break;
    case Preview::Kind::Folder:
    case Preview::Kind::Problem:
        m_message->setText(preview->text);
        showOnly(m_message);
        break;
    }
    emit changed();
    if (std::exchange(m_isEditWanted, false))
        beginEditing();
}

void FileView::showOnly(QWidget *widget) {
    m_content = widget;
    if (m_editor) {
        m_editor->setVisible(widget == m_editor);
        if (widget != m_editor)
            m_editor->close();
    }
    for (QWidget *one : QList<QWidget *>{m_picture, m_text, m_page, m_sheets, m_folder, m_message})
        one->setVisible(one == widget);
#ifdef NC_PDF
    m_pages->setVisible(m_pages == widget);
#endif
}

void FileView::presentText() {
    const Preview &preview = *m_shown;
    const bool isDocument = preview.kind == Preview::Kind::Document;
    if ((isDocument || preview.kind == Preview::Kind::Markdown) && !(m_asSource && hasSource())) {
        m_placeAfter = isDocument ? std::nullopt : m_placeAfter;
        if (!preview.sheets.isEmpty()) {
            m_sheets->setSheets(preview.sheets);
            showOnly(m_sheets);
            return;
        }
        auto *page = static_cast<Page *>(m_page);
        // Only a page that lies on the disk names pictures beside it.
        page->folder = preview.archive.isEmpty() && (!isDocument || !preview.source.isEmpty())
                           ? parentOf(preview.path)
                           : QByteArray();
        page->pictures = preview.pictures;
        // A page that is finished before it is shown is laid out only once.
        auto *document = new QTextDocument(m_page);
        document->setDefaultFont(m_page->document()->defaultFont());
        document->setMarkdown(preview.text);
        styleMarkdown(document, m_textZoom);
        m_page->setDocument(document);
        showOnly(m_page);
        // The page scrolls to its text cursor, which stands at the end of what was put in.
        m_page->setTextCursor(QTextCursor(m_page->document()));
        const TextEditor::Place place = m_placeAfter.value_or(TextEditor::Place{});
        m_placeAfter.reset();
        QScrollBar *bar = m_page->verticalScrollBar();
        bar->setValue(qRound(place.share * (bar->maximum() + bar->pageStep())));
        return;
    }
    const bool prose = preview.language.isEmpty() && preview.kind == Preview::Kind::Text;
    m_text->clear();
    const QString &text = isDocument ? preview.source : preview.text;
    m_highlighter->setLanguage(text.size() > mostColoured ? QString() : preview.language);
    m_text->setLineWrapMode(prose || preview.kind == Preview::Kind::Markdown
                                ? QPlainTextEdit::WidgetWidth
                                : QPlainTextEdit::NoWrap);
    m_text->setPlainText(text);
    showOnly(m_text);
    if (m_placeAfter) {
        const QTextBlock block = m_text->document()->findBlockByNumber(m_placeAfter->line);
        m_text->verticalScrollBar()->setValue(block.firstLineNumber());
        m_placeAfter.reset();
    }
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

// ---- Changing it ----

bool FileView::canEdit() const {
    return m_shown && !m_isEditing && m_shown->path == m_path && m_shown->archive.isEmpty() &&
           !m_shown->isCut && isWritten(*m_shown);
}

void FileView::edit() {
    if (m_isEditing || m_path.isEmpty())
        return;
    // What is shown may still be the file before.
    if (m_shown && m_shown->path == m_path)
        beginEditing();
    else
        m_isEditWanted = true;
}

void FileView::beginEditing() {
    if (!canEdit()) {
        showProblem(window(), tr("This cannot be changed here"),
                    !isWritten(*m_shown) ? tr("Only texts can be changed here.")
                    : m_shown->isCut
                        ? tr("Only texts up to 2 MB can be changed here.")
                        : tr("The file is in an archive. Copy it out of there to change it."));
        return;
    }
    if (!m_editor) {
        m_editor = new TextEditor(this);
        m_editor->hide();
        layout()->addWidget(m_editor);
        connect(m_editor, &TextEditor::opened, this, [this] {
            const bool isNew = !std::exchange(m_isEditing, true);
            showOnly(m_editor);
            if (isNew) {
                m_editor->takeKeys();
                emit editingChanged();
            }
            emit changed();
        });
        connect(m_editor, &TextEditor::notOpened, this, [this](const QString &problem) {
            m_editor->close();
            showProblem(window(), tr("This cannot be changed here"), problem);
        });
        connect(m_editor, &TextEditor::zoomWanted, this, &FileView::zoom);
        connect(m_editor, &TextEditor::stateChanged, this, &FileView::factsChanged);
    }
    TextEditor::Place place;
    if (m_content == m_text) {
        place.line = m_text->cursorForPosition({0, 0}).blockNumber();
    } else {
        const QScrollBar *bar = m_page->verticalScrollBar();
        place.share = static_cast<double>(bar->value()) / (bar->maximum() + bar->pageStep());
    }
    m_editor->setSourceShown(m_asSource);
    m_editor->setZoom(m_textZoom);
    m_editor->open(m_path, m_shown->language, m_shown->kind == Preview::Kind::Markdown, place);
}

void FileView::endEditing() {
    if (!m_isEditing)
        return;
    m_placeAfter = m_editor->place();
    m_isEditing = false;
    emit editingChanged();
    m_kept.removeIf([this](const Loaded &kept) { return kept->path == m_path; });
    // The text stays until the file is read again.
    stopReading();
    ++m_request;
    m_slow.start();
    readNow();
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
    if (const qsizetype lines = m_isEditing ? m_editor->lines() : preview.lines; lines > 0)
        details << (lines == 1
                        ? tr("1 line")
                        : tr("%1 lines")
                              .arg(formatCount(lines) + (preview.isCut ? u"+"_s : QString())));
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
    if (m_isEditing)
        return m_editor->isPage();
    return m_shown && (m_shown->kind == Preview::Kind::Markdown || !m_shown->source.isEmpty());
}

void FileView::setSourceShown(bool source) {
    if (source == m_asSource)
        return;
    m_asSource = source;
    if (m_isEditing) {
        m_editor->setSourceShown(source);
        emit changed();
    } else if (hasSource()) {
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
    if (m_content == m_folder) {
        const int width = qMin(px(780), room.width());
        return {width, m_folder->heightFor(width)};
    }
    if (m_content == m_sheets)
        return m_sheets->contentSize().expandedTo({px(420), px(160)}).boundedTo(room);
    QSize wanted(px(874), room.height());
    if (m_content == m_text) {
        const int line = QFontMetrics(m_text->font()).lineSpacing();
        const auto lines = static_cast<int>(qMin<qsizetype>(
            2000, (m_shown->source.isEmpty() ? m_shown->text : m_shown->source).count(u'\n') + 2));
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
    return m_content != m_message && (m_content != m_folder || m_shown->readme);
}

void FileView::setCountsFarFolders(bool counts) {
    m_folder->setReach(counts ? FolderDigest::Reach::Everywhere : FolderDigest::Reach::NotFar);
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
        if (m_editor)
            m_editor->setZoom(m_textZoom);
        m_folder->setZoom(m_textZoom);
        m_sheets->setZoom(m_textZoom);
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
        else if (m_content == m_sheets)
            m_sheets->copy();
        else if (m_content == m_page)
            m_page->copy();
        return true;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        if (m_content == m_text)
            m_text->selectAll();
        else if (m_content == m_sheets)
            m_sheets->selectAll();
        else if (m_content == m_page)
            m_page->selectAll();
        return true;
    }
    if (m_content == m_sheets && m_sheets->handleKey(event))
        return true;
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
