/// What people type as the address of a server.

#include "servers.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {

QString say(const char *text) {
    return QCoreApplication::translate("Servers", text);
}

QString schemeOf(ServerKind kind) {
    switch (kind) {
    case ServerKind::Sftp:
        break;
    case ServerKind::Windows:
        return u"smb"_s;
    case ServerKind::WebDav:
        return u"davs"_s;
    case ServerKind::Ftp:
        return u"ftp"_s;
    }
    return u"sftp"_s;
}

/// The name that GVfs has for it, or nothing if there is no such kind.
QString knownScheme(const QString &scheme) {
    static const QHash<QString, QString> known{
        {u"sftp"_s, u"sftp"_s},   {u"ssh"_s, u"sftp"_s},   {u"smb"_s, u"smb"_s},
        {u"cifs"_s, u"smb"_s},    {u"ftp"_s, u"ftp"_s},    {u"ftps"_s, u"ftps"_s},
        {u"ftpis"_s, u"ftpis"_s}, {u"dav"_s, u"dav"_s},    {u"davs"_s, u"davs"_s},
        {u"http"_s, u"dav"_s},    {u"https"_s, u"davs"_s},
    };
    return known.value(scheme);
}

} // namespace

ServerAddress understoodAddress(const QString &typed, ServerKind kind) {
    QString text = typed.trimmed();
    if (text.isEmpty())
        return {{}, say("The address is missing.")};
    if (text.startsWith("\\\\"_L1)) {
        text = u"smb://"_s + text.sliced(2).replace(u'\\', u'/');
    } else if (kind == ServerKind::Windows && !text.contains("://"_L1)) {
        text.replace(u'\\', u'/');
        while (text.startsWith(u'/'))
            text.removeFirst();
    }

    QString scheme = schemeOf(kind);
    if (const qsizetype colon = text.indexOf("://"_L1); colon >= 0) {
        const QString wanted = text.first(colon).toLower();
        scheme = knownScheme(wanted);
        if (scheme.isEmpty())
            return {{}, say("Addresses with “%1://” cannot be connected.").arg(wanted)};
        text = text.sliced(colon + 3);
    } else if (kind == ServerKind::Sftp) {
        // The way of ssh and scp. A number after the colon is a port.
        static const QRegularExpression likeScp(
            u"^([^/:\\[\\]]+|[^/\\[\\]]*\\[[^\\]]+\\]):(?!\\d+(/|$))(.*)$"_s);
        if (const auto match = likeScp.match(text); match.hasMatch()) {
            const QString path = match.captured(3);
            text = match.captured(1) + (path.startsWith(u'/') ? QString() : u"/"_s) +
                   (path == "~"_L1 ? QString() : path);
        }
    }

    const qsizetype slash = text.indexOf(u'/');
    QString host = slash < 0 ? text : text.first(slash);
    QString path = slash < 0 ? QString() : text.sliced(slash);
    QUrl url;
    url.setScheme(scheme);
    if (const qsizetype at = host.lastIndexOf(u'@'); at >= 0) {
        // Whoever types a password here gets asked for it later, because it must not be kept.
        const QString user = host.first(at).section(u':', 0, 0);
        url.setUserName(QUrl::fromPercentEncoding(user.toUtf8()), QUrl::DecodedMode);
        host = host.sliced(at + 1);
    }
    static const QRegularExpression withPort(u"^(.*[^:]|\\[.*\\]):(\\d+)$"_s);
    if (const auto match = withPort.match(host); match.hasMatch() && !host.endsWith(u']')) {
        const int port = match.captured(2).toInt();
        if (port < 1 || port > 65535)
            return {{}, say("The port has to be a number up to 65535.")};
        url.setPort(port);
        host = match.captured(1);
    }
    url.setHost(host);
    if (host.isEmpty() || host.contains(u' ') || url.host().isEmpty())
        return {{}, say("The name of the server is missing or cannot be a name.")};
    // Something copied from a browser is encoded already.
    if (typed.contains("://"_L1))
        path = QUrl::fromPercentEncoding(path.toUtf8());
    while (path.endsWith(u'/'))
        path.chop(1);
    if (scheme == "smb"_L1 && path.size() < 2)
        return {{}, say("Add the name of the shared folder, for example “%1/films”.").arg(host)};
    url.setPath(path, QUrl::DecodedMode);
    return {url.toString(QUrl::FullyEncoded), {}};
}

QString nameOfServer(const QString &address) {
    const QUrl url(address);
    const QString path = url.path(QUrl::FullyDecoded);
    const QString last = path.section(u'/', -1, -1, QString::SectionSkipEmpty);
    const QString host = url.host(QUrl::FullyDecoded);
    if (host.isEmpty())
        return address;
    return last.isEmpty() ? host : say("%1 on %2").arg(last, host);
}

QString nameOfServer(const Server &server) {
    return server.name.isEmpty() ? nameOfServer(server.address) : server.name;
}

QString neededPackage(const QString &scheme, const QString &installer) {
    const bool isWindows = scheme == "smb"_L1;
    const bool isWeb = scheme.startsWith("dav"_L1);
    if (installer == "apt-get"_L1)
        return u"gvfs-backends"_s;
    if (installer == "pacman"_L1 && isWeb)
        return u"gvfs-dnssd"_s;
    return isWindows ? u"gvfs-smb"_s : u"gvfs"_s;
}

QString nameOfRoot(const Server &server) {
    QUrl url(server.address);
    const QStringList parts = url.path(QUrl::FullyEncoded).split(u'/', Qt::SkipEmptyParts);
    const bool isWindows = url.scheme() == "smb"_L1;
    const bool isWeb = url.scheme().startsWith("dav"_L1);
    const qsizetype depth = isWeb ? parts.size() : isWindows ? 1 : 0;
    if (parts.size() <= depth)
        return nameOfServer(server);
    url.setPath(u'/' + parts.first(depth).join(u'/'), QUrl::StrictMode);
    return nameOfServer(url.toString(QUrl::FullyEncoded));
}
