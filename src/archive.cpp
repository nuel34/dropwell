#include "archive.h"

#include "parts.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>

namespace archive {

namespace {

constexpr int mostFiles = 500'000;
constexpr int mostChoices = 30;
constexpr int mostPictures = 100;
constexpr int longestLine = 64 * 1024;
constexpr int longestWait = 180'000;

struct File {
    QString path; // inside the app's folder
    qint64 size = 0;
    bool program = false;

    qsizetype depth() const { return path.count('/'); }
    QString name() const { return path.section('/', -1); }
};

// The files that may say something about the app, and those that show it.
const QStringList textPatterns{"*.desktop", "*application.ini", "*/resources/app/product.json"};
const QStringList iconPatterns{"*/apps/*.png", "*/apps/*.svg", "*/icons/default/*.png", "*/resources/linux/*.png",
                               "*/[Ii]con*/*/*.png"};
// Only beside the program, since there can be thousands deeper inside.
const QStringList topPatterns{"*.png", "*.svg", "*/*.png", "*/*.svg", "./*/*.png", "./*/*.svg"};

bool isZip(const QByteArray &start) {
    return start.startsWith("PK\x03\x04");
}

bool isZipFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && isZip(file.read(4));
}

// Files that are marked as programs, but are something else.
bool looksLikeDocument(const QString &name) {
    static const QRegularExpression ending("\\.(png|svg|jpe?g|gif|ico|txt|md|html?|pdf|json|xml|ya?ml|toml|ini|cfg|conf|css|js|c|h|cpp|"
                                           "desktop|dat|pak|ttf|otf|exe|dll|bat|gz|xz|zip)$", QRegularExpression::CaseInsensitiveOption);
    return ending.match(name).hasMatch();
}

// Programs that come with an app, but aren't it.
bool isHelper(const QString &name) {
    static const QRegularExpression helper("^((chrome|.*)[-_]sandbox|.*crash.*handler|.*crash.?report.*|(un)?install(er)?|updater?)(\\.sh)?$",
                                           QRegularExpression::CaseInsensitiveOption);
    return helper.match(name).hasMatch();
}

QProcess *startTar(const QString &tar, const QStringList &arguments, QObject *parent, bool onlyParts = false) {
    auto *process = new QProcess(parent);
    if (onlyParts)
        parts::limitFiles(process);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("LC_ALL", "C.UTF-8");
    environment.remove("TAR_OPTIONS");
    process->setProcessEnvironment(environment);
    process->setStandardErrorFile(QProcess::nullDevice());
    process->setStandardInputFile(QProcess::nullDevice());
    process->start(tar, arguments);
    return process;
}

// `folder` holds at least the files the patterns name.
void workOut(AppImage &app, QList<File> files, const QString &folder, const QString &folderName, const QString &chosen) {
    std::stable_sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.depth() < b.depth(); });
    const auto textOf = [&](const QString &path) {
        return QString::fromUtf8(parts::contents(folder, folder + '/' + path, parts::largestText));
    };
    const auto programNamed = [&](const QString &name) {
        for (const File &file : std::as_const(files))
            if (file.program && !name.isEmpty() && file.name().compare(name, Qt::CaseInsensitive) == 0)
                return file.path;
        return QString();
    };
    const QString fromFolder = parts::cleanName(folderName);
    QStringList iconNames;
    QString fullName;

    for (const File &file : std::as_const(files)) {
        if (!app.program.isEmpty())
            break;
        if (file.path.endsWith(".desktop")) {
            AppImage described;
            parts::describe(described, textOf(file.path));
            // One without a program of its own describes something else.
            const QString program = programNamed(described.program);
            if (program.isEmpty() || described.name.isEmpty())
                continue;
            app.name = described.name;
            app.comment = described.comment;
            app.categories = described.categories;
            app.mimeTypes = described.mimeTypes;
            app.windowClass = described.windowClass;
            app.arguments = described.arguments;
            app.program = program;
            iconNames << described.iconName;
        } else if (file.name() == "application.ini" && file.depth() == 0) {
            // Firefox, Thunderbird and their relatives.
            QHash<QString, QString> values;
            const QStringList lines = textOf(file.path).split('\n');
            for (const QString &line : lines)
                if (line.contains('=') && !values.contains(line.section('=', 0, 0)))
                    values.insert(line.section('=', 0, 0), parts::plain(line.section('=', 1)));
            app.program = programNamed(values.value("RemotingName"));
            if (app.program.isEmpty() || values.value("Name").isEmpty()) {
                app.program.clear();
                continue;
            }
            app.name = values.value("Name").left(80);
            app.version = values.value("Version").left(40);
            app.windowClass = values.value("RemotingName");
            app.arguments = QStringList{"%u"};
            // Neither says in the archive what it opens.
            if (QFileInfo(folder + "/browser").isDir() || std::any_of(files.cbegin(), files.cend(), [](const File &one) {
                    return one.path.startsWith("browser/"); })) {
                app.categories = "Network;WebBrowser;";
                app.mimeTypes = "text/html;application/xhtml+xml;x-scheme-handler/http;x-scheme-handler/https;";
            } else if (app.windowClass.contains("thunderbird", Qt::CaseInsensitive)) {
                app.categories = "Network;Email;";
                app.mimeTypes = "x-scheme-handler/mailto;message/rfc822;";
            }
        } else if (file.path == "resources/app/product.json") {
            // VS Code and its relatives.
            const QJsonObject product = QJsonDocument::fromJson(
                parts::contents(folder, folder + '/' + file.path, 4 * 1024 * 1024)).object();
            app.program = programNamed(product["applicationName"].toString());
            fullName = parts::plain(product["nameLong"].toString(), 80);
            if (app.program.isEmpty() || fullName.isEmpty()) {
                app.program.clear();
                continue;
            }
            app.name = fullName;
            app.version = parts::plain(product["version"].toString(), 40);
            app.windowClass = parts::plain(product["nameShort"].toString(), 80);
            app.arguments = QStringList{"%F"};
            app.categories = "Development;IDE;TextEditor;";
            app.mimeTypes = "text/plain;";
            // Signing in ends with a link of its own.
            static const QRegularExpression simple("^[a-z][a-z0-9+.-]{1,40}$");
            if (const QString link = product["urlProtocol"].toString(); simple.match(link).hasMatch()) {
                app.linkTypes = "x-scheme-handler/" + link + ';';
                app.linkArguments = "--open-url %U";
            }
        }
    }

    if (app.program.isEmpty()) {
        static const QSet<QString> building{"configure", "configure.ac", "CMakeLists.txt", "Makefile", "meson.build",
                                            "Cargo.toml", "setup.py", "pyproject.toml", "go.mod", "package.json"};
        QStringList beside, inBin;
        bool source = false;
        for (const File &file : std::as_const(files)) {
            if (file.depth() > 1)
                break;
            source = source || (file.depth() == 0 && building.contains(file.name()));
            if (!file.program || looksLikeDocument(file.name()))
                continue;
            if (file.depth() == 0)
                beside << file.path;
            else if (file.path.startsWith("bin/"))
                inBin << file.path;
        }
        const QStringList all = beside.isEmpty() ? inBin : beside;
        QStringList likely;
        for (const QString &path : all)
            if (!isHelper(path.section('/', -1)))
                likely << path;
        const auto same = std::find_if(all.cbegin(), all.cend(), [&](const QString &path) {
            return path.section('/', -1).compare(fromFolder, Qt::CaseInsensitive) == 0;
        });
        if (!chosen.isEmpty() && std::any_of(files.cbegin(), files.cend(), [&](const File &file) {
                return file.program && file.path == chosen; }))
            app.program = chosen;
        else if (same != all.cend())
            app.program = *same;
        else if (source)
            app.problem = AppImage::SourceCode;
        else if (likely.size() == 1)
            app.program = likely.first();
        else if (all.isEmpty())
            app.problem = AppImage::NoProgram;
        else {
            app.problem = AppImage::Unclear;
            app.choices = (likely.isEmpty() ? all : likely).mid(0, mostChoices);
        }
        if (app.program.isEmpty())
            return;
        app.name = fromFolder.isEmpty() ? app.name : fromFolder;
    }
    app.described = true;

    // The sharpest picture with the right name, or in one of the usual places.
    const QString program = app.program.section('/', -1);
    iconNames << program;
    iconNames.removeAll(QString());
    for (const bool named : {true, false}) {
        for (const File &file : std::as_const(files)) {
            const QString name = file.name();
            if (!name.endsWith(".png") && !name.endsWith(".svg"))
                continue;
            const bool usual = file.path.contains("icons/default/default") || file.path.contains("resources/app/resources/linux/");
            if (named ? !iconNames.contains(name.chopped(4)) : !usual)
                continue;
            const QByteArray icon = parts::contents(folder, folder + '/' + file.path, parts::largestIcon);
            if (parts::widthOf(icon) > parts::widthOf(app.icon))
                app.icon = icon;
        }
        if (!app.icon.isEmpty())
            break;
    }
    if (app.icon.isEmpty()) {
        const QString id = program.toLower();
        const QString path = systemIcon(iconNames + QStringList{id, id + "-desktop", "org." + id + ".desktop"});
        QFile icon(path);
        if (!path.isEmpty() && icon.size() <= parts::largestIcon && icon.open(QIODevice::ReadOnly))
            app.icon = icon.readAll();
    }
    app.iconSuffix = parts::kindOf(app.icon);
    if (app.iconSuffix.isEmpty())
        app.icon.clear();
}

} // namespace

QString systemIcon(const QStringList &names) {
    const QStringList folders = QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, "icons/hicolor",
                                                          QStandardPaths::LocateDirectory);
    for (const QString &name : names)
        for (const char *size : {"scalable", "512x512", "256x256", "128x128"})
            for (const QString &folder : folders)
                for (const char *suffix : {".svg", ".png"})
                    if (const QString file = folder + '/' + size + "/apps/" + name + suffix; QFileInfo(file).isFile())
                        return file;
    return {};
}

bool isArchive(const QByteArray &start) {
    return start.startsWith(QByteArray("\xfd" "7zXZ\0", 6)) || start.startsWith("\x1f\x8b") || start.startsWith("BZh")
        || start.startsWith("\x28\xb5\x2f\xfd") || isZip(start);
}

QString nameOf(const QString &path) {
    static const QRegularExpression ending("\\.(tar\\.\\w+|t[gxb]z|txz|tzst|zip)$");
    return QFileInfo(path).fileName().remove(ending);
}

AppImage read(const QString &path, const QString &chosen, const QString &tar, const QString &unzip) {
    AppImage app;
    app.folder = true;
    app.path = QFileInfo(path).absoluteFilePath();
    const QTemporaryDir folder;
    // The list and the few files that matter are read at the same time, since
    // each has to go through the whole archive.
    QObject processes;
    const bool zip = isZipFile(app.path);
    auto *list = zip ? startTar(unzip, {"-Z", app.path}, &processes)
                     : startTar(tar, {"-tvf", app.path, "--numeric-owner", "--quoting-style=literal"}, &processes);
    // A zip has its list at the end, so there the files can wait for it.
    auto *some = zip ? nullptr : startTar(tar, QStringList{"-xf", app.path, "-C", folder.path(), "--no-same-owner", "--no-same-permissions",
                                           "--wildcards", "--wildcards-match-slash"} + textPatterns + iconPatterns
                               + QStringList{"--no-wildcards-match-slash"} + topPatterns, &processes, true);
    if (!list->waitForStarted(3000)) {
        app.problem = zip ? AppImage::NoUnzip : AppImage::Unreadable;
        return app;
    }
    static const QRegularExpression zipLine("^([-dl])(\\S+)\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\S+\\s+\\S+\\s+\\S+\\s(.*)$");
    static const QRegularExpression tarLine("^([-dlhbcps])(\\S{9})\\S*\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\S+\\s(?:\\./)?(.*)$");
    QList<File> files;
    QSet<QString> tops;
    QStringList pictures;
    app.size = 0;
    const auto take = [&](const QByteArray &line) {
        QString text = QString::fromUtf8(line);
        text.chop(1);
        const auto match = (zip ? zipLine : tarLine).match(text);
        if (!match.hasMatch() || match.captured(4).isEmpty())
            return;
        if (files.size() >= mostFiles) {
            app.problem = AppImage::Unreadable;
            return;
        }
        const QString name = match.captured(4);
        // A system package, which is laid out for the root of the disk.
        if (name == ".PKGINFO") {
            app.problem = AppImage::SystemPackage;
            return;
        }
        tops << name.section('/', 0, 0) + (name.contains('/') || match.captured(1) == "d" ? "/" : "");
        if (match.captured(1) != "-")
            return;
        const qint64 size = match.captured(3).toLongLong();
        app.size += size;
        if (zip && name.count('/') < 2 && (name.endsWith(".png") || name.endsWith(".svg")) && pictures.size() < mostPictures
            && !name.startsWith('-')) {
            QString exactly = name;
            pictures << exactly.replace(QRegularExpression("([\\[\\]*?\\\\])"), "\\\\1");
        }
        static const QRegularExpression library("\\.so(\\.[0-9]+)*$|\\.node$");
        files << File{name, size, match.captured(2).contains('x') && !library.match(name).hasMatch()};
    };

    // Taken in as it comes, since the list alone can be larger than the memory.
    const QDeadlineTimer deadline(longestWait);
    QElapsedTimer looked;
    looked.start();
    for (bool running = true; running;) {
        list->waitForReadyRead(50);
        running = list->state() != QProcess::NotRunning;
        while (app.problem == AppImage::None && list->canReadLine())
            take(list->readLine());
        if (list->bytesAvailable() > longestLine || (running && deadline.hasExpired()))
            app.problem = AppImage::Unreadable;
        if (app.problem != AppImage::None)
            return app;
        if (some && looked.elapsed() >= 50) {
            if (parts::holdTooMuch(folder.path()))
                some->kill();
            looked.restart();
        }
    }
    if (list->exitStatus() != QProcess::NormalExit || list->exitCode() != 0) {
        app.problem = AppImage::Unreadable;
        return app;
    }
    if (some)
        parts::waitFor(some, folder.path(), deadline); // fails when a pattern fits nothing
    if (zip) {
        // The empty password keeps it from asking for one.
        auto *files = startTar(unzip, QStringList{"-q", "-o", "-P", "", app.path} + textPatterns + iconPatterns + pictures
                                          + QStringList{"-d", folder.path()}, &processes, true);
        parts::waitFor(files, folder.path(), deadline);
    }

    QString root;
    if (tops.size() == 1 && tops.values().first().endsWith('/')) {
        root = tops.values().first().chopped(1);
        for (File &file : files)
            file.path.remove(0, root.size() + 1);
    }
    const QString fileName = nameOf(path);
    app.name = parts::cleanName(fileName);
    workOut(app, files, root.isEmpty() ? folder.path() : folder.filePath(root), root.isEmpty() ? fileName : root, chosen);
    if (app.version.isEmpty()) {
        static const QRegularExpression number("(?<![\\d.])\\d+(\\.\\d+)+");
        app.version = number.match(fileName).captured();
        if (app.version.isEmpty())
            app.version = number.match(root).captured();
    }
    return app;
}

AppImage readFolder(const QString &folder, const QString &chosen) {
    AppImage app;
    app.folder = true;
    app.path = folder;
    QList<File> files;
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext() && files.size() < mostFiles) {
        const QFileInfo info = it.nextFileInfo();
        app.size += info.size();
        files << File{info.filePath().mid(folder.size() + 1), info.size(), info.isExecutable()};
    }
    workOut(app, files, folder, QFileInfo(folder).fileName(), chosen);
    return app;
}

bool unpack(const QString &path, const QString &folder, const QString &tar) {
    // Both tools keep files from ending up outside the folder.
    QObject parent;
    const bool zip = isZipFile(path);
    auto *process = zip ? startTar("unzip", {"-q", "-o", "-P", "", path, "-d", folder}, &parent) : startTar(tar, {"-xf", path, "-C", folder, "--no-same-owner", "--no-same-permissions"}, &parent);
    return process->waitForStarted(3000) && process->waitForFinished(-1) && process->exitStatus() == QProcess::NormalExit
        && process->exitCode() <= (zip ? 1 : 0); // 1 is a warning
}

bool isProgram(const QString &path) {
    QFile file(path);
    if (!QFileInfo(path).isExecutable() || !file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray head = file.read(20);
    if (head.startsWith("#!"))
        return true;
    return head.size() == 20 && head.startsWith("\x7f" "ELF") && parts::runsHere(qFromLittleEndian<quint16>(head.constData() + 18));
}

} // namespace archive
