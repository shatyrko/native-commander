#include "server_dialogs.h"

#include "archive_dialogs.h"

#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace {

ServerKind kindOf(const QString &address) {
    if (address.startsWith("smb"_L1))
        return ServerKind::Windows;
    if (address.startsWith("dav"_L1))
        return ServerKind::WebDav;
    return address.startsWith("ftp"_L1) ? ServerKind::Ftp : ServerKind::Sftp;
}

Label *quiet(const QString &text) {
    auto *label = new Label(text, 13, Weight::Medium, Ink::Second);
    label->setWordWrap(true);
    return label;
}

} // namespace

// ---- The address ----

ConnectDialog::ConnectDialog(QWidget *window, const Server &server, const QString &problem)
    : Dialog(window, tr("Connect to Server"), 520),
      m_kind(new Choice({tr("SFTP"), tr("Windows Share"), tr("WebDAV"), tr("FTP")},
                        static_cast<int>(kindOf(server.address)))),
      m_address(new TextField(server.address)), m_name(new TextField(server.name)),
      m_keep(new Switch(tr("Keep it in Places"), true)),
      m_hint(new Label({}, 12, Weight::Normal, Ink::Second)) {
    m_hint->setWordWrap(true);
    auto *kinds = new QHBoxLayout;
    kinds->addWidget(m_kind);
    kinds->addStretch(1);
    body()->addLayout(kinds);
    body()->addWidget(m_address);
    body()->addWidget(m_hint);
    m_name->setPlaceholderText(tr("Name in Places, if you want another one"));
    body()->addWidget(m_name);
    body()->addWidget(m_keep);
    connect(m_keep, &Switch::toggled, m_name, &QWidget::setEnabled);
    connect(m_kind, &Choice::chosen, this, [this] { updateHint(); });
    connect(m_address, &QLineEdit::textEdited, this, [this](const QString &text) {
        // Who types the beginning of an address has chosen the kind.
        if (const ServerAddress address =
                understoodAddress(text, static_cast<ServerKind>(m_kind->current()));
            text.contains("://"_L1) && !address.address.isEmpty())
            m_kind->setCurrent(static_cast<int>(kindOf(address.address)));
        updateHint();
    });
    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    addButton(tr("Connect"), Button::Kind::Main, [this] { go(); });
    updateHint();
    if (!problem.isEmpty()) {
        m_hint->setText(problem);
        m_hint->setInk(Ink::Danger);
    }
    open(m_address);
    m_address->selectAll();
}

void ConnectDialog::updateHint() {
    m_hint->setInk(Ink::Second);
    switch (static_cast<ServerKind>(m_kind->current())) {
    case ServerKind::Sftp:
        m_address->setPlaceholderText(u"me@attic"_s);
        m_hint->setText(
            tr("A computer with SSH. For example “me@attic” or “attic:/films”. Keys and "
               "names from the settings of SSH are used."));
        break;
    case ServerKind::Windows:
        m_address->setPlaceholderText(u"attic/films"_s);
        m_hint->setText(
            tr("A shared folder of Windows, a NAS or a Mac: the name of the computer and "
               "the name of the folder."));
        break;
    case ServerKind::WebDav:
        m_address->setPlaceholderText(u"cloud.example/remote.php/dav/files/me"_s);
        m_hint->setText(tr("For example a Nextcloud. The connection is encrypted; an address with "
                           "“http://” is not."));
        break;
    case ServerKind::Ftp:
        m_address->setPlaceholderText(u"ftp.example"_s);
        m_hint->setText(tr("FTP sends everything readable for others, also the password. With "
                           "“ftps://” it is encrypted."));
        break;
    }
}

void ConnectDialog::go() {
    const ServerAddress address =
        understoodAddress(m_address->text(), static_cast<ServerKind>(m_kind->current()));
    if (address.address.isEmpty()) {
        m_hint->setText(address.problem);
        m_hint->setInk(Ink::Danger);
        m_address->setFocus();
        return;
    }
    const Server server{address.address, m_name->text().trimmed()};
    const bool keep = m_keep->isOn();
    done();
    emit wanted(server, keep);
}

// ---- The questions of the server ----

ServerPasswordDialog::ServerPasswordDialog(QWidget *window, const QString &server,
                                           const PasswordQuestion &question)
    : Dialog(window, tr("“%1” Wants to Know Who You Are").arg(server), 460),
      m_user(new TextField(question.user)), m_domain(new TextField(question.domain)),
      m_password(new PasswordField),
      m_keep(new Switch(tr("Keep the password in the keyring of the system"), false)) {
    if (question.isAgain) {
        auto *again =
            new Label(tr("That was not right. Please try again."), 14, Weight::Normal, Ink::Danger);
        again->setWordWrap(true);
        body()->addWidget(again);
    } else if (!question.text.isEmpty()) {
        body()->addWidget(quiet(question.text));
    }
    const auto add = [&](const QString &title, QWidget *field, bool isWanted) {
        if (!isWanted) {
            field->setParent(this);
            field->hide();
            return;
        }
        body()->addWidget(new Label(title, 13, Weight::Medium, Ink::Second));
        body()->addWidget(field);
    };
    add(tr("User name"), m_user, question.wantsUser);
    add(tr("Domain"), m_domain, question.wantsDomain);
    add(tr("Password"), m_password, question.wantsPassword);
    if (question.canBeKept)
        body()->addWidget(m_keep);
    else
        m_keep->setParent(this), m_keep->hide();

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    if (question.canBeGuest)
        addButton(tr("As a Guest"), Button::Kind::Usual, [this] {
            done();
            emit answered({{}, {}, {}, false, true});
        });
    addButton(tr("Connect"), Button::Kind::Main, [this] {
        const PasswordAnswer answer{m_user->text(), m_domain->text(), m_password->field()->text(),
                                    m_keep->isOn(), false};
        done();
        emit answered(answer);
    });
    const bool knowsUser = !question.wantsUser || !question.user.isEmpty();
    open(knowsUser && question.wantsPassword ? m_password->field() : m_user);
}

ServerChoiceDialog::ServerChoiceDialog(QWidget *window, const QString &server, const QString &text,
                                       const QStringList &choices)
    : Dialog(window, server, 520) {
    // The system puts a title of its own into the first line.
    const QString first = text.section(u'\n', 0, 0);
    const QString rest = text.section(u'\n', 1).trimmed();
    if (!rest.isEmpty())
        setTitle(first);
    body()->addWidget(quiet(rest.isEmpty() ? first : rest));
    for (qsizetype i = 0; i < choices.size(); ++i)
        addButton(choices.at(i), Button::Kind::Usual, [this, i] {
            done();
            emit chosen(static_cast<int>(i));
        });
    open();
}
