#pragma once

#include "dialog.h"
#include "servers.h"

class PasswordField;

/// Asks for the address of a server.
class ConnectDialog : public Dialog {
    Q_OBJECT

public:
    /// `problem` is why the last try with this address did not work.
    explicit ConnectDialog(QWidget *window, const Server &server = {}, const QString &problem = {});

signals:
    void wanted(const Server &server, bool keep);

private:
    void updateHint();
    void go();

    Choice *m_kind;
    TextField *m_address;
    TextField *m_name;
    Switch *m_keep;
    Label *m_hint;
};

/// What the server wants to know before it lets the person in.
class ServerPasswordDialog : public Dialog {
    Q_OBJECT

public:
    ServerPasswordDialog(QWidget *window, const QString &server, const PasswordQuestion &question);

signals:
    void answered(const PasswordAnswer &answer);

private:
    TextField *m_user;
    TextField *m_domain;
    PasswordField *m_password;
    Switch *m_keep;
};

/// A question with the answers of the system, for example whether to trust an unknown server. No
/// key chooses one of them by accident.
class ServerChoiceDialog : public Dialog {
    Q_OBJECT

public:
    ServerChoiceDialog(QWidget *window, const QString &server, const QString &text,
                       const QStringList &choices);

signals:
    void chosen(int choice);
};
