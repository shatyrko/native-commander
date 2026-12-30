#include "text_editor.h"

#include "dialog.h"
#include "highlighter.h"
#include "latin_key.h"
#include "markdown_styler.h"
#include "native_commander.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QBoxLayout>
#include <QFuture>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QPromise>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QThreadPool>

#include <mutex>

using namespace Qt::StringLiterals;

namespace {

constexpr quint64 mostBytes = 2 * 1024 * 1024;
/// A longer line would take seconds to lay out, after every key.
constexpr qsizetype longestLine = 20'000;
/// Colouring a longer text would hold up the window.
constexpr qsizetype mostColoured = 400'000;
/// A page is laid out as a whole, so a longer text is better changed as it is written.
constexpr qsizetype longestPage = 200'000;

/// What a document has between its paragraphs stands for the ends of lines, and nothing else does.
QString textOf(const QTextDocument *document) {
    QString text = document->toRawText();
    text.replace(QChar::ParagraphSeparator, u'\n');
    return text;
}

bool hasEndlessLine(const QString &text) {
    qsizetype start = 0;
    while (start < text.size()) {
        qsizetype end = text.indexOf(u'\n', start);
        if (end < 0)
            end = text.size();
        if (end - start > longestLine)
            return true;
        start = end + 1;
    }
    return false;
}

/// Tabs, or so many spaces, as the text already does it.
QString stepOf(const QString &text) {
    static const QRegularExpression indented(u"^(\\t| {2,8})\\S"_s,
                                             QRegularExpression::MultilineOption);
    const QRegularExpressionMatch first = indented.match(text);
    return first.hasMatch() ? first.captured(1) : u"    "_s;
}

} // namespace

/// Asking the disk can take a while, too, so that happens in the background like saving.
struct TextEditor::File {
    NcTextFile *handle;
    std::mutex mutex;

    explicit File(NcTextFile *file) : handle(file) {}
    ~File() { nc_text_free(handle); }
    Q_DISABLE_COPY_MOVE(File)
};

struct TextEditor::Read {
    std::shared_ptr<File> file;
    QString text;
    QString problem;
};

TextEditor::TextEditor(QWidget *parent)
    : QWidget(parent), m_code(new QPlainTextEdit(this)),
      m_highlighter(new Highlighter(m_code->document())), m_page(new QTextEdit(this)),
      m_styler(new MarkdownStyler(this)), m_sourceHighlighter(new Highlighter(nullptr)) {
    m_sourceHighlighter->setParent(this);
    m_sourceHighlighter->setLanguage(u"markdown"_s);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    for (QAbstractScrollArea *area : QList<QAbstractScrollArea *>{m_code, m_page}) {
        all->addWidget(area);
        area->setFrameShape(QFrame::NoFrame);
        area->installEventFilter(this);
        area->hide();
        new ThinScrollBar(area);
    }
    m_page->setAcceptRichText(false);
    m_page->setAutoFormatting(QTextEdit::AutoNone);
    setFocusProxy(m_code);

    for (QTextDocument *document : {m_code->document(), m_page->document()})
        connect(document, &QTextDocument::modificationChanged, this, [this, document] {
            if (document == this->document())
                emit stateChanged();
        });
    connect(m_page, &QTextEdit::cursorPositionChanged, this,
            [this] { m_styler->setCurrentLine(m_page->textCursor().block()); });
    connect(&Theme::the(), &Theme::changed, this, &TextEditor::applyLooks);
    applyLooks();
}

TextEditor::~TextEditor() = default;

QTextDocument *TextEditor::document() const {
    return m_isMarkdown ? m_page->document() : m_code->document();
}

QTextCursor TextEditor::cursor() const {
    return m_isMarkdown ? m_page->textCursor() : m_code->textCursor();
}

void TextEditor::setCursor(const QTextCursor &cursor) {
    m_isMarkdown ? m_page->setTextCursor(cursor) : m_code->setTextCursor(cursor);
}

QWidget *TextEditor::field() const {
    return m_isMarkdown ? static_cast<QWidget *>(m_page) : m_code;
}

void TextEditor::takeKeys() {
    field()->setFocus();
}

QString TextEditor::text() const {
    return textOf(document());
}

int TextEditor::lines() const {
    return document()->blockCount();
}

/// The line at the upper edge.
TextEditor::Place TextEditor::place() const {
    const int line = m_isMarkdown ? m_page->cursorForPosition({0, 0}).blockNumber()
                                  : m_code->cursorForPosition({0, 0}).blockNumber();
    return {line, static_cast<double>(line) / lines()};
}

bool TextEditor::isChanged() const {
    return m_file && document()->isModified();
}

// ---- Reading ----

void TextEditor::open(const QByteArray &path, const QString &language, bool isMarkdown,
                      Place place) {
    close();
    m_path = path;
    m_language = language;
    m_isMarkdown = isMarkdown;
    read(place);
}

void TextEditor::close() {
    ++m_request;
    m_file.reset();
    m_isBusy = false;
    m_waiting.clear();
    m_path.clear();
    m_styler->setDocument(nullptr);
    m_sourceHighlighter->setDocument(nullptr);
    m_code->clear();
    m_page->clear();
}

void TextEditor::read(Place place, bool isAgain) {
    const int request = ++m_request;
    auto promise = std::make_shared<QPromise<Read>>();
    promise->future().then(this, [this, request, place, isAgain](const Read &read) {
        // Somebody may have begun to write in the meantime.
        if (request == m_request && (!isAgain || (read.problem.isEmpty() && !isUnsaved())))
            take(read, place);
    });
    QThreadPool::globalInstance()->start([promise, path = m_path] {
        promise->start();
        Read read;
        NcBytes text;
        NcError error;
        const auto *start = reinterpret_cast<const uint8_t *>(path.constData());
        NcTextFile *file =
            nc_text_open(start, static_cast<size_t>(path.size()), mostBytes, &text, &error);
        if (file) {
            read.file = std::make_shared<File>(file);
            read.text = QString::fromUtf8(reinterpret_cast<const char *>(text.data),
                                          static_cast<qsizetype>(text.length));
            nc_bytes_free(text);
            if (hasEndlessLine(read.text))
                read.problem = tr("A line of this text is too long to be changed here");
        } else if (error.code == NC_ERROR_TOO_LARGE) {
            read.problem = tr("This text is too long to be changed here");
        } else if (error.code == NC_ERROR_NOT_TEXT) {
            read.problem = tr("This text is not written in UTF-8, so it cannot be changed here");
        } else {
            read.problem = QString::fromUtf8(error.message);
        }
        promise->addResult(std::move(read));
        promise->finish();
    });
}

void TextEditor::take(const Read &read, Place place) {
    if (!read.problem.isEmpty()) {
        emit notOpened(read.problem);
        return;
    }
    const bool isLong = read.text.size() > longestPage;
    m_isMarkdown = m_isMarkdown && !isLong;
    m_styler->setDocument(nullptr);
    m_sourceHighlighter->setDocument(nullptr);
    m_highlighter->setLanguage(read.text.size() > mostColoured ? QString() : m_language);
    // Neither the first text nor the height of its lines is a step that could be undone.
    document()->setUndoRedoEnabled(false);
    if (m_isMarkdown) {
        m_page->setPlainText(read.text);
        QTextCursor all(m_page->document());
        all.select(QTextCursor::Document);
        QTextBlockFormat format;
        format.setLineHeight(135, QTextBlockFormat::ProportionalHeight);
        all.mergeBlockFormat(format);
    } else {
        const bool isProse = m_language.isEmpty() || m_language == "markdown"_L1;
        m_code->setLineWrapMode(isProse ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
        m_code->setPlainText(read.text);
    }
    document()->setUndoRedoEnabled(true);
    document()->setModified(false);
    // Some rare characters are something else for a document, and saving would lose them.
    if (textOf(document()) != read.text) {
        emit notOpened(tr("This text has characters that would be lost if it were changed here"));
        return;
    }
    m_file = read.file;
    m_step = stepOf(read.text);
    styleAll();
    m_page->setVisible(m_isMarkdown);
    m_code->setVisible(!m_isMarkdown);
    setFocusProxy(field());

    const int lines = document()->blockCount();
    const int line =
        qBound(0, place.line > 0 ? place.line : qRound(place.share * lines), lines - 1);
    QTextCursor cursor(document()->findBlockByNumber(line));
    setCursor(cursor);
    emit opened();
    // The line goes to the upper edge, where it was before. The layout has to be there for that.
    if (m_isMarkdown) {
        const double top =
            m_page->document()->documentLayout()->blockBoundingRect(cursor.block()).top();
        m_page->verticalScrollBar()->setValue(qRound(top));
    } else {
        m_code->verticalScrollBar()->setValue(cursor.block().firstLineNumber());
    }
}

void TextEditor::lookAgain() {
    if (!m_file || isUnsaved())
        return;
    auto promise = std::make_shared<QPromise<bool>>();
    promise->future().then(this, [this, file = m_file](bool isOutdated) {
        if (isOutdated && file == m_file && !isUnsaved())
            read({cursor().blockNumber(), 0}, true);
    });
    QThreadPool::globalInstance()->start([promise, file = m_file] {
        promise->start();
        const std::scoped_lock lock(file->mutex);
        promise->addResult(nc_text_is_outdated(file->handle));
        promise->finish();
    });
}

// ---- Saving ----

void TextEditor::save(std::function<void(bool)> done) {
    if (!m_file) {
        if (done)
            done(false);
        return;
    }
    if (done)
        m_waiting.append(std::move(done));
    if (m_isBusy)
        return;
    if (!isChanged()) {
        finish(true);
        return;
    }
    write(text(), false);
}

void TextEditor::write(const QString &text, bool anyway) {
    m_isBusy = true;
    m_savedRevision = document()->revision();
    emit stateChanged();
    struct Written {
        bool isDone = false;
        uint32_t code = 0;
        QString problem;
    };
    const int request = m_request;
    auto promise = std::make_shared<QPromise<Written>>();
    promise->future().then(this, [this, request](const Written &written) {
        if (request != m_request)
            return;
        m_isBusy = false;
        if (written.isDone) {
            // Somebody may have gone on writing in the meantime.
            const bool isAll = document()->revision() == m_savedRevision;
            if (isAll)
                document()->setModified(false);
            if (isAll || m_waiting.isEmpty())
                finish(true);
            else
                write(this->text(), false);
            return;
        }
        emit stateChanged();
        if (written.code == NC_ERROR_CHANGED)
            askWhatToDo(tr("Somebody else has changed this file"),
                        tr("It has another text on the disk now. If you save yours, that one is "
                           "lost."),
                        true);
        else if (written.code == NC_ERROR_NOT_FOUND)
            askWhatToDo(tr("The file is not there any more"),
                        tr("It was moved or deleted while you were writing. Saving makes it again "
                           "in the same place."),
                        false);
        else {
            showProblem(window(), tr("The text cannot be saved"),
                        written.problem + u"\n\n"_s +
                            tr("The file has its old text, and yours is still here."));
            finish(false);
        }
    });
    QThreadPool::globalInstance()->start([promise, file = m_file, text = text.toUtf8(), anyway] {
        promise->start();
        NcError error;
        Written written;
        const std::scoped_lock lock(file->mutex);
        written.isDone =
            nc_text_save(file->handle, reinterpret_cast<const uint8_t *>(text.constData()),
                         static_cast<size_t>(text.size()), anyway, &error);
        if (!written.isDone) {
            written.code = static_cast<uint32_t>(error.code);
            written.problem = QString::fromUtf8(error.message);
        }
        promise->addResult(written);
        promise->finish();
    });
}

void TextEditor::askWhatToDo(const QString &title, const QString &problem, bool canRead) {
    auto *dialog = new Dialog(window(), title, 460);
    auto *label = new Label(problem, 14, Weight::Normal, Ink::Second);
    label->setWordWrap(true);
    dialog->body()->addWidget(label);
    // However the window closes, whoever waits for the end hears of it.
    const auto isDecided = std::make_shared<bool>(false);
    connect(dialog, &Dialog::closed, this, [this, isDecided] {
        if (!*isDecided)
            finish(false);
    });
    Button *cancel =
        dialog->addButton(tr("Cancel"), Button::Kind::Usual, [dialog] { dialog->done(); });
    if (canRead)
        dialog->addButton(tr("Read the Other One"), Button::Kind::Usual, [this, dialog, isDecided] {
            *isDecided = true;
            dialog->done();
            document()->setModified(false);
            finish(false);
            read({cursor().blockNumber(), 0});
        });
    dialog->addButton(canRead ? tr("Save Mine") : tr("Save"),
                      canRead ? Button::Kind::Danger : Button::Kind::Main,
                      [this, dialog, isDecided] {
                          *isDecided = true;
                          dialog->done();
                          write(text(), true);
                      });
    // Enter must not decide about somebody else's work.
    if (canRead)
        dialog->setDefault(cancel);
    dialog->open(cancel);
}

void TextEditor::finish(bool saved) {
    const auto waiting = std::exchange(m_waiting, {});
    emit stateChanged();
    for (const auto &done : waiting)
        done(saved);
}

// ---- How it looks ----

void TextEditor::applyLooks() {
    const Colors &colors = Theme::the().colors();
    for (QWidget *widget : QList<QWidget *>{m_code, m_page}) {
        QPalette palette = widget->palette();
        palette.setColor(QPalette::Base, Qt::transparent);
        palette.setColor(QPalette::Text, colors.text);
        palette.setColor(QPalette::Highlight, colors.accent);
        palette.setColor(QPalette::HighlightedText, colors.onAccent);
        widget->setPalette(palette);
    }
    m_code->setFont(monoFont(13 + m_zoom));
    m_page->setFont(m_asSource ? monoFont(13 + m_zoom) : uiFont(16 + m_zoom));
    m_page->document()->setDocumentMargin(px(12));
    m_code->setTabStopDistance(4 * QFontMetricsF(m_code->font()).horizontalAdvance(u' '));
    m_page->setTabStopDistance(4 * QFontMetricsF(m_page->font()).horizontalAdvance(u' '));
    m_code->setCursorWidth(px(2));
    m_page->setCursorWidth(px(2));
    if (m_file)
        styleAll();
}

/// Only one of the two may colour the page.
void TextEditor::styleAll() {
    if (!m_isMarkdown) {
        m_highlighter->rehighlight();
        return;
    }
    const auto use = [this](QSyntaxHighlighter *wanted, QSyntaxHighlighter *other) {
        other->setDocument(nullptr);
        if (wanted->document() != m_page->document())
            wanted->setDocument(m_page->document());
        // At once, or the text would be seen without its style for a moment.
        wanted->rehighlight();
    };
    m_styler->setZoom(m_zoom);
    m_styler->setCurrentLine(m_page->textCursor().block());
    m_asSource ? use(m_sourceHighlighter, m_styler) : use(m_styler, m_sourceHighlighter);
}

void TextEditor::setSourceShown(bool source) {
    if (source == m_asSource)
        return;
    m_asSource = source;
    applyLooks();
}

void TextEditor::setZoom(int zoom) {
    if (zoom == m_zoom)
        return;
    m_zoom = zoom;
    applyLooks();
}

// ---- Keys ----

bool TextEditor::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride) {
        // Otherwise Delete would throw away a file, and Ctrl+B would hide a panel.
        auto *key = static_cast<QKeyEvent *>(event);
        if (isKeyOfPanel(key) || isOwnKey(key)) {
            event->accept();
            return true;
        }
    } else if (event->type() == QEvent::KeyPress) {
        if (handleKey(static_cast<QKeyEvent *>(event)))
            return true;
    } else if (event->type() == QEvent::FocusIn) {
        lookAgain();
    }
    return QWidget::eventFilter(watched, event);
}

bool TextEditor::isOwnKey(const QKeyEvent *event) const {
    if (!(event->modifiers() & Qt::ControlModifier) ||
        (event->modifiers() & (Qt::AltModifier | Qt::MetaModifier)))
        return false;
    switch (latinKey(event)) {
    case Qt::Key_B:
    case Qt::Key_I:
        return m_isMarkdown;
    case Qt::Key_S:
    case Qt::Key_A:
    case Qt::Key_C:
    case Qt::Key_V:
    case Qt::Key_X:
    case Qt::Key_Y:
    case Qt::Key_Z:
    case Qt::Key_Home:
    case Qt::Key_End:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Backspace:
    case Qt::Key_Delete:
    case Qt::Key_Insert:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Plus:
    case Qt::Key_Equal:
    case Qt::Key_Minus:
    case Qt::Key_0:
        return true;
    default:
        return false;
    }
}

/// True if there is nothing left for the field to do.
bool TextEditor::handleKey(QKeyEvent *event) {
    const int key = latinKey(event);
    if (isOwnKey(event)) {
        switch (key) {
        case Qt::Key_S:
            save();
            return true;
        case Qt::Key_B:
            surround(u"**"_s);
            return true;
        case Qt::Key_I:
            surround(u"*"_s);
            return true;
        case Qt::Key_Plus:
        case Qt::Key_Equal:
            emit zoomWanted(1);
            return true;
        case Qt::Key_Minus:
            emit zoomWanted(-1);
            return true;
        case Qt::Key_0:
            emit zoomWanted(0);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            beginLine();
            return true;
        default:
            return false;
        }
    }
    switch (key) {
    case Qt::Key_Escape:
        emit closeWanted();
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        beginLine();
        return true;
    case Qt::Key_Tab:
        indent(true);
        return true;
    case Qt::Key_Backtab:
        indent(false);
        return true;
    default:
        // A function key means nothing here, and must not mean something for the files.
        return key >= Qt::Key_F2 && key <= Qt::Key_F8 && isKeyOfPanel(event);
    }
}

/// A new line begins below the one before it, and goes on with a list.
void TextEditor::beginLine() {
    QTextCursor cursor = this->cursor();
    const QTextBlock block = document()->findBlock(cursor.selectionStart());
    const QString line = block.text().first(cursor.selectionStart() - block.position());
    static const QRegularExpression space(u"^\\s*"_s);
    static const QRegularExpression item(
        u"^(\\s*)(?:([-*+])|(\\d{1,9})([.)]))(\\s+)(\\[[ xX]\\]\\s+)?"_s);
    QString start = space.match(line).captured();
    cursor.beginEditBlock();
    const QRegularExpressionMatch listed = item.match(line);
    if (m_isMarkdown && listed.hasMatch() && !cursor.hasSelection()) {
        if (listed.capturedLength() == line.size() && cursor.atBlockEnd()) {
            // Nobody has written anything into the last item, so the list is at its end.
            cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            cursor.endEditBlock();
            setCursor(cursor);
            return;
        }
        start = listed.captured(1);
        start += listed.captured(3).isEmpty()
                     ? listed.captured(2)
                     : QString::number(listed.captured(3).toLongLong() + 1) + listed.captured(4);
        start += listed.captured(5);
        if (!listed.captured(6).isEmpty())
            start += u"[ ] "_s;
    }
    cursor.insertText(u"\n"_s + start);
    cursor.endEditBlock();
    setCursor(cursor);
}

/// One step for all lines that are selected, or a step where the cursor is.
void TextEditor::indent(bool more) {
    QTextCursor cursor = this->cursor();
    const QTextBlock first = document()->findBlock(cursor.selectionStart());
    QTextBlock last = document()->findBlock(cursor.selectionEnd());
    // The end of a selection often stands before the next line.
    if (last != first && cursor.selectionEnd() == last.position())
        last = last.previous();
    if (more && first == last) {
        cursor.insertText(m_step);
        setCursor(cursor);
        return;
    }
    const qsizetype spaces = m_step == u"\t"_s ? 4 : m_step.size();
    QTextCursor edit(document());
    edit.beginEditBlock();
    for (QTextBlock block = first; block.isValid(); block = block.next()) {
        const QString text = block.text();
        edit.setPosition(block.position());
        if (more && !text.isEmpty()) {
            edit.insertText(m_step);
        } else if (!more) {
            int count = text.startsWith(u'\t') ? 1 : 0;
            while (count < qMin(spaces, text.size()) && text.at(count) == u' ')
                ++count;
            edit.setPosition(block.position() + count, QTextCursor::KeepAnchor);
            edit.removeSelectedText();
        }
        if (block == last)
            break;
    }
    edit.endEditBlock();
}

/// Puts a sign around the selection or the word at the cursor, or takes it away again.
void TextEditor::surround(const QString &sign) {
    QTextCursor cursor = this->cursor();
    if (!cursor.hasSelection())
        cursor.select(QTextCursor::WordUnderCursor);
    // More than one line cannot be bold together.
    const QTextBlock block = document()->findBlock(cursor.selectionStart());
    if (!block.contains(cursor.selectionEnd() == cursor.selectionStart()
                            ? cursor.selectionStart()
                            : cursor.selectionEnd() - 1))
        return;
    const QString line = block.text();
    const auto from = static_cast<qsizetype>(cursor.selectionStart() - block.position());
    const auto to = static_cast<qsizetype>(cursor.selectionEnd() - block.position());
    const qsizetype size = sign.size();
    const QChar star = sign.at(0);
    const auto starsBefore = [&] {
        qsizetype count = 0;
        while (from - count > 0 && line.at(from - count - 1) == star)
            ++count;
        return count;
    }();
    const auto starsAfter = [&] {
        qsizetype count = 0;
        while (to + count < line.size() && line.at(to + count) == star)
            ++count;
        return count;
    }();
    // *one* is italic, **two** is bold, and ***three*** is both.
    const qsizetype stars = qMin(starsBefore, starsAfter);
    const bool isThere = stars == 3 || stars == size;
    const int start = block.position() + static_cast<int>(from);
    const int end = block.position() + static_cast<int>(to);
    const int length = static_cast<int>(size);
    QTextCursor edit(document());
    edit.beginEditBlock();
    if (isThere) {
        edit.setPosition(end);
        edit.setPosition(end + length, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(start - length);
        edit.setPosition(start, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
    } else {
        edit.setPosition(end);
        edit.insertText(sign);
        edit.setPosition(start);
        edit.insertText(sign);
    }
    edit.endEditBlock();
    const int moved = isThere ? -length : length;
    QTextCursor after(document());
    after.setPosition(start + moved);
    after.setPosition(end + moved, QTextCursor::KeepAnchor);
    setCursor(after);
}
