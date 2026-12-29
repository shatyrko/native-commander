#include "eject_dialog.h"

#include "format.h"

#include <QFuture>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {

constexpr int mostShown = 6;

QString titleOf(const DiskUser &user) {
    switch (user.whose) {
    case DiskUser::Whose::Ours:
        return EjectDialog::tr("Native Commander itself");
    case DiskUser::Whose::Started:
        return EjectDialog::tr("%1, started in a terminal here").arg(user.name);
    case DiskUser::Whose::Other:
        break;
    }
    return user.name;
}

} // namespace

EjectDialog::EjectDialog(QWidget *window, const QString &name, const QByteArray &mounted)
    : Dialog(window, tr("“%1” is still in use").arg(name), 480), m_mounted(mounted),
      m_text(new Label({}, 14, Weight::Normal, Ink::Second)), m_list(new QVBoxLayout) {
    m_text->setWordWrap(true);
    body()->addWidget(m_text);
    m_list->setSpacing(px(10));
    body()->addLayout(m_list);
    addButton(tr("Leave It In"), Button::Kind::Usual, [this] { done(); });
    addButton(tr("Try Again"), Button::Kind::Main, [this] {
        m_trying = true;
        emit tryWanted();
    });
    m_timer.setInterval(1'000);
    connect(&m_timer, &QTimer::timeout, this, &EjectDialog::look);
    m_timer.start();
    present({});
    look();
}

void EjectDialog::stillInUse(const QByteArray &mounted) {
    m_mounted = mounted;
    m_trying = false;
    m_seen = false;
    look();
}

void EjectDialog::look() {
    if (m_looking || m_trying)
        return;
    m_looking = true;
    auto promise = std::make_shared<QPromise<QList<DiskUser>>>();
    promise->future().then(this, [this](const QList<DiskUser> &users) {
        m_looking = false;
        if (m_trying)
            return;
        m_seen = m_seen || !users.isEmpty();
        present(users);
        if (m_seen && users.isEmpty()) {
            m_trying = true;
            emit tryWanted();
        }
    });
    QThreadPool::globalInstance()->start([promise, mounted = m_mounted] {
        promise->start();
        promise->addResult(usersOfDisk(mounted));
        promise->finish();
    });
}

void EjectDialog::present(const QList<DiskUser> &users) {
    if (users == m_users && !m_text->text().isEmpty())
        return;
    m_users = users;
    m_text->setText(
        users.isEmpty()
            ? tr("Some program uses it, but the system does not say which one. Close what has "
                 "files of it open and try again.")
            : tr("Close its files in these programs. As soon as nobody uses it any more, it "
                 "is ejected by itself."));
    while (QLayoutItem *item = m_list->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const DiskUser &user : users.first(qMin<qsizetype>(users.size(), mostShown))) {
        auto *line = new QWidget;
        auto *column = new QVBoxLayout(line);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(px(2));
        column->addWidget(new Label(titleOf(user), 14, Weight::Medium));
        if (!user.file.isEmpty() && user.file != m_mounted) {
            auto *file =
                new Label(readable(user.file.sliced(qMin(user.file.size(), m_mounted.size() + 1))),
                          12, Weight::Normal, Ink::Second);
            file->setText(file->fontMetrics().elidedText(file->text(), Qt::ElideMiddle, px(420)));
            column->addWidget(file);
        }
        m_list->addWidget(line);
        // Otherwise it would have no size until the next event.
        line->show();
    }
    if (users.size() > mostShown) {
        auto *more = new Label(tr("And %1 more").arg(users.size() - mostShown), 13, Weight::Normal,
                               Ink::Second);
        m_list->addWidget(more);
        more->show();
    }
    place();
}
