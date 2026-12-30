#include "package_view.h"

#include "controls.h"
#include "format.h"
#include "share_row.h"
#include "thin_scroll_bar.h"

#include <QBoxLayout>
#include <QGridLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace {

constexpr int rowHeight = 28;
/// The others are only counted.
constexpr qsizetype mostParts = 60;
constexpr qsizetype mostNeeds = 14;

QString counted(quint64 number, const QString &one, const QString &many) {
    return number == 1 ? one : many.arg(formatCount(static_cast<qint64>(number)));
}

void freely(Label *label) {
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setTextFormat(Qt::PlainText);
    label->setFocusPolicy(Qt::NoFocus);
    // A word that is wider than the view must not make it wider.
    label->setMinimumWidth(1);
}

} // namespace

/// What lies in it, one below the other.
class PackageView::Rows : public QWidget {
public:
    struct Row {
        ShareRow looks;
        QByteArray name; ///< Empty if a click does nothing.
    };

    explicit Rows(PackageView *view) : m_view(view) { setMouseTracking(true); }

    void setRows(const QList<Row> &rows) {
        m_rows = rows;
        m_hovered = -1;
        setFixedHeight(static_cast<int>(rows.size()) * px(rowHeight));
        update();
    }
    const QList<Row> &rows() const { return m_rows; }

protected:
    void paintEvent(QPaintEvent *event) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const int height = px(rowHeight);
        const int last = qMin(event->rect().bottom() / height, static_cast<int>(m_rows.size()) - 1);
        for (int i = event->rect().top() / height; i <= last; ++i) {
            const QRect where(0, i * height, width(), height);
            if (i == m_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::the().colors().tint(0.06));
                painter.drawRoundedRect(where, px(7), px(7));
            }
            drawShareRow(painter, where, m_rows.at(i).looks);
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override { hover(at(event)); }
    void leaveEvent(QEvent *) override { hover(-1); }
    void mousePressEvent(QMouseEvent *event) override {
        m_pressed = event->button() == Qt::LeftButton ? at(event) : -1;
        // Quick View is moved by its title only, so nobody else needs this.
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (const int row = at(event); row >= 0 && row == std::exchange(m_pressed, -1))
            emit m_view->wanted(joined(m_view->m_path, m_rows.at(row).name));
    }

private:
    /// The row that can be clicked there, or -1.
    int at(const QMouseEvent *event) const {
        const int row = static_cast<int>(event->position().y()) / px(rowHeight);
        const bool fits = rect().contains(event->position().toPoint()) && row < m_rows.size();
        return fits && !m_rows.at(row).name.isEmpty() ? row : -1;
    }
    void hover(int row) {
        if (row == m_hovered)
            return;
        m_hovered = row;
        setCursor(row < 0 ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }

    PackageView *m_view;
    QList<Row> m_rows;
    int m_hovered = -1;
    int m_pressed = -1;
};

PackageView::PackageView(QWidget *parent)
    : QScrollArea(parent), m_body(new QWidget), m_title(new Label({}, 20, Weight::Bold)),
      m_more(new Label({}, 14, Weight::Normal, Ink::Second)), m_summary(new Label({}, 14)),
      m_note(new Label({}, 13, Weight::Normal, Ink::Warning)), m_facts(new QGridLayout),
      m_description(new Label({}, 13, Weight::Normal, Ink::Second)),
      m_caption(new Label({}, 12, Weight::Bold, Ink::Second)), m_rows(new Rows(this)) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    new ThinScrollBar(this);
    for (Label *label : {m_title, m_more, m_summary, m_note, m_description, m_caption})
        freely(label);

    auto *all = new QVBoxLayout(m_body);
    all->setContentsMargins(0, 0, px(12), px(4));
    all->setSpacing(px(4));
    all->addWidget(m_title);
    all->addWidget(m_more);
    all->addWidget(m_note);
    all->addWidget(m_summary);
    all->addSpacing(px(6));
    all->addLayout(m_facts);
    all->addSpacing(px(2));
    all->addWidget(m_description);
    all->addSpacing(px(8));
    all->addWidget(m_caption);
    all->addWidget(m_rows);
    all->addStretch(1);
    m_facts->setHorizontalSpacing(px(14));
    m_facts->setVerticalSpacing(px(5));
    m_facts->setColumnStretch(1, 1);
    setWidget(m_body);
    // The scroll area has switched it on.
    m_body->setAutoFillBackground(false);
}

void PackageView::addFact(const QString &name, const QString &value) {
    if (value.isEmpty())
        return;
    auto *left = new Label(name, 13, Weight::Normal, Ink::Second);
    auto *right = new Label(value, 13);
    freely(right);
    for (Label *label : {left, right})
        label->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    const int row = static_cast<int>(m_values.size());
    m_facts->addWidget(left, row, 0);
    m_facts->addWidget(right, row, 1);
    m_values.insert(name, value);
}

void PackageView::setPackage(const QByteArray &path, std::shared_ptr<const Package> package) {
    m_path = path;
    m_package = std::move(package);
    const Package &now = *m_package;
    while (QLayoutItem *item = m_facts->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_values.clear();

    QString much = now.folders == 0
                       ? counted(now.files, tr("1 file"), tr("%1 files"))
                       : tr("%1 in %2")
                             .arg(counted(now.files, tr("1 file"), tr("%1 files")),
                                  counted(now.folders, tr("1 folder"), tr("%1 folders")));
    if (now.isCut)
        much = tr("more than %1").arg(much);
    const QString size =
        now.isCut ? tr("more than %1").arg(formatSize(now.size)) : formatSize(now.size);
    if (now.name.isEmpty()) {
        m_title->setText(size);
        m_more->setText(now.files == 0 && !now.isCut ? tr("Nothing is in it") : much);
    } else {
        m_title->setText(now.version.isEmpty() ? now.name : u"%1  %2"_s.arg(now.name, now.version));
        m_more->setText(now.kind());
    }
    m_note->setText(now.isLocked ? tr("Files in it are protected by a password") : QString());
    m_note->setVisible(now.isLocked);
    m_summary->setText(now.summary);
    m_summary->setVisible(!now.summary.isEmpty());
    addFact(tr("Made by"), now.maker);
    addFact(tr("License"), now.license);
    addFact(tr("Web page"), now.homepage);
    addFact(tr("Made for"), now.architecture);
    if (!now.name.isEmpty())
        addFact(tr("Contents"), u"%1, %2"_s.arg(size, much));
    if (now.installed > 0)
        addFact(tr("On the disk"), formatSize(now.installed));
    if (!now.needs.isEmpty()) {
        QString needs = now.needs.first(qMin(mostNeeds, now.needs.size())).join(u", "_s);
        if (const qsizetype more = now.needs.size() - mostNeeds; more > 0)
            needs = tr("%1 and %2 more").arg(needs, formatCount(more));
        addFact(now.sort == NC_SORT_ANDROID ? tr("May use") : tr("Needs"), needs);
    }
    const bool says = !now.description.isEmpty() && now.description != now.summary;
    m_description->setText(says ? now.description : QString());
    m_description->setVisible(says);

    QList<Rows::Row> rows;
    // Nobody wants to know that a package for a system has everything in "usr".
    const bool listsFiles =
        now.sort == NC_SORT_DEBIAN || now.sort == NC_SORT_RPM || now.sort == NC_SORT_ARCH;
    if (listsFiles) {
        for (const QByteArray &file : now.paths)
            rows.append(Rows::Row{{iconForName(readable(nameOf(file))), readable(file), {}}, {}});
    } else {
        const bool leads = Archives::isName(nameOf(path));
        for (const Package::Part &part : now.parts.first(qMin(mostParts, now.parts.size())))
            rows.append(
                {{part.isFolder ? Icon::Folder : iconForName(readable(part.name)),
                  readable(part.name), formatSize(part.size),
                  now.size == 0 ? -1
                                : static_cast<double>(part.size) / static_cast<double>(now.size)},
                 leads ? part.name : QByteArray()});
    }
    const auto listed = static_cast<quint64>(rows.size());
    const quint64 there = listsFiles ? now.files : static_cast<quint64>(now.parts.size());
    if (there > listed) {
        const auto rest = static_cast<qint64>(there - listed);
        const QString words = rest == 1 ? tr("1 other") : tr("%1 others").arg(formatCount(rest));
        rows.append(Rows::Row{{Icon::None, words, {}, -1, true}, {}});
    }
    m_caption->setText(listsFiles ? tr("Files") : tr("Inside"));
    // An archive has said nothing yet that its contents should stand apart from.
    m_caption->setVisible(!rows.isEmpty() && !now.name.isEmpty());
    m_rows->setRows(rows);
    verticalScrollBar()->setValue(0);
}

int PackageView::heightFor(int width) const {
    m_body->layout()->activate();
    return m_body->layout()->totalHeightForWidth(width);
}

QString PackageView::title() const {
    return m_title->text() + u" | "_s + m_more->text();
}

QStringList PackageView::rows() const {
    QStringList rows;
    for (const Rows::Row &row : m_rows->rows())
        rows << row.looks.text +
                    (row.looks.value.isEmpty() ? QString() : u" | "_s + row.looks.value);
    return rows;
}
