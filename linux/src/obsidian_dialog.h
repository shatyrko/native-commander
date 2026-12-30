#pragma once

#include "dialog.h"
#include "store.h"

/// Where in Obsidian the files go: which vault, and which folder in it.
class ObsidianDialog : public Dialog {
    Q_OBJECT

public:
    /// `notes` of the files become notes, the others are copied as they are.
    ObsidianDialog(QWidget *window, Settings &settings, const QList<QByteArray> &vaults, int notes,
                   int others);

signals:
    void chosen(const QByteArray &folder, bool isOpened);

private:
    void updateVault();
    void go();

    Settings &m_settings;
    QList<QByteArray> m_vaults;
    QByteArray m_vault;
    Button *m_which;
    TextField *m_folder;
    Switch *m_opened;
};
