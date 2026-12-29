#pragma once

#include "dialog.h"
#include "operations.h"
#include "store.h"

#include <QPointer>
#include <QTimer>

class SpaceBar;

/// The plan of a copy, a move or an extraction: where to and under which name, both can be changed
/// here, how much it is, how much room is left, and what will not work. The key that opened it also
/// starts it.
class CopyDialog : public Dialog {
    Q_OBJECT

public:
    /// `freeName`: the copy stays in the same folder, so it needs another name.
    CopyDialog(QWidget *window, Operations &operations, Operations::Transfer kind,
               QList<QByteArray> sources, const QByteArray &destination, bool freeName,
               Settings &settings);
    ~CopyDialog() override;

    void openHere();

signals:
    void started(quint64 job);
    void settingsChanged();

private:
    void replan();
    void look();
    void go();
    void updateTexts(const Operations::Plan &plan);
    void addOptions();
    /// What the switches say now.
    Operations::Manner manner() const;
    QString title() const;

    Operations &m_operations;
    QPointer<Operations> m_alive;
    Settings &m_settings;
    Operations::Transfer m_kind;
    QList<QByteArray> m_sources;
    QByteArray m_from; ///< What a typed relative path starts from.
    Operations::PlanId m_plan = 0;
    QString m_without; ///< What the plan leaves out.
    /// Whether the path and the name in the fields can be used.
    bool m_possible = false;
    bool m_startWhenReady = false;
    bool m_withoutLocked = false;
    QTimer m_later;

    TextField *m_to;
    TextField *m_name = nullptr;
    Label *m_amount;
    Label *m_problem;
    Label *m_taken;
    Button *m_decide;
    Button *m_newer;
    Button *m_options;
    bool m_optionsShown = false;
    bool m_newerReplaced = false; ///< The rest needs a look at each one.
    Switch *m_check;
    Switch *m_leaveOut;
    TextField *m_leftOut;
    SpaceBar *m_space;
    Button *m_go;
};

/// Gives the usual answers: identical files are skipped, folders are merged, and a copy beside
/// itself gets a free name.
void giveUsualAnswers(Operations &operations, Operations::PlanId plan, Operations::Transfer kind);

/// Starts without a window if nothing has to be decided, and opens what is needed otherwise.
class QuietStart : public QObject {
    Q_OBJECT

public:
    QuietStart(QWidget *window, Operations &operations, Operations::Transfer kind,
               QList<QByteArray> sources, const QByteArray &destination, const Settings &settings);

signals:
    void started(quint64 job);

private:
    void look();
    void askForKey(const QByteArray &archive);
    void go();

    QWidget *m_window;
    Operations &m_operations;
    Operations::Transfer m_kind;
    QList<QByteArray> m_sources;
    QByteArray m_destination;
    Operations::PlanId m_plan = 0;
    bool m_withoutLocked = false;
    /// Whether the window that asked for a password was not just closed.
    bool m_goesOn = false;
};

QString problemText(const Operations::Plan &plan);
