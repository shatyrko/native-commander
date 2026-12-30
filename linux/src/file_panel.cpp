#include "file_panel.h"

#include "dialog.h"
#include "format.h"
#include "theme.h"

#include <QBoxLayout>

using namespace Qt::StringLiterals;

FilePanel::FilePanel(QWidget *parent)
    : QWidget(parent), m_view(new FileView(this)), m_title(new Label({}, 14, Weight::Bold)),
      m_count(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_views(new Choice({tr("Page"), tr("Source")}, 0)),
      m_smaller(new IconButton(Icon::Minus, tr("Zoom Out  -"))),
      m_larger(new IconButton(Icon::Plus, tr("Zoom In  +"))),
      m_edit(new IconButton(Icon::Pencil, tr("Edit  E"))),
      m_save(new Button(tr("Save"), Button::Kind::Main)), m_open(new Button(tr("Open"))),
      m_close(new IconButton(Icon::X, tr("Close  Esc"))),
      m_facts(new Label({}, 12, Weight::Normal, Ink::Second)),
      m_hint(new Label({}, 12, Weight::Normal, Ink::Quiet)), m_top(new QHBoxLayout) {
    m_close->setDanger(true);
    m_close->setRound(true);
    m_views->setFocusPolicy(Qt::NoFocus);
    m_open->setFocusPolicy(Qt::NoFocus);
    m_save->setFocusPolicy(Qt::NoFocus);
    // Nothing here may make the panel wider than its place; the name is cut instead.
    m_title->setMinimumWidth(1);
    m_facts->setMinimumWidth(1);

    m_top->setSpacing(px(4));
    m_top->addWidget(m_title, 1);
    m_top->addWidget(m_count);
    m_top->addSpacing(px(8));
    m_top->addWidget(m_views);
    m_top->addWidget(m_smaller);
    m_top->addWidget(m_larger);
    m_top->addWidget(m_edit);
    m_top->addSpacing(px(4));
    m_top->addWidget(m_save);
    m_top->addWidget(m_open);
    m_top->addWidget(m_close);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_facts, 1);
    bottom->addWidget(m_hint);
    auto *all = new QVBoxLayout(this);
    all->setContentsMargins(px(16), px(8), px(10), px(8));
    all->setSpacing(px(8));
    all->addLayout(m_top);
    all->addWidget(m_view, 1);
    all->addLayout(bottom);

    connect(m_open, &Button::clicked, this,
            [this] { isLocked() ? emit unlockWanted() : emit openWanted(); });
    connect(m_close, &IconButton::clicked, this, &FilePanel::closeWanted);
    connect(m_smaller, &IconButton::clicked, this, [this] { m_view->zoom(-1); });
    connect(m_larger, &IconButton::clicked, this, [this] { m_view->zoom(1); });
    connect(m_edit, &IconButton::clicked, this,
            [this] { isEditing() ? leaveEditor() : m_view->edit(); });
    connect(m_save, &Button::clicked, this, [this] { m_view->editor()->save(); });
    connect(m_views, &Choice::chosen, this,
            [this](int index) { m_view->setSourceShown(index == 1); });
    connect(m_view, &FileView::changed, this, &FilePanel::updateAll);
    connect(m_view, &FileView::factsChanged, this, &FilePanel::updateFacts);
    connect(m_view, &FileView::editingChanged, this, [this] {
        if (isEditing())
            connect(
                m_view->editor(), &TextEditor::closeWanted, this, [this] { leaveEditor(); },
                Qt::SingleShotConnection);
        updateAll();
    });
    updateAll();
}

void FilePanel::setPath(const QByteArray &path, const QString &count) {
    m_path = path;
    m_count->setText(count);
    updateTitle();
}

void FilePanel::addButton(QWidget *button) {
    m_top->insertWidget(m_top->count() - 1, button);
}

void FilePanel::setHint(const QString &hint) {
    m_hint->setText(hint);
}

void FilePanel::switchView() {
    if (m_view->hasSource()) {
        m_view->setSourceShown(!m_view->isSourceShown());
        m_views->setCurrent(m_view->isSourceShown() ? 1 : 0);
    }
}

QSize FilePanel::around() const {
    return {px(26), px(88)};
}

int FilePanel::titleHeight() const {
    return px(52);
}

bool FilePanel::isLocked() const {
    return m_view->shown() && m_view->shown()->isLocked;
}

void FilePanel::updateAll() {
    m_open->setText(isLocked() ? tr("Enter Password…") : tr("Open"));
    // The words differ, but not their number.
    m_views->setTitles({m_view->isTidied() ? tr("Tidy") : tr("Page"), tr("Source")});
    m_views->setVisible(m_view->hasSource());
    m_smaller->setVisible(m_view->canZoom());
    m_larger->setVisible(m_view->canZoom());
    m_edit->setVisible(m_view->canEdit() || isEditing());
    m_edit->setOn(isEditing());
    m_save->setVisible(isEditing());
    m_open->setVisible(!m_path.isEmpty() && !isEditing());
    makeRoomForTitle();
    updateTitle();
    updateFacts();
}

/// In a narrow panel the name matters more than buttons that have keys, too.
void FilePanel::makeRoomForTitle() {
    const auto free = [this] {
        int width = this->width() - px(26);
        for (int i = 0; i < m_top->count(); ++i)
            if (const QWidget *widget = m_top->itemAt(i)->widget();
                widget && widget != m_title && widget->isVisibleTo(this))
                width -= qMax(widget->sizeHint().width(), widget->minimumWidth()) + px(4);
        return width - px(12);
    };
    for (const QList<QWidget *> &less : {QList<QWidget *>{m_smaller, m_larger}, {m_open}}) {
        if (free() >= px(96))
            return;
        for (QWidget *widget : less)
            widget->hide();
    }
}

void FilePanel::updateTitle() {
    layout()->activate();
    m_title->setText(QFontMetrics(m_title->font())
                         .elidedText(readable(nameOf(m_path)), Qt::ElideMiddle, m_title->width()));
}

void FilePanel::updateFacts() {
    QStringList facts = m_view->facts();
    if (isEditing()) {
        const TextEditor *editor = m_view->editor();
        // Size and date would be those of before.
        facts = m_view->details();
        facts.prepend(editor->isSaving()    ? tr("Saving…")
                      : editor->isChanged() ? tr("Not saved")
                                            : tr("Saved"));
        m_save->setEnabled(editor->isChanged());
    }
    m_facts->setText(QFontMetrics(m_facts->font())
                         .elidedText(facts.join(u"   ·   "_s), Qt::ElideRight, m_facts->width()));
}

void FilePanel::leaveEditor(const std::function<void()> &then) {
    if (!isEditing()) {
        then();
        return;
    }
    TextEditor *editor = m_view->editor();
    const auto leave = [this, then] {
        m_view->endEditing();
        then();
    };
    if (!editor->isUnsaved()) {
        leave();
        return;
    }
    const auto saveAndLeave = [editor, leave] {
        editor->save([leave](bool saved) {
            if (saved)
                leave();
        });
    };
    // It is on its way to the disk already.
    if (!editor->isChanged()) {
        saveAndLeave();
        return;
    }
    auto *dialog = new Dialog(window(), tr("Save the changes?"), 460);
    auto *label =
        new Label(tr("“%1” has changes that are not saved. If you discard them, they are lost.")
                      .arg(readable(nameOf(editor->path()))),
                  14, Weight::Normal, Ink::Second);
    label->setWordWrap(true);
    dialog->body()->addWidget(label);
    dialog->addButton(tr("Cancel"), Button::Kind::Usual, [dialog] { dialog->done(); });
    dialog->addButton(tr("Discard"), Button::Kind::Usual, [dialog, leave] {
        dialog->done();
        leave();
    });
    Button *save = dialog->addButton(tr("Save"), Button::Kind::Main, [dialog, saveAndLeave] {
        dialog->done();
        saveAndLeave();
    });
    dialog->open(save);
}

void FilePanel::resizeEvent(QResizeEvent *) {
    updateAll();
}
