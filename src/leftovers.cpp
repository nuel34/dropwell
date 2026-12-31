#include "leftovers.h"

#include "parts.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

namespace leftovers {

namespace {

// Folders that many programs share, and names that say nothing.
const QSet<QString> shared{
    "app", "apps", "appimage", "application", "applications", "autostart", "backgrounds", "bin", "browser", "cache", "chrome", "client",
    "color", "config", "containers", "data", "dbus", "dbus1", "dconf", "default", "desktop", "doc", "dropwell", "editor", "electron", "environmentd", "flatpak",
    "fontconfig", "fonts", "game", "git", "gnome", "gnupg", "gtk20", "gtk30", "gtk40", "gvfsmetadata", "icc", "icons", "ime", "java", "kde", "keyrings",
    "launcher", "licenses", "local", "main", "man", "menus", "mime", "nautilus", "node", "pki", "player", "plasma", "program", "pulse", "python",
    "qt", "qtproject", "run", "share", "sounds", "ssh", "start", "state", "systemd", "test", "themes", "thumbnails", "trash", "user", "wallpapers",
    "wine", "xdg", "xorg"};

QString plainName(const QString &name) {
    QString plain;
    for (const QChar c : name.toLower())
        if (c.isLetterOrNumber())
            plain += c;
    return plain;
}

// "TelegramDesktop" and "localsend_app" are Telegram and LocalSend.
QString bareName(const QString &name) {
    QString plain = plainName(name);
    for (const char *ending : {"desktop", "app"})
        if (plain.endsWith(QLatin1String(ending)) && plain.size() >= qsizetype(qstrlen(ending)) + 3) {
            plain.chop(qsizetype(qstrlen(ending)));
            break;
        }
    return plain;
}

bool sameAppElsewhere(const App &app, const Places &places) {
    const QString program = QFileInfo(app.program).fileName();
    for (const QString &folder : places.programs)
        if (QFileInfo::exists(folder + '/' + program))
            return true;
    for (const QString &folder : places.entries) {
        const QFileInfoList files = QDir(folder).entryInfoList({"*.desktop"}, QDir::Files);
        for (const QFileInfo &info : files) {
            QFile file(info.filePath());
            if (info.size() > parts::largestText * 4 || !file.open(QIODevice::ReadOnly))
                continue;
            AppImage other;
            parts::describe(other, QString::fromUtf8(file.readAll()));
            if (other.name.compare(app.name, Qt::CaseInsensitive) == 0)
                return true;
        }
    }
    return false;
}

} // namespace

Places Places::ofThisUser() {
    const auto place = [](QStandardPaths::StandardLocation location) { return QStandardPaths::writableLocation(location); };
    const QString state = qEnvironmentVariable("XDG_STATE_HOME");
    Places places;
    places.home = QDir::homePath();
    places.folders = QStringList{place(QStandardPaths::GenericConfigLocation), place(QStandardPaths::GenericDataLocation),
                                 place(QStandardPaths::GenericCacheLocation),
                                 state.startsWith('/') ? state : QDir::homePath() + "/.local/state"};
    places.programs = QStringList{"/usr/bin", "/usr/local/bin", "/snap/bin"};
    QStringList data = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    data.removeAll(place(QStandardPaths::GenericDataLocation));
    data << "/usr/share" << "/usr/local/share" << "/var/lib/flatpak/exports/share" << QDir::homePath() + "/.local/share/flatpak/exports/share"
         << "/var/lib/snapd/desktop";
    data.removeDuplicates();
    for (const QString &folder : std::as_const(data))
        places.entries << folder + "/applications";
    return places;
}

QStringList of(const App &app, const Places &places) {
    if (sameAppElsewhere(app, places))
        return {};
    QSet<QString> names;
    for (const QString &name : {app.name, QFileInfo(app.program).completeBaseName(), app.windowClass})
        for (const QString &form : {plainName(name), bareName(name)})
            if (form.size() >= 3 && !shared.contains(form))
                names << form;

    QStringList found;
    const auto add = [&](const QFileInfo &info) {
        // A link leads to something that is kept elsewhere for a reason.
        if (info.isDir() && !info.isSymLink() && !places.folders.contains(info.absoluteFilePath()) && !found.contains(info.absoluteFilePath()))
            found << info.absoluteFilePath();
    };
    for (const QString &place : places.folders) {
        const QFileInfoList folders = QDir(place).entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoSymLinks | QDir::NoDotAndDotDot);
        for (const QFileInfo &info : folders) {
            const QString name = info.fileName();
            const QString last = name.count('.') >= 2 && !name.startsWith('.') ? name.section('.', -1) : name;
            const QString plain = plainName(name);
            if (shared.contains(plain) || shared.contains(plainName(last)))
                continue;
            if (names.contains(plain) || names.contains(bareName(name)) || names.contains(plainName(last)) || names.contains(bareName(last)))
                add(info);
        }
    }
    // VS Code and its relatives name one more, in the home folder.
    if (!app.folder.isEmpty()) {
        const QJsonObject product = QJsonDocument::fromJson(
            parts::contents(app.folder, app.folder + "/resources/app/product.json", 4 * 1024 * 1024)).object();
        const QString name = product["dataFolderName"].toString();
        static const QRegularExpression simple("^\\.[A-Za-z0-9][A-Za-z0-9_-]{2,40}$");
        if (simple.match(name).hasMatch() && !shared.contains(plainName(name)))
            add(QFileInfo(places.home + '/' + name));
    }
    return found;
}

qint64 sizeOf(const QStringList &folders) {
    qint64 size = 0;
    for (const QString &folder : folders) {
        QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext())
            size += it.nextFileInfo().size();
    }
    return size;
}

} // namespace leftovers
