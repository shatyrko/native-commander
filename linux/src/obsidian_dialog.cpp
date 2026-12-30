#include "obsidian_dialog.h"

#include "format.h"
#include "menu.h"

#include <QDir>

using namespace Qt::StringLiterals;

ObsidianDialog::ObsidianDialog(QWidget *window, Settings &settings, const QList<QByteArray> &vaults,
                               int notes, int others)
    : Dialog(window, tr("Send to Obsidian"), 480), m_settings(settings), m_vaults(vaults),
      m_vault(vaults.constFirst()), m_which(new Button({})),
      m_folder(new TextField(settings.vaultFolder)),
      m_opened(new Switch(tr("Show it in Obsidian"), settings.openInObsidian)) {
    if (const QByteArray before = settings.vault.toUtf8(); vaults.contains(before))
        m_vault = before;
    const auto row = [this](const QString &text, QWidget *field, bool isWide) {
        auto *line = new QHBoxLayout;
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(56));
        line->addWidget(label);
        line->addWidget(field, isWide ? 1 : 0);
        if (!isWide)
            line->addStretch(1);
        body()->addLayout(line);
    };
    row(tr("Vault"), m_which, false);
    row(tr("Folder"), m_folder, true);
    m_folder->setPlaceholderText(tr("The top of the vault"));
    QStringList what;
    if (notes > 0)
        what << (notes == 1 ? tr("1 file becomes a note.")
                            : tr("%1 files become notes.").arg(formatCount(notes)));
    if (others > 0)
        what << (others == 1 ? tr("1 item is copied as it is.")
                             : tr("%1 items are copied as they are.").arg(formatCount(others)));
    body()->addWidget(new Label(what.join(u' '), 13, Weight::Normal, Ink::Second));
    m_opened->setVisible(notes > 0);
    body()->addWidget(m_opened);
    connect(m_which, &Button::clicked, this, [this] {
        auto *menu = new Menu(this);
        for (const QByteArray &vault : std::as_const(m_vaults)) {
            QAction *action = menu->addEntry(
                readable(nameOf(vault)), Icon::None,
                [this, vault] {
                    m_vault = vault;
                    updateVault();
                },
                readable(parentOf(vault)));
            action->setCheckable(true);
            action->setChecked(vault == m_vault);
        }
        menu->openBelow(m_which);
    });
    updateVault();
    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    Button *send = addButton(tr("Send"), Button::Kind::Main, [this] { go(); });
    open(send);
}

void ObsidianDialog::updateVault() {
    m_which->setText(readable(nameOf(m_vault)));
    m_which->setToolTip(readable(m_vault));
}

void ObsidianDialog::go() {
    // Whatever is typed, it stays inside of the vault.
    QStringList parts;
    for (const QString &part : m_folder->text().split(u'/', Qt::SkipEmptyParts))
        if (const QString own = part.trimmed(); !own.isEmpty() && own != "."_L1 && own != ".."_L1)
            parts << own;
    const QString inside = parts.join(u'/');
    const QByteArray folder = inside.isEmpty() ? m_vault : joined(m_vault, inside.toUtf8());
    if (!QDir().mkpath(readable(folder))) {
        showProblem(window(), tr("Could not make the folder"), readable(folder));
        return;
    }
    m_settings.vault = readable(m_vault);
    m_settings.vaultFolder = inside;
    m_settings.openInObsidian = m_opened->isOn();
    done();
    emit chosen(folder, m_opened->isOn());
}
