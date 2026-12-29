#include "file_info.h"

#include "format.h"
#include "theme.h"
#include "thin_scroll_bar.h"

#include <QBoxLayout>
#include <QFuture>
#include <QGridLayout>
#include <QPainter>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;

/// A large icon in place of what is in the file.
class FileInfo::Sign : public QWidget {
public:
    using QWidget::QWidget;

    void setIcon(Icon icon) {
        m_icon = icon;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        const bool folder = m_icon == Icon::Folder || m_icon == Icon::FolderOpen;
        drawIcon(painter, rect(), m_icon, pxf(64),
                 folder ? mixed(colors.accent, colors.pane, 0.12) : colors.second);
    }

private:
    Icon m_icon = Icon::Document;
};

namespace {

/// Long names without spaces have to break somewhere.
QString breakable(QString text) {
    for (const QChar mark : {u'/', u'_', u'-', u'.'})
        text.replace(mark, QString(mark) + QChar(0x200B));
    return text;
}

} // namespace

FileInfo::FileInfo(QWidget *parent)
    : QScrollArea(parent), m_body(new QWidget), m_view(new FileView(m_body)),
      m_sign(new Sign(m_body)), m_name(new Label({}, 15, Weight::Bold)),
      m_kind(new Label({}, 13, Weight::Normal, Ink::Second)), m_all(new QVBoxLayout(m_body)),
      m_rows(new QGridLayout) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);

    for (Label *label : {m_name, m_kind}) {
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setFocusPolicy(Qt::NoFocus);
        // A word that is wider than the panel must not make it wider.
        label->setMinimumWidth(1);
    }
    m_all->setSpacing(px(4));
    m_all->addWidget(m_view);
    m_all->addWidget(m_sign);
    m_all->addSpacing(px(8));
    m_all->addWidget(m_name);
    m_all->addWidget(m_kind);
    m_all->addSpacing(px(6));
    m_all->addLayout(m_rows);
    m_all->addStretch(1);
    m_rows->setHorizontalSpacing(px(10));
    m_rows->setVerticalSpacing(px(6));
    m_rows->setColumnStretch(1, 1);
    m_view->hide();
    m_sign->hide();
    setWidget(m_body);
    // The scroll area has switched it on.
    m_body->setAutoFillBackground(false);

    connect(m_view, &FileView::changed, this, &FileInfo::present);
    connect(&Theme::the(), &Theme::changed, this, &FileInfo::place);
}

void FileInfo::setGround(const QColor &ground) {
    QPalette palette = viewport()->palette();
    palette.setColor(QPalette::Window, ground);
    viewport()->setPalette(palette);
    viewport()->setAutoFillBackground(ground.isValid());
}

void FileInfo::setContentsShown(bool shown) {
    if (shown == m_contentsShown)
        return;
    m_contentsShown = shown;
    if (!m_path.isEmpty())
        showFile(QByteArray(m_path));
}

void FileInfo::showFile(const QByteArray &path) {
    const bool same = path == m_path;
    m_path = path;
    const int request = ++m_request;
    auto promise = std::make_shared<QPromise<FileFacts>>();
    promise->future().then(this, [this, request, same](const FileFacts &facts) {
        if (request != m_request)
            return;
        m_facts = facts;
        count();
        if (m_contentsShown && !facts.isFolder && facts.exists) {
            m_view->showFile(facts.path);
            // The name must not wait for a picture that takes long.
            if (same || !m_view->shown() || m_view->shown()->path != facts.path)
                present();
        } else {
            m_view->showNothing();
        }
    });
    QThreadPool::globalInstance()->start([promise, path] {
        promise->start();
        promise->addResult(readFacts(path));
        promise->finish();
    });
}

void FileInfo::showWords(const QString &title, const QStringList &lines, Icon icon) {
    ++m_request;
    m_path.clear();
    m_facts = {};
    m_digest.reset();
    m_newDigest.reset();
    m_view->hide();
    m_sign->setIcon(icon);
    m_sign->setVisible(icon != Icon::None);
    m_name->setText(title);
    m_kind->setText(lines.join(u'\n'));
    clearFacts();
    place();
}

void FileInfo::present() {
    if (m_path.isEmpty() || m_facts.path != m_path)
        return;
    const QString name = readable(nameOf(m_path));
    m_name->setText(breakable(name.isEmpty() ? u"/"_s : name));
    clearFacts();
    if (!m_facts.exists) {
        m_view->hide();
        m_sign->hide();
        m_kind->setText(tr("It no longer exists"));
        return;
    }

    const Preview *shown = m_view->shown();
    const bool here = m_contentsShown && shown && shown->path == m_path;
    const bool worthwhile = here && shown->kind != Preview::Kind::Problem &&
                            shown->kind != Preview::Kind::Bytes &&
                            shown->kind != Preview::Kind::Folder;
    m_view->setVisible(worthwhile);
    m_sign->setIcon(m_facts.isFolder ? Icon::Folder : iconForName(name));
    m_sign->setVisible(!worthwhile);

    QStringList kind{m_facts.isFolder ? tr("Folder") : kindOf(name)};
    if (!m_facts.isFolder)
        kind << formatSize(m_facts.size);
    if (here)
        kind << m_view->details();
    m_kind->setText(kind.join(u"  ·  "_s));

    if (!m_facts.leadsTo.isEmpty())
        addFact(tr("Link to"), breakable(readableShort(m_facts.leadsTo)));
    addFact(tr("Where"), breakable(readableShort(parentOf(m_path))));
    if (m_digest)
        m_inside = addFact(tr("Inside"), {});
    if (!m_facts.isFolder && m_facts.size >= 1024)
        addFact(tr("Bytes"), formatCount(static_cast<qint64>(m_facts.size)));
    if (m_facts.modified != 0 || !m_facts.isPacked)
        addFact(tr("Modified"), formatDate(m_facts.modified));
    if (m_facts.created != 0)
        addFact(tr("Created"), formatDate(m_facts.created));
    if (!m_facts.isPacked) {
        addFact(tr("Opened"), formatDate(m_facts.read));
        addFact(tr("Owner"), m_facts.owner + u"  ·  "_s + m_facts.group);
        addFact(tr("Access"), permissionLetters(m_facts.mode) + u"  "_s +
                                  QString::number(m_facts.mode, 8).rightJustified(3, u'0'));
        auto *change = new IconButton(Icon::Pencil, tr("Change Permissions…"));
        change->setFixedSize(px(24), px(20));
        connect(change, &IconButton::clicked, this, [this] { emit permissionsWanted(m_path); });
        m_rows->addWidget(change, m_rowCount - 1, 2, Qt::AlignTop);
    }
    sayCount();
    place();
}

/// Counts what is in a folder, but not on a network, where nobody has asked for it.
void FileInfo::count() {
    m_newDigest.reset();
    if (!m_facts.isFolder || !m_facts.exists || m_facts.isPacked) {
        m_digest.reset();
        return;
    }
    if (m_digest && m_digest->folder() == m_path) {
        // While files come and go, the old numbers stay until there are new ones.
        if (!m_digest->isDone())
            return;
        m_newDigest = std::make_unique<FolderDigest>(m_path, FolderDigest::Reach::NotFar);
        connect(m_newDigest.get(), &FolderDigest::progressed, this, [this] {
            if (!m_newDigest || !m_newDigest->isDone())
                return;
            m_digest = std::move(m_newDigest);
            sayCount();
        });
        return;
    }
    m_digest = std::make_unique<FolderDigest>(m_path, FolderDigest::Reach::NotFar);
    connect(m_digest.get(), &FolderDigest::progressed, this, &FileInfo::sayCount);
}

void FileInfo::sayCount() {
    if (!m_digest || !m_inside)
        return;
    const FolderFacts &facts = m_digest->facts();
    QString kind = tr("Folder");
    QString inside = m_digest->isLeftOut() ? tr("not counted, it is on a network") : u"…"_s;
    if (facts.isKnown) {
        const auto files = static_cast<qint64>(facts.total.files);
        const auto folders = static_cast<qint64>(facts.folders);
        kind += u"  ·  "_s + formatSize(facts.total.bytes);
        inside = files == 1 ? tr("1 file") : tr("%1 files").arg(formatCount(files));
        if (folders > 0)
            inside += u", "_s +
                      (folders == 1 ? tr("1 folder") : tr("%1 folders").arg(formatCount(folders)));
        if (facts.isRunning)
            inside += u"…"_s;
    }
    m_kind->setText(kind);
    m_inside->setText(inside);
    m_values.insert(tr("Inside"), inside);
}

void FileInfo::clearFacts() {
    while (QLayoutItem *item = m_rows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_rowCount = 0;
    m_values.clear();
    m_inside = nullptr;
}

Label *FileInfo::addFact(const QString &name, const QString &value) {
    auto *left = new Label(name, 13, Weight::Normal, Ink::Second);
    auto *right = new Label(value, 13);
    left->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    right->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    right->setWordWrap(true);
    right->setTextInteractionFlags(Qt::TextSelectableByMouse);
    right->setFocusPolicy(Qt::NoFocus);
    right->setMinimumWidth(1);
    m_rows->addWidget(left, m_rowCount, 0);
    m_rows->addWidget(right, m_rowCount, 1);
    ++m_rowCount;
    m_values.insert(name, QString(value).remove(QChar(0x200B)));
    return right;
}

QString FileInfo::factNamed(const QString &name) const {
    return m_values.value(name);
}

/// The contents get the shape that suits them, and leave room for the facts.
void FileInfo::place() {
    const int side = px(14);
    m_all->setContentsMargins(side, px(12), side, px(12));
    m_sign->setFixedHeight(px(104));
    const int wide = qMax(1, viewport()->width() - 2 * side);
    const int most = qMax(px(120), viewport()->height() * 45 / 100);
    const Preview *shown = m_view->shown();
    int tall = most;
    if (shown)
        tall = qBound(px(48), m_view->wantedSize({wide, most}).height(), most);
    m_view->setFixedHeight(tall);
}

void FileInfo::resizeEvent(QResizeEvent *event) {
    QScrollArea::resizeEvent(event);
    place();
}
