#pragma once

#include "dialog.h"
#include "operations.h"
#include "store.h"

#include <QTimer>

/// Asks for the password of an archive and tries it. `path` leads to the archive or into it.
/// `unlocked` runs when it was right. With `skip`, there is a button to go on without the password.
Dialog *askForPassword(QWidget *window, const QByteArray &path, std::function<void()> unlocked,
                       std::function<void()> skip = {});

/// Tries a password and says what is wrong with it, or nothing if it fits. `context` may go away
/// meanwhile.
using PasswordTry = std::function<void(QObject *context, const QString &password,
                                       std::function<void(const QString &problem)> done)>;
/// The same question for any other file. `skip` runs if the person goes on without this file.
Dialog *askForPassword(QWidget *window, const QByteArray &file, PasswordTry attempt,
                       std::function<void()> unlocked, const QString &skipText = {},
                       std::function<void()> skip = {});

/// A field for a password with an eye that shows it.
class PasswordField : public QWidget {
    Q_OBJECT

public:
    explicit PasswordField(QWidget *parent = nullptr);
    TextField *field() const { return m_field; }

private:
    TextField *m_field;
    IconButton *m_eye;
};

/// Everything about a new archive: its name, where it goes, its kind, how much it is made smaller
/// and its password.
class PackDialog : public Dialog {
    Q_OBJECT

public:
    /// `here` is the folder of the files, `there` that of the other pane; empty if there is none.
    PackDialog(QWidget *window, Operations &operations, Settings &settings,
               QList<QByteArray> sources, const QByteArray &here, const QByteArray &there);

    void openHere();

signals:
    /// The job has begun, and these choices are worth keeping.
    void started(quint64 job, const QByteArray &folder);

private:
    void updateAll();
    void look();
    void go();
    Operations::PackFormat format() const;
    QByteArray fileName() const;

    Operations &m_operations;
    Settings &m_settings;
    QList<QByteArray> m_sources;
    QByteArray m_here;
    QByteArray m_there;
    QTimer m_later;

    TextField *m_name;
    Label *m_ending;
    TextField *m_to;
    Choice *m_where = nullptr;
    Choice *m_format;
    Label *m_about;
    QWidget *m_levels;
    Choice *m_level;
    QWidget *m_secret;
    PasswordField *m_password;
    Switch *m_replace;
    Label *m_problem;
    Button *m_go;
};
