#include "appimage.h"

#include "archive.h"
#include "parts.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>
#include <QUrlQuery>
#include <QtEndian>

#include <csignal>

#include <sys/resource.h>
#include <sys/xattr.h>

using namespace parts;

namespace {

// The files are packed right behind the program that unpacks them, which ends
// with its table of sections.
struct Program {
    bool valid = false;
    quint16 machine = 0;
    qint64 end = 0;
};

Program readProgram(QFile &file) {
    Program program;
    const QByteArray head = file.read(64);
    if (head.size() < 64 || !head.startsWith("\x7f" "ELF") || head[5] != 1 || head.mid(8, 2) != "AI")
        return program;
    const auto *data = reinterpret_cast<const uchar *>(head.constData());
    const bool wide = head[4] == 2;
    program.machine = qFromLittleEndian<quint16>(data + 18);
    const quint64 table = wide ? qFromLittleEndian<quint64>(data + 40) : qFromLittleEndian<quint32>(data + 32);
    const quint64 entry = qFromLittleEndian<quint16>(data + (wide ? 58 : 46));
    const quint64 count = qFromLittleEndian<quint16>(data + (wide ? 60 : 48));
    if (table > quint64(file.size()))
        return program;
    program.end = qint64(table + entry * count);
    program.valid = true;
    return program;
}

bool unpack(const QString &tool, const QString &file, qint64 offset, const QString &folder, const QStringList &names) {
    QProcess process;
    limitFiles(&process);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(tool, QStringList{"-no-progress", "-no-xattrs", "-force", "-offset", QString::number(offset),
                                    "-dest", folder, file} + names);
    if (!process.waitForStarted(3000))
        return false;
    waitFor(&process, folder, QDeadlineTimer(15000));
    return true;
}

QString nameFromFile(const QString &path) {
    return cleanName(QFileInfo(path).completeBaseName());
}
QString addressOf(const QString &path) {
    QByteArray value(4096, 0);
    const auto length = getxattr(QFile::encodeName(path).constData(), "user.xdg.origin.url", value.data(), value.size());
    return length > 0 ? QString::fromUtf8(value.left(length)) : QString();
}

} // namespace

namespace parts {

bool runsHere(quint16 machine) {
#if defined(__x86_64__)
    return machine == 62 || machine == 3;
#elif defined(__aarch64__)
    return machine == 183;
#else
    Q_UNUSED(machine)
    return true;
#endif
}

// Only what is a plain file inside the folder: a link, or a folder on the way
// that is one, could point at the user's own files.
QByteArray contents(const QString &folder, const QString &path, qint64 limit) {
    const QFileInfo info(path);
    if (!info.canonicalFilePath().startsWith(QFileInfo(folder).canonicalFilePath() + '/'))
        return {};
    QFile file(path);
    if (info.isSymLink() || !info.isFile() || info.size() > limit || !file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

void limitFiles(QProcess *process) {
    process->setChildProcessModifier([] {
        const rlimit limit{rlim_t(largestPart), rlim_t(largestPart)};
        setrlimit(RLIMIT_FSIZE, &limit);
        // Goes on with the next file instead of ending here.
        std::signal(SIGXFSZ, SIG_IGN);
    });
}

bool holdTooMuch(const QString &folder) {
    qint64 size = 0;
    int count = 0;
    QDirIterator it(folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        size += it.nextFileInfo().size();
        if (size > mostParts || ++count > mostPartFiles)
            return true;
    }
    return false;
}

void waitFor(QProcess *process, const QString &folder, const QDeadlineTimer &deadline) {
    while (!process->waitForFinished(50) && process->state() != QProcess::NotRunning) {
        if (deadline.hasExpired() || holdTooMuch(folder)) {
            process->kill();
            process->waitForFinished(1000);
            return;
        }
    }
}

QString plain(const QString &text, int longest) {
    QString clean;
    for (const QChar c : text)
        if (c.isPrint())
            clean += c;
    return clean.trimmed().left(longest);
}

void describe(AppImage &app, const QString &entry) {
    bool inEntry = false;
    for (const QString &line : entry.split('\n')) {
        if (line.startsWith('[')) {
            inEntry = line.trimmed() == "[Desktop Entry]";
            continue;
        }
        const qsizetype at = line.indexOf('=');
        if (!inEntry || at < 0)
            continue;
        const QString key = line.left(at).trimmed();
        const QString value = plain(line.mid(at + 1), 4000);
        if (key == "Name" && !value.isEmpty())
            app.name = value.left(80);
        else if (key == "Comment")
            app.comment = value.left(200);
        else if (key == "X-AppImage-Version")
            app.version = value.left(40);
        else if (key == "Categories")
            app.categories = value;
        else if (key == "MimeType")
            app.mimeTypes = value;
        else if (key == "Icon") {
            static const QRegularExpression simple("^[A-Za-z0-9][A-Za-z0-9._-]*$");
            if (simple.match(value).hasMatch())
                app.iconName = value;
        } else if (key == "StartupWMClass")
            app.windowClass = value;
        else if (key == "Exec") {
            static const QRegularExpression first("^\\s*(?:\"([^\"]+)\"|(\\S+))");
            const auto word = first.match(value);
            app.program = (word.captured(1) + word.captured(2)).section('/', -1);
            // The program itself is replaced, so only what it is given matters.
            for (const QString &word : value.split(' ', Qt::SkipEmptyParts).mid(1)) {
                static const QRegularExpression known("^(%[fFuU]|--?[A-Za-z0-9][-A-Za-z0-9=_,.]*)$");
                if (known.match(word).hasMatch())
                    app.arguments << word;
            }
        }
    }
}

QString kindOf(const QByteArray &icon) {
    if (icon.startsWith("\x89PNG"))
        return "png";
    return icon.left(4096).contains("<svg") ? "svg" : QString();
}

// How sharp a picture is: its width, or without end for a drawing.
int widthOf(const QByteArray &icon) {
    const QString kind = kindOf(icon);
    if (kind == "svg")
        return 1 << 20;
    return kind == "png" && icon.size() > 24 ? qFromBigEndian<qint32>(icon.constData() + 16) : 0;
}

QString cleanName(QString name) {
    static const QRegularExpression rest("[-_. ]v?(\\d+(\\.\\d+)+.*|x86[-_]64.*|amd64.*|aarch64.*|arm64.*|linux.*)$",
                                         QRegularExpression::CaseInsensitiveOption);
    const QString whole = name;
    name.remove(rest);
    return plain(name.isEmpty() ? whole : name, 80);
}

} // namespace parts

// It stands in a section of the program of its own.
QString AppImage::updateAddress(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !readProgram(file).valid)
        return {};
    file.seek(0);
    const QByteArray head = file.read(64);
    const auto *data = reinterpret_cast<const uchar *>(head.constData());
    const bool wide = head[4] == 2;
    const auto number = [wide](const uchar *at) -> quint64 {
        return wide ? qFromLittleEndian<quint64>(at) : qFromLittleEndian<quint32>(at);
    };
    const quint64 table = number(data + (wide ? 40 : 32));
    const int entry = qFromLittleEndian<quint16>(data + (wide ? 58 : 46));
    const int count = qFromLittleEndian<quint16>(data + (wide ? 60 : 48));
    const int names = qFromLittleEndian<quint16>(data + (wide ? 62 : 50));
    if (entry < (wide ? 64 : 40) || names >= count || !file.seek(qint64(table)))
        return {};
    const QByteArray sections = file.read(qint64(entry) * count);
    if (sections.size() != qsizetype(entry) * count)
        return {};
    const auto contentOf = [&](int section, qint64 limit) {
        const auto *at = reinterpret_cast<const uchar *>(sections.constData()) + qsizetype(section) * entry;
        const quint64 offset = number(at + (wide ? 24 : 16)), size = number(at + (wide ? 32 : 20));
        return offset < quint64(file.size()) && file.seek(qint64(offset)) ? file.read(qint64(qMin(size, quint64(limit))))
                                                                         : QByteArray();
    };
    const QByteArray texts = contentOf(names, largestText);
    for (int i = 0; i < count; ++i) {
        const quint32 name = qFromLittleEndian<quint32>(sections.constData() + qsizetype(i) * entry);
        if (name < quint32(texts.size()) && qstrcmp(texts.constData() + name, ".upd_info") == 0)
            return plain(QString::fromUtf8(contentOf(i, 4096).constData()), 2000);
    }
    return {};
}

// Browsers write down where a download came from: either the address on the
// project's page, or the one that GitHub sends them on to.
QString AppImage::sourceOf(const QString &address, const QString &fileName) {
    static const QRegularExpression page("^/([A-Za-z0-9_-][A-Za-z0-9._-]*/[A-Za-z0-9_-][A-Za-z0-9._-]*)/releases/(?:latest/)?download/(?:.*/)?([^/]+)$");
    static const QRegularExpression storage("^/github-production-release-asset[^/]*/(\\d+)/");
    static const QRegularExpression named("filename=\"?([^\";]+)");
    const QUrl url(address);
    if (url.scheme() != "https")
        return {};
    if (url.host() == "github.com") {
        const auto match = page.match(url.path());
        return match.hasMatch() ? "repos/" + match.captured(1) + '|' + plain(match.captured(2)) : QString();
    }
    if (!url.host().endsWith(".githubusercontent.com"))
        return {};
    const auto match = storage.match(url.path());
    if (!match.hasMatch())
        return {};
    const QUrlQuery query(url);
    QString disposition;
    for (const char *key : {"rscd", "response-content-disposition"})
        if (disposition.isEmpty())
            disposition = QUrl::fromPercentEncoding(query.queryItemValue(key, QUrl::FullyEncoded).replace('+', ' ').toUtf8());
    const QString name = named.match(disposition).captured(1).trimmed();
    return "repositories/" + match.captured(1) + '|' + plain(name.isEmpty() ? fileName : name);
}

// Only releases, which nobody but the maker can add to. Elsewhere in a project
// there can be files of others, such as those in a comment or a fork.
QString AppImage::originOf(const QString &address) {
    static const QRegularExpression release("^/([A-Za-z0-9_][A-Za-z0-9._-]*)/[^/]+/releases/(?:latest/)?download/.");
    static const QRegularExpression gitlab("^/([A-Za-z0-9_][A-Za-z0-9._-]*)/(?:(?!-/)[^/]+/)+-/releases/[^/]+/downloads/.");
    static const QRegularExpression sourceforge("^/projects?/([A-Za-z0-9][A-Za-z0-9._-]*)/.");
    static const QRegularExpression storage("^/github-production-release-asset[^/]*/(\\d+)/");
    const QUrl url(address);
    const QString host = url.host();
    if (url.scheme() != "https")
        return host;
    const auto with = [&](const QString &site, const QRegularExpression &path, const QString &between = "/") {
        const auto match = path.match(url.path());
        return match.hasMatch() ? site + between + match.captured(1) : host;
    };
    if (host == "github.com" || host == "codeberg.org")
        return with(host, release);
    if (host == "gitlab.com")
        return with(host, gitlab);
    if (host == "sourceforge.net" || host.endsWith(".sourceforge.net"))
        return with("sourceforge.net", sourceforge);
    if (host.endsWith(".githubusercontent.com"))
        return with("github.com", storage, ", project ");
    return host;
}

AppImage AppImage::read(const QString &path, const QString &unsquashfs, const QString &chosen) {
    AppImage app;
    const QFileInfo info(path);
    app.path = info.absoluteFilePath();
    app.size = info.size();
    app.name = nameFromFile(path);
    const QString address = addressOf(path);
    app.origin = originOf(address);
    app.source = sourceOf(address, info.fileName());

    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly)) {
        app.problem = NotFound;
        return app;
    }
    const QByteArray first = file.peek(16);
    if (archive::isArchive(first)) {
        AppImage found = archive::read(path, chosen);
        found.origin = app.origin;
        found.source = app.source;
        return found;
    }
    if (first.startsWith("!<arch>\ndebian") || first.startsWith("\xed\xab\xee\xdb")) {
        app.problem = SystemPackage;
        return app;
    }
    const Program program = readProgram(file);
    if (!program.valid) {
        app.problem = NotAnApp;
        return app;
    }
    if (!runsHere(program.machine)) {
        app.problem = OtherProcessor;
        return app;
    }
    file.seek(0);
    app.needsOldFuse = file.read(qMin(program.end, qint64(8 * 1024 * 1024))).contains("libfuse.so.2");
    file.seek(program.end);
    const QByteArray start = file.read(4);
    file.close();
    if (start != "hsqs")
        return app;

    const QTemporaryDir folder;
    const QString inside = folder.filePath("app");
    app.toolMissing = !unpack(unsquashfs, app.path, program.end, inside, {"*.desktop", ".DirIcon", "*.png", "*.svg"});
    const QDir top(inside);
    // Either may be a link to a file deeper inside, which is fetched then.
    const auto follow = [&](QString name, qint64 limit) {
        for (int step = 0; step < 5; ++step) {
            const QFileInfo found(top.filePath(name));
            if (!found.isSymLink())
                return contents(inside, found.filePath(), limit);
            name = top.relativeFilePath(QDir::cleanPath(found.symLinkTarget()));
            if (name.startsWith(".."))
                break;
            unpack(unsquashfs, app.path, program.end, inside, {name});
        }
        return QByteArray();
    };
    const QStringList entries = top.entryList({"*.desktop"}, QDir::Files | QDir::System);
    if (!entries.isEmpty()) {
        const QByteArray entry = follow(entries.first(), largestText);
        app.described = !entry.isEmpty();
        describe(app, QString::fromUtf8(entry));
    }
    app.icon = follow(".DirIcon", largestIcon);
    app.iconSuffix = kindOf(app.icon);
    for (const QString &other : top.entryList({"*.svg", "*.png"}, QDir::Files)) {
        if (!app.iconSuffix.isEmpty())
            break;
        app.icon = contents(inside, top.filePath(other), largestIcon);
        app.iconSuffix = kindOf(app.icon);
    }
    // The one in front is often small, with larger ones deeper inside.
    if (widthOf(app.icon) < 256 && !app.iconName.isEmpty()) {
        const QString sizes = "usr/share/icons/hicolor";
        unpack(unsquashfs, app.path, program.end, inside,
               {sizes + "/*/apps/" + app.iconName + ".png", sizes + "/*/apps/" + app.iconName + ".svg"});
        for (const QString &size : QDir(top.filePath(sizes)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            for (const char *suffix : {".png", ".svg"}) {
                const QByteArray icon = follow(sizes + '/' + size + "/apps/" + app.iconName + suffix, largestIcon);
                if (widthOf(icon) > widthOf(app.icon))
                    app.icon = icon;
            }
        }
        app.iconSuffix = kindOf(app.icon);
    }
    if (app.iconSuffix.isEmpty())
        app.icon.clear();
    return app;
}
