#pragma once

#include "commands.h"
#include "servers.h"
#include "theme.h"

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTimer>

struct Favorite {
    QByteArray path;
    QString name; ///< Empty for the name of the folder itself.
};

/// How many panes there are, how they stand, and which folder each of them shows.
struct Workspace {
    QString name;
    QJsonObject view;
};

/// A part of the Drop Zone.
struct ShelfSection {
    QString name;
    bool folded = false;
    QList<QByteArray> paths;
};

/// What the person has chosen. Everything here can be changed in the window of the settings.
struct Settings {
    Theme::Mode mode = Theme::Mode::Auto;
    QString theme;
    QColor accent;
    Theme::PaneStyle paneStyle = Theme::PaneStyle::Outline;
    int zoom = 100;

    QString dateFormat;
    bool hiddenShown = false;
    bool striped = true;
    bool pictures = true;
    bool tabStripAlways = false;
    bool restoreTabs = true;

    bool placesShown = true;
    bool inspectorShown = false;
    bool recentShown = true;
    QList<Favorite> favorites;
    QList<Server> servers;
    QList<Workspace> workspaces;
    QList<ShelfSection> shelf;
    QStringList toolbar; ///< What is in it; nothing at all for the usual one.
    bool shelfShown = false;
    /// A way into the Drop Zone at the edge of the panes, while files are dragged.
    bool shelfAtEdge = true;

    bool askBeforeCopy = true;
    bool askBeforeTrash = true;
    bool showDone = true;
    int checkCopies = 1; ///< A number of Operations::Check.
    /// What was left out of a copy the last time. Only a proposal: every copy begins with
    /// everything.
    QString leaveOut = QStringLiteral("node_modules; .git; *.tmp");
    /// Enter shows what is in an archive. Otherwise the archive opens in its program.
    bool archivesOpened = true;
    bool playsAtOnce = true; ///< Films and music in Quick View.
    bool sizesCounted = false; ///< Of folders, without asking.
    bool readmeShown = true;   ///< Below the files of a small folder.
    /// The last choices for a new archive: numbers of PackFormat and PackLevel.
    int packFormat = 0;
    int packLevel = 1;
    bool packToOther = false;
    QString terminalShell; ///< Empty for the one of the person.
    QString terminalFont;  ///< A family; empty for the one of the system.
    int terminalFontSize = 13;
    int terminalHistory = 10'000; ///< Lines.
    QString editor;               ///< A command; empty for the program of the system.
    /// In which languages letters were recognized the last time, such as "eng+ukr".
    QString recognizedLanguages;
    /// Of converted pictures, in the order of the choices in the window.
    int pictureFormat = 0;
    int pictureQuality = 1;
    int pictureSize = 0;
    bool pictureLeavesOut = false;
    bool picturesToOther = false;
    bool pdfToOther = false;
    int pdfFineness = 1;
    /// The programs in Share, by their ids.
    QStringList shareOrder;
    QString vault;       ///< Of Obsidian, the one used last.
    QString vaultFolder; ///< In that vault; empty for its top.
    bool openInObsidian = true;

    KeySet keySet = KeySet::Commander;
    QMap<QString, QStringList> keys;
};

/// Keeps the settings and what was open in one folder, ~/.native-commander. The variable
/// NATIVE_COMMANDER_HOME names another one, which the tests need.
class Store : public QObject {
    Q_OBJECT

public:
    explicit Store(QObject *parent = nullptr);
    ~Store() override;

    static QString folder();
    /// The program has never been used here before.
    bool isNew() const { return m_isNew; }

    Settings settings;
    /// Panes, sizes and recent folders. It may be lost without harm.
    QJsonObject state;

    /// Writes both a moment later, so that ten changes in a row are written once.
    void save();
    void saveNow();

    /// Copies the looks into the theme.
    void applyLooks() const;

private:
    void load();

    QTimer m_later;
    bool m_unsaved = false;
    bool m_isNew = false;
};
