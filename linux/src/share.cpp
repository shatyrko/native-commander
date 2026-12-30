#include "share.h"

#include "clipboard.h"
#include "format.h"

#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace {

struct Known {
    /// A part of the id, in small letters.
    QLatin1StringView id;
    Receiver::Way way;
};

/// Programs for writing to people, and for sending to other devices. What is not here can be
/// reached by "Open With".
constexpr std::array known{
    Known{"telegram"_L1, Receiver::Way::Send},
    Known{"tdesktop"_L1, Receiver::Way::Send},
    Known{"ayugram"_L1, Receiver::Way::Send},
    Known{"64gram"_L1, Receiver::Way::Send},
    Known{"localsend"_L1, Receiver::Way::Open},
    Known{"kdeconnect.handler"_L1, Receiver::Way::Open},
    Known{"signal"_L1, Receiver::Way::Clipboard},
    Known{"discord"_L1, Receiver::Way::Clipboard},
    Known{"vesktop"_L1, Receiver::Way::Clipboard},
    Known{"slack"_L1, Receiver::Way::Clipboard},
    Known{"whatsapp"_L1, Receiver::Way::Clipboard},
    Known{"zapzap"_L1, Receiver::Way::Clipboard},
    Known{"wasistlos"_L1, Receiver::Way::Clipboard},
    Known{"karere"_L1, Receiver::Way::Clipboard},
    Known{"viber"_L1, Receiver::Way::Clipboard},
    Known{"element"_L1, Receiver::Way::Clipboard},
    Known{"fractal"_L1, Receiver::Way::Clipboard},
    Known{"nheko"_L1, Receiver::Way::Clipboard},
    Known{"cinny"_L1, Receiver::Way::Clipboard},
    Known{"neochat"_L1, Receiver::Way::Clipboard},
    Known{"dino"_L1, Receiver::Way::Clipboard},
    Known{"gajim"_L1, Receiver::Way::Clipboard},
    Known{"threema"_L1, Receiver::Way::Clipboard},
    Known{"mattermost"_L1, Receiver::Way::Clipboard},
    Known{"zulip"_L1, Receiver::Way::Clipboard},
    Known{"rocketchat"_L1, Receiver::Way::Clipboard},
    Known{"teams"_L1, Receiver::Way::Clipboard},
    Known{"simplex"_L1, Receiver::Way::Clipboard},
    Known{"session-desktop"_L1, Receiver::Way::Clipboard},
};

/// Whether the word stands in the id on its own: "dino" is in "im.dino.Dino.desktop", but not in
/// "dinosaur.desktop".
bool isNamed(const QString &id, QLatin1StringView word) {
    for (qsizetype at = id.indexOf(word); at >= 0; at = id.indexOf(word, at + 1)) {
        const auto isLetter = [&](qsizetype place) {
            return place >= 0 && place < id.size() && id.at(place).isLetter();
        };
        const qsizetype end = at + word.size();
        // "telegramdesktop" and "whatsapp-for-linux" are meant, too.
        if (!isLetter(at - 1) && (!isLetter(end) || id.sliced(end).startsWith("desktop"_L1)))
            return true;
    }
    return false;
}

} // namespace

QList<Receiver> receivers(const QStringList &order) {
    QList<Receiver> all;
    const App mail = AppSystem::the().forScheme("mailto");
    // A browser is no program for mail, although some say so.
    static const QStringList browsers{u"firefox"_s, u"chrom"_s, u"brave"_s,
                                      u"vivaldi"_s, u"zen"_s,   u"librewolf"_s};
    const QString mailId = QString::fromUtf8(mail.id).toLower();
    if (!mail.isNull() && std::none_of(browsers.cbegin(), browsers.cend(),
                                       [&](const auto &one) { return mailId.contains(one); }))
        all.append({mail, Receiver::Way::Mail});
    for (const App &app : AppSystem::the().all()) {
        const QString id = QString::fromUtf8(app.id).toLower();
        const auto *const found = std::find_if(
            known.cbegin(), known.cend(), [&](const Known &one) { return isNamed(id, one.id); });
        if (found != known.cend())
            all.append({app, found->way});
    }
    const auto placeOf = [&](const Receiver &one) {
        const qsizetype place = order.indexOf(QString::fromUtf8(one.app.id));
        return place < 0 ? order.size() : place;
    };
    std::stable_sort(all.begin(), all.end(), [&](const Receiver &one, const Receiver &two) {
        return placeOf(one) < placeOf(two);
    });
    return all;
}

bool send(const Receiver &receiver, const QList<QByteArray> &files, QString &problem) {
    AppSystem &system = AppSystem::the();
    QStringList names;
    for (const QByteArray &file : files)
        names << readable(file);
    switch (receiver.way) {
    case Receiver::Way::Send:
        return system.start(receiver.app, QStringList{u"-sendpath"_s} + names);
    case Receiver::Way::Mail: {
        const QString id = QString::fromUtf8(receiver.app.id).toLower();
        if (id.contains("thunderbird"_L1) || id.contains("betterbird"_L1)) {
            QStringList addresses;
            for (const QString &name : names)
                // A comma or a quote would end the address.
                addresses << QString::fromLatin1(QUrl::fromLocalFile(name).toEncoded())
                                 .replace(u',', "%2C"_L1)
                                 .replace(u'\'', "%27"_L1);
            return system.start(receiver.app,
                                {u"-compose"_s, u"attachment='%1'"_s.arg(addresses.join(u','))});
        }
        QStringList arguments;
        for (const QString &name : names)
            arguments << u"--attach"_s << name;
        App tool = receiver.app;
        tool.command = QStringList{u"xdg-email"_s};
        return system.start(tool, arguments);
    }
    case Receiver::Way::Open:
        return system.open(receiver.app, files, problem);
    case Receiver::Way::Clipboard:
        putFilesOnClipboard(files, false);
        return system.open(receiver.app, {}, problem);
    }
    return false;
}
