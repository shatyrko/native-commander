#include "archive_dialogs.h"

#include "archives.h"
#include "format.h"
#include "theme.h"

#include <QBoxLayout>
#include <QCoreApplication>
#include <QFile>

#include <array>

using namespace Qt::StringLiterals;
using Format = Operations::PackFormat;

namespace {

/// In the order of the choice, which is also that of PackFormat.
constexpr std::array endings{".zip"_L1,    ".7z"_L1,      ".tar.gz"_L1,
                             ".tar.xz"_L1, ".tar.zst"_L1, ".tar"_L1};

} // namespace

// ---- The password of an archive ----

PasswordField::PasswordField(QWidget *parent)
    : QWidget(parent), m_field(new TextField), m_eye(new IconButton(Icon::Eye, tr("Show"))) {
    auto *line = new QHBoxLayout(this);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(px(4));
    line->addWidget(m_field, 1);
    line->addWidget(m_eye);
    m_field->setEchoMode(QLineEdit::Password);
    setFocusProxy(m_field);
    connect(m_eye, &IconButton::clicked, this, [this] {
        const bool hidden = m_field->echoMode() == QLineEdit::Password;
        m_field->setEchoMode(hidden ? QLineEdit::Normal : QLineEdit::Password);
        m_eye->setIcon(hidden ? Icon::EyeOff : Icon::Eye);
        m_eye->setToolTip(hidden ? tr("Hide") : tr("Show"));
    });
}

namespace {

class PasswordDialog : public Dialog {
public:
    PasswordDialog(QWidget *window, const QByteArray &file, PasswordTry attempt,
                   std::function<void()> unlocked, const QString &skipText,
                   std::function<void()> skip)
        : Dialog(window, tr("Password Needed"), 460), m_try(std::move(attempt)),
          m_unlocked(std::move(unlocked)), m_password(new PasswordField),
          m_problem(new Label({}, 12, Weight::Normal, Ink::Second)) {
        auto *text = new Label(tr("“%1” is protected by a password.").arg(readable(nameOf(file))),
                               14, Weight::Normal, Ink::Second);
        text->setWordWrap(true);
        m_problem->setWordWrap(true);
        body()->addWidget(text);
        body()->addWidget(m_password);
        body()->addWidget(m_problem);
        addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
        if (skip)
            addButton(skipText, Button::Kind::Usual, [this, skip = std::move(skip)] {
                done();
                skip();
            });
        m_go = addButton(tr("Unlock"), Button::Kind::Main, [this] { go(); });
        connect(m_password->field(), &QLineEdit::textEdited, this,
                [this] { m_problem->setText({}); });
        open(m_password->field());
    }

private:
    /// Trying it can take a moment, because the smallest locked file is unpacked for it.
    void go() {
        const QString password = m_password->field()->text();
        if (password.isEmpty())
            return;
        m_go->setEnabled(false);
        m_problem->setInk(Ink::Second);
        m_problem->setText(tr("Checking…"));
        m_try(this, password, [this](const QString &problem) {
            m_go->setEnabled(true);
            if (problem.isEmpty()) {
                done();
                m_unlocked();
                return;
            }
            m_problem->setInk(Ink::Danger);
            m_problem->setText(problem);
            m_password->field()->setFocus();
            m_password->field()->selectAll();
        });
    }

    PasswordTry m_try;
    std::function<void()> m_unlocked;
    PasswordField *m_password;
    Label *m_problem;
    Button *m_go;
};

} // namespace

Dialog *askForPassword(QWidget *window, const QByteArray &file, PasswordTry attempt,
                       std::function<void()> unlocked, const QString &skipText,
                       std::function<void()> skip) {
    return new PasswordDialog(window, file, std::move(attempt), std::move(unlocked), skipText,
                              std::move(skip));
}

Dialog *askForPassword(QWidget *window, const QByteArray &path, std::function<void()> unlocked,
                       std::function<void()> skip) {
    const QByteArray inside = Archives::of(path);
    const QByteArray archive = inside.isEmpty() ? path : inside;
    return askForPassword(
        window, archive,
        [archive](QObject *context, const QString &password,
                  std::function<void(const QString &)> done) {
            Archives::unlock(context, archive, password, std::move(done));
        },
        std::move(unlocked), QCoreApplication::translate("PasswordDialog", "Skip Locked Files"),
        std::move(skip));
}

// ---- A new archive ----

PackDialog::PackDialog(QWidget *window, Operations &operations, Settings &settings,
                       QList<QByteArray> sources, const QByteArray &here, const QByteArray &there)
    : Dialog(window, {}, 560), m_operations(operations), m_settings(settings),
      m_sources(std::move(sources)), m_here(here), m_there(there),
      m_name(new TextField(readable(Operations::proposedName(m_sources)))),
      m_ending(new Label({}, 14, Weight::Normal, Ink::Second)),
      m_to(new TextField(readable(!there.isEmpty() && settings.packToOther ? there : here))),
      m_format(new Choice({u"ZIP"_s, u"7z"_s, u"TAR.GZ"_s, u"TAR.XZ"_s, u"TAR.ZST"_s, u"TAR"_s},
                          qBound(0, settings.packFormat, static_cast<int>(endings.size()) - 1))),
      m_about(new Label({}, 12, Weight::Normal, Ink::Second)), m_levels(new QWidget),
      m_level(
          new Choice({tr("Fast"), tr("Normal"), tr("Smallest")}, qBound(0, settings.packLevel, 2))),
      m_secret(new QWidget), m_password(new PasswordField),
      m_replace(new Switch(tr("Replace it. The old file goes to the trash"), false)),
      m_problem(new Label({}, 13, Weight::Normal, Ink::Warning)) {
    setTitle(m_sources.size() == 1
                 ? tr("Create Archive")
                 : tr("Create Archive of %1 Items").arg(formatCount(m_sources.size())));
    const auto row = [](const QString &text, QBoxLayout *line) {
        auto *label = new Label(text, 13, Weight::Normal, Ink::Second);
        label->setFixedWidth(px(76));
        line->insertWidget(0, label);
        return line;
    };
    const auto lineOf = [](std::initializer_list<QWidget *> widgets, bool stretched) {
        auto *line = new QHBoxLayout;
        line->setSpacing(px(8));
        for (QWidget *widget : widgets)
            line->addWidget(widget, stretched && widget == *widgets.begin() ? 1 : 0);
        if (!stretched)
            line->addStretch(1);
        return line;
    };
    body()->addLayout(row(tr("Name"), lineOf({m_name, m_ending}, true)));
    if (there.isEmpty() || there == here) {
        body()->addLayout(row(tr("Save in"), lineOf({m_to}, true)));
    } else {
        m_where = new Choice({tr("This Pane"), tr("Other Pane")}, settings.packToOther ? 1 : 0);
        body()->addLayout(row(tr("Save in"), lineOf({m_to, m_where}, true)));
        connect(m_where, &Choice::chosen, this, [this](int index) {
            m_to->setText(readable(index == 1 ? m_there : m_here));
            look();
        });
    }
    body()->addLayout(row(tr("Format"), lineOf({m_format}, false)));
    auto *about = lineOf({m_about}, true);
    about->setContentsMargins(px(84), 0, 0, 0);
    m_about->setWordWrap(true);
    body()->addLayout(about);
    m_levels->setLayout(row(tr("Size"), lineOf({m_level}, false)));
    m_secret->setLayout(row(tr("Password"), lineOf({m_password}, true)));
    for (QWidget *group : {m_levels, m_secret}) {
        group->layout()->setContentsMargins(0, 0, 0, 0);
        body()->addWidget(group);
    }
    m_password->field()->setPlaceholderText(tr("None"));
    m_problem->setWordWrap(true);
    body()->addWidget(m_problem);
    body()->addWidget(m_replace);

    addButton(tr("Cancel"), Button::Kind::Usual, [this] { done(); });
    m_go = addButton(tr("Create"), Button::Kind::Main, [this] { go(); });
    setExtraKey(Qt::Key_F5, [this] { go(); });

    m_later.setSingleShot(true);
    m_later.setInterval(150);
    connect(&m_later, &QTimer::timeout, this, &PackDialog::look);
    connect(m_name, &QLineEdit::textEdited, this, [this] { m_later.start(); });
    connect(m_to, &QLineEdit::textEdited, this, [this] { m_later.start(); });
    connect(m_format, &Choice::chosen, this, &PackDialog::updateAll);
    connect(m_replace, &Switch::toggled, this, &PackDialog::look);
    updateAll();
}

void PackDialog::openHere() {
    open(m_name);
    m_name->selectAll();
}

Format PackDialog::format() const {
    return static_cast<Format>(m_format->current());
}

QByteArray PackDialog::fileName() const {
    const QLatin1StringView ending = endings.at(static_cast<size_t>(m_format->current()));
    QString name = m_name->text().trimmed();
    // Whoever types the ending, too, does not want it twice.
    if (name.endsWith(ending, Qt::CaseInsensitive))
        name.chop(ending.size());
    return name.isEmpty() ? QByteArray() : name.toUtf8() + ending.data();
}

void PackDialog::updateAll() {
    m_ending->setText(endings.at(static_cast<size_t>(m_format->current())));
    switch (format()) {
    case Format::Zip:
        m_about->setText(tr("Opens on every computer. Can have a password."));
        break;
    case Format::SevenZip:
        m_about->setText(tr("Small, but slow to create."));
        break;
    case Format::TarGz:
        m_about->setText(tr("Usual on Linux and macOS. Keeps permissions."));
        break;
    case Format::TarXz:
        m_about->setText(tr("As small as 7z. Keeps permissions."));
        break;
    case Format::TarZst:
        m_about->setText(tr("Very fast and still small. Older programs cannot open it."));
        break;
    case Format::Tar:
        m_about->setText(tr("One file for all, not made smaller."));
        break;
    }
    m_levels->setVisible(format() != Format::Tar);
    m_secret->setVisible(format() == Format::Zip);
    look();
}

/// Says early that the name is taken or cannot be used.
void PackDialog::look() {
    m_later.stop();
    const QByteArray name = fileName();
    const QByteArray folder = typedPath(m_to->text(), m_here);
    QString problem;
    bool possible = true;
    bool taken = false;
    if (name.isEmpty()) {
        possible = false;
    } else if (name.contains('/')) {
        problem = tr("A name cannot contain /");
        possible = false;
    } else if (QFile::exists(readable(joined(folder, name)))) {
        problem = tr("“%1” is already there.").arg(readable(name));
        if (!m_replace->isOn())
            problem += u' ' + tr("The new archive gets another name.");
        taken = true;
    }
    m_problem->setInk(possible ? Ink::Warning : Ink::Danger);
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    m_replace->setVisible(taken);
    m_go->setEnabled(possible);
    place();
}

void PackDialog::go() {
    look();
    if (!m_go->isEnabled())
        return;
    Operations::PackOrder order;
    order.sources = m_sources;
    order.folder = typedPath(m_to->text(), m_here);
    order.name = fileName();
    order.format = format();
    order.level = static_cast<Operations::PackLevel>(m_level->current());
    if (format() == Format::Zip)
        order.password = m_password->field()->text();
    order.replace = m_replace->isVisibleTo(this) && m_replace->isOn();
    QString problem;
    const Operations::JobId job = m_operations.pack(order, &problem);
    if (job == 0) {
        m_problem->setInk(Ink::Danger);
        m_problem->setText(problem);
        m_problem->show();
        place();
        return;
    }
    m_settings.packFormat = m_format->current();
    m_settings.packLevel = m_level->current();
    if (m_where)
        m_settings.packToOther = m_where->current() == 1;
    done();
    emit started(job, order.folder);
}
