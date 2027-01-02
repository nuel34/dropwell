#include <QBuffer>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QProcess>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <QtTest>

#include "leftovers.h"
#include "needs.h"
#include "archive.h"
#include "backend.h"
#include "parts.h"
#include "theme.h"
#include "translator.h"
#include "updates.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// The start of a program for this computer that holds nothing else, marked as
// an AppImage is.
QByteArray program(const QByteArray &update = {}) {
    QFile self("/proc/self/exe");
    if (!self.open(QIODevice::ReadOnly))
        return {};
    QByteArray head = self.read(64);
    head.replace(8, 3, "AI\x02");
    head.replace(40, 8, QByteArray(8, 0));
    head[40] = 64; // the table of sections would follow, with none in it
    head.replace(60, 2, QByteArray(2, 0));
    if (update.isEmpty())
        return head;
    // Three sections: none, the names, and where updates are.
    const QByteArray names("\0.names\0.upd_info\0", 18);
    const auto section = [](quint32 name, quint64 offset, quint64 size) {
        QByteArray entry(64, 0);
        qToLittleEndian(name, entry.data());
        qToLittleEndian(offset, entry.data() + 24);
        qToLittleEndian(size, entry.data() + 32);
        return entry;
    };
    const QByteArray info = update + QByteArray(8, 0);
    qToLittleEndian<quint64>(64 + names.size() + info.size(), head.data() + 40);
    qToLittleEndian<quint16>(64, head.data() + 58);
    qToLittleEndian<quint16>(3, head.data() + 60);
    qToLittleEndian<quint16>(1, head.data() + 62);
    return head + names + info + section(0, 0, 0) + section(1, 64, names.size())
        + section(8, 64 + names.size(), info.size());
}

QString appImage(const QTemporaryDir &dir, const QString &name, const QByteArray &more = {}, const QString &icon = {},
                 const QString &way = {}, const QByteArray &update = {}, const QByteArray &version = "1.2.3") {
    const QString inside = dir.filePath("inside"), packed = dir.filePath("packed");
    QDir(inside).removeRecursively();
    QFile::remove(packed);
    QDir().mkpath(inside + "/usr/share");
    write(inside + "/usr/share/notes.desktop", "[Desktop Entry]\nType=Application\nName=Field Notes\n"
                                               "Exec=AppRun --no-sandbox $(touch\\ x) %U\nIcon=notes\n"
                                               "Categories=Office;\nX-AppImage-Version=" + version + "\n" + more
                                               + "[Desktop Action new]\nName=Wrong\n");
    write(inside + "/usr/share/notes.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\">"
                                           "<circle cx=\"5\" cy=\"5\" r=\"5\" fill=\"#3a7\"/></svg>");
    QFile::link("usr/share/notes.desktop", inside + "/notes.desktop");
    QFile::link(icon.isEmpty() ? "usr/share/notes.svg" : icon, inside + "/.DirIcon");
    if (!way.isEmpty())
        QFile::link(way, inside + "/way.svg");
    if (QFileInfo::exists(dir.filePath("extra")))
        QProcess::execute("cp", {"-r", dir.filePath("extra/."), inside});
    QProcess pack;
    pack.start("mksquashfs", {inside, packed, "-quiet", "-no-progress"});
    if (!pack.waitForFinished() || pack.exitCode() != 0)
        qFatal("mksquashfs is needed for the tests");
    QFile file(packed);
    if (!file.open(QIODevice::ReadOnly) || !write(dir.filePath(name), program(update) + file.readAll()))
        return {};
    return dir.filePath(name);
}

// The trash of a test, never the user's.
class OwnData {
public:
    explicit OwnData(const QString &folder) : m_before(qgetenv("XDG_DATA_HOME")) { qputenv("XDG_DATA_HOME", folder.toUtf8()); }
    ~OwnData() { m_before.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", m_before); }

private:
    QByteArray m_before;
};

// Packs files, by path, into a .tar.gz. Those that start as a program does are
// made executable.
QString pack(const QTemporaryDir &dir, const QString &name, const QMap<QString, QByteArray> &files) {
    const QString inside = dir.filePath("pack");
    QDir(inside).removeRecursively();
    for (auto it = files.begin(); it != files.end(); ++it) {
        const QString path = inside + '/' + it.key();
        QDir().mkpath(QFileInfo(path).path());
        write(path, it.value());
        if (it->startsWith("\x7f" "ELF") || it->startsWith("#!"))
            QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner);
    }
    if (QProcess::execute("tar", {"-czf", dir.filePath(name), "-C", inside, "."}) != 0)
        qFatal("tar is needed for the tests");
    return dir.filePath(name);
}

// A zip as made on Linux, without packing its files smaller.
QString zipped(const QTemporaryDir &dir, const QString &name, const QMap<QString, QByteArray> &files) {
    const auto two = [](quint32 value) { return QByteArray(1, char(value)) + char(value >> 8); };
    const auto four = [&](quint32 value) { return two(value & 0xffff) + two(value >> 16); };
    QByteArray body, list;
    for (auto it = files.begin(); it != files.end(); ++it) {
        quint32 sum = ~0u;
        for (const char c : it.value()) {
            sum ^= quint8(c);
            for (int i = 0; i < 8; ++i)
                sum = (sum >> 1) ^ (sum & 1 ? 0xEDB88320u : 0);
        }
        const bool starts = it->startsWith("\x7f" "ELF") || it->startsWith("#!");
        const quint32 mode = it->startsWith("link:") ? 0120777 : starts ? 0100755 : 0100644;
        const QByteArray content = it->startsWith("link:") ? it->mid(5) : it.value(), path = it.key().toUtf8();
        if (it->startsWith("link:")) {
            sum = ~0u;
            for (const char c : content) {
                sum ^= quint8(c);
                for (int i = 0; i < 8; ++i)
                    sum = (sum >> 1) ^ (sum & 1 ? 0xEDB88320u : 0);
            }
        }
        const QByteArray common = two(0) + two(0) + two(0) + two(0x5a21) + four(~sum) + four(quint32(content.size()))
            + four(quint32(content.size())) + two(quint32(path.size())) + two(0);
        list += "PK\x01\x02" + two(0x031e) + two(10) + common + two(0) + two(0) + two(0) + four(mode << 16)
            + four(quint32(body.size())) + path;
        body += "PK\x03\x04" + two(10) + common + path + content;
    }
    const quint32 count = quint32(files.size());
    write(dir.filePath(name), body + list + "PK\x05\x06" + four(0) + two(count) + two(count) + four(quint32(list.size()))
                                  + four(quint32(body.size())) + two(0));
    return dir.filePath(name);
}

// A program that asks for these libraries, laid out as simply as can be.
QByteArray needing(const QStringList &libraries) {
    QByteArray file = program(), texts(1, 0), dynamic;
    file.resize(64);
    const auto put = [](QByteArray &data, qsizetype at, quint64 value, int size) {
        for (int i = 0; i < size; ++i)
            data[at + i] = char(value >> (8 * i));
    };
    const auto pair = [&](quint64 tag, quint64 value) {
        QByteArray both(16, 0);
        put(both, 0, tag, 8);
        put(both, 8, value, 8);
        dynamic += both;
    };
    for (const QString &library : libraries) {
        pair(1, quint64(texts.size()));
        texts += library.toUtf8() + '\0';
    }
    constexpr quint64 start = 64 + 2 * 56, base = 0x400000;
    const quint64 length = quint64(dynamic.size()) + 48;
    pair(5, base + start + length);
    pair(10, quint64(texts.size()));
    pair(0, 0);
    put(file, 4, 2, 1);
    put(file, 5, 1, 1);
    put(file, 32, 64, 8);
    put(file, 54, 56, 2);
    put(file, 56, 2, 2);
    const auto segment = [&](quint32 kind, quint64 at, quint64 size) {
        QByteArray header(56, 0);
        put(header, 0, kind, 4);
        put(header, 8, at, 8);
        put(header, 16, base + at, 8);
        put(header, 32, size, 8);
        file += header;
    };
    segment(1, 0, start + length + quint64(texts.size()));
    segment(2, start, length);
    return file + dynamic + texts;
}

QByteArray png(int width) {
    QByteArray data;
    QBuffer buffer(&data);
    QImage image(width, width, QImage::Format_RGB32);
    image.fill(Qt::blue);
    image.save(&buffer, "PNG");
    return data;
}

QByteArray bytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A web server for the pages in `pages`, which writes down what was asked.
class Server : public QTcpServer {
public:
    Server() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                const QByteArray request = socket->property("got").toByteArray() + socket->readAll();
                socket->setProperty("got", request);
                if (!request.contains("\r\n\r\n"))
                    return;
                const QString path = QString::fromUtf8(request.split(' ').value(1));
                asked << path;
                QByteArray body = pages.value(path), status = pages.contains(path) ? "200 OK" : "404 Not Found";
                static const QRegularExpression range("\r\nRange: bytes=(\\d+)-(\\d+)", QRegularExpression::CaseInsensitiveOption);
                if (const auto part = range.match(QString::fromLatin1(request)); ranges && part.hasMatch()) {
                    const qint64 start = part.captured(1).toLongLong(), end = part.captured(2).toLongLong();
                    status = "206 Partial Content\r\nContent-Range: bytes " + part.captured(1).toLatin1() + '-'
                        + part.captured(2).toLatin1() + '/' + QByteArray::number(body.size());
                    body = body.mid(start, end - start + 1);
                }
                sent += body.size();
                socket->write("HTTP/1.1 " + status
                              + QByteArray("\r\nConnection: close\r\nContent-Length: ") + QByteArray::number(body.size())
                              + "\r\n\r\n" + (path == stopsHalfway ? body.left(body.size() / 2) : body));
                if (path != stopsHalfway)
                    socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });
    }
    QString address() const { return "http://127.0.0.1:" + QString::number(serverPort()); }

    QMap<QString, QByteArray> pages;
    QStringList asked;
    bool ranges = false;
    QString stopsHalfway; // a page of which the rest never comes
    qint64 sent = 0;
};

// Takes the web pages that would open in the browser.
class Browser : public QObject {
    Q_OBJECT
public:
    Browser() { QDesktopServices::setUrlHandler("https", this, "open"); }
    ~Browser() override { QDesktopServices::unsetUrlHandler("https"); }
    Q_INVOKABLE void open(const QUrl &url) { opened << url.toString(); }
    QStringList opened;
};

QByteArray controlFile(const QByteArray &app, const QByteArray &url) {
    return "zsync: 0.6.2\nFilename: x\nBlocksize: 2048\nLength: " + QByteArray::number(app.size()) + "\nURL: " + url
        + "\nSHA-1: " + QCryptographicHash::hash(app, QCryptographicHash::Sha1).toHex() + "\n\n"
        + QByteArray(100000, 'x');
}

// What zsyncmake writes, by the description of its format.
QByteArray fullControlFile(const QByteArray &app, const QByteArray &url, int size, int inRow, int shortSize, int longSize) {
    QByteArray text = controlFile(app, url);
    text.truncate(text.indexOf("\n\n"));
    text.replace("Blocksize: 2048", "Blocksize: " + QByteArray::number(size) + "\nHash-Lengths: " + QByteArray::number(inRow)
                 + ',' + QByteArray::number(shortSize) + ',' + QByteArray::number(longSize));
    text += "\n\n";
    for (qsizetype start = 0; start < app.size(); start += size) {
        QByteArray block = app.mid(start, size);
        block.append(size - block.size(), 0);
        quint16 sums[2] = {0, 0};
        for (int i = 0; i < size; ++i) {
            sums[0] += uchar(block[i]);
            sums[1] += quint16((size - i) * uchar(block[i]));
        }
        const char sum4[] = {char(sums[0] >> 8), char(sums[0]), char(sums[1] >> 8), char(sums[1])};
        const QByteArray sum(sum4, 4);
        text += sum.right(shortSize) + QCryptographicHash::hash(block, QCryptographicHash::Md4).left(longSize);
    }
    return text;
}

QByteArray noise(qsizetype size, quint32 seed) {
    QByteArray data(size, 0);
    QRandomGenerator random(seed);
    for (char &c : data)
        c = char(random.generate());
    return data;
}

void drag(QQuickWindow *window, QPoint from, QPoint to) {
    QTest::mousePress(window, Qt::LeftButton, {}, from);
    for (int step = 1; step <= 10; ++step)
        QTest::mouseMove(window, from + (to - from) * step / 10, 10);
    QTest::mouseRelease(window, Qt::LeftButton, {}, to, 10);
}

QPoint middle(QQuickItem *item) {
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

} // namespace

class DropwellTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void readsAnAppWithoutRunningIt() {
        QTemporaryDir dir;
        const QString path = appImage(dir, "Notes-1.2.3-x86_64.AppImage");
        const AppImage app = AppImage::read(path);
        QCOMPARE(app.problem, AppImage::None);
        QCOMPARE(app.name, QString("Field Notes"));
        QCOMPARE(app.version, QString("1.2.3"));
        QCOMPARE(app.arguments, QStringList({"--no-sandbox", "%U"}));
        QCOMPARE(app.iconSuffix, QString("svg"));
        QVERIFY(app.icon.contains("<svg"));
        QVERIFY(!app.needsOldFuse);
        QVERIFY(!app.toolMissing);
    }

    void readsRealApps() {
        // Files of real apps, which the workflow downloads: "file=name" each.
        const QStringList files = qEnvironmentVariable("DROPWELL_REAL_APPS").split(' ', Qt::SkipEmptyParts);
        if (files.isEmpty())
            QSKIP("DROPWELL_REAL_APPS names no files");
        for (const QString &file : files) {
            const AppImage app = AppImage::read(file.section('=', 0, 0));
            qInfo() << app.name << app.version << app.iconSuffix << app.icon.size() << app.needsOldFuse << app.arguments;
            QCOMPARE(app.problem, AppImage::None);
            QCOMPARE(app.name, file.section('=', 1));
            QVERIFY(!app.icon.isEmpty());
            qInfo() << "width" << QImage::fromData(app.icon).width();
        }
    }

    void neverReadsOutsideTheApp() {
        // The icon leads through a linked folder to a picture of the user's.
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("private"));
        QVERIFY(write(dir.filePath("private/secret.svg"), "<svg>secret</svg>"));
        for (const QString &target : {dir.filePath("private/secret.svg"), QString("way.svg/secret.svg")}) {
            const QString path = appImage(dir, "bad.AppImage", {}, target, dir.filePath("private"));
            const AppImage app = AppImage::read(path);
            QCOMPARE(app.name, QString("Field Notes"));
            QVERIFY(!app.icon.contains("secret"));
        }
    }

    void picksTheSharpestPicture() {
        QTemporaryDir dir;
        const auto picture = [&](int width) {
            QImage image(width, width, QImage::Format_RGB32);
            image.fill(Qt::red);
            return image;
        };
        // appImage() starts by emptying its folder, except for what is in extra/.
        for (const int width : {128, 512}) {
            const QString folder = dir.filePath(QString("extra/usr/share/icons/hicolor/%1x%1/apps").arg(width));
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(picture(width).save(folder + "/notes.png"));
        }
        QVERIFY(picture(32).save(dir.filePath("extra/small.png")));
        const AppImage app = AppImage::read(appImage(dir, "Notes.AppImage", {}, "small.png"));
        QCOMPARE(app.iconSuffix, QString("png"));
        QCOMPARE(QImage::fromData(app.icon).width(), 512);
    }

    void refusesWhatIsNoApp() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("a.AppImage"), "#!/bin/sh\necho no\n"));
        QCOMPARE(AppImage::read(dir.filePath("a.AppImage")).problem, AppImage::NotAnApp);
        QCOMPARE(AppImage::read(dir.filePath("missing")).problem, AppImage::NotFound);
        QByteArray other = program();
        other[18] = 8; // a MIPS processor
        QVERIFY(write(dir.filePath("b.AppImage"), other));
        QCOMPARE(AppImage::read(dir.filePath("b.AppImage")).problem, AppImage::OtherProcessor);
    }

    void usesTheFileNameWithoutTheTool() {
        QTemporaryDir dir;
        const AppImage app = AppImage::read(appImage(dir, "Notes-1.2.3-x86_64.AppImage"), "/nowhere/unsquashfs");
        QCOMPARE(app.name, QString("Notes"));
        QVERIFY(app.toolMissing);
    }

    void installsAndReplaces() {
        QTemporaryDir dir;
        const Library library(dir.filePath("My \"$Apps\" 100%"), dir.filePath("data"));
        const QString path = appImage(dir, "Notes.AppImage");
        AppImage app = AppImage::read(path);
        QCOMPARE(library.install(app, true), QString());
        QVERIFY(library.has(app));
        QVERIFY(QFile::exists(path));
        const auto entries = library.entries();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().name, QString("Field Notes"));
        QVERIFY(QFileInfo(entries.first().file).isExecutable());
        QVERIFY(QFile::exists(entries.first().icon));
        const QString desktop = dir.filePath("data/applications/dropwell-field-notes.desktop");
        QProcess check;
        check.start("desktop-file-validate", {desktop});
        QVERIFY(check.waitForFinished());
        QCOMPARE(check.readAllStandardOutput(), QByteArray());

        app.version = "2.0";
        app.needsOldFuse = true;
        QCOMPARE(library.install(app, false), QString());
        QCOMPARE(library.entries().size(), 1);
        QCOMPARE(library.entries().first().version, QString("2.0"));
        QFile file(desktop);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("Exec=env APPIMAGE_EXTRACT_AND_RUN=1 "));
        QCOMPARE(QDir(library.folder()).entryList(QDir::Files | QDir::Hidden).size(), 1);
    }

    void remembersWhereAndWhen() {
        QTemporaryDir dir;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        AppImage app = AppImage::read(appImage(dir, "Notes.AppImage"));
        app.origin = "notes.example";
        QCOMPARE(library.install(app, true), QString());
        Library::Entry entry = library.entries().first();
        QCOMPARE(entry.origin, QString("notes.example"));
        QVERIFY(qAbs(entry.installed.secsTo(QDateTime::currentDateTime())) < 60);
        QVERIFY(!entry.updated.isValid());
        QCOMPARE(library.install(app, true), QString());
        QVERIFY(library.entries().first().updated.isValid());
        QCOMPARE(library.entries().first().installed, entry.installed);
    }

    void knowsWhichVersionIsNewer() {
        QVERIFY(Updates::isOlderOrSame("v1.2", "1.2.0"));
        QVERIFY(Updates::isOlderOrSame("1.9", "1.10"));
        QVERIFY(!Updates::isOlderOrSame("1.10", "1.9"));
        // Names that say nothing about order.
        QVERIFY(!Updates::isOlderOrSame("continuous", "1.9"));
        QVERIFY(!Updates::isOlderOrSame("1.9", "3f2a99c"));
    }

    void knowsTheProjectOfADownload() {
        const auto source = [](const char *url) { return AppImage::sourceOf(url, "saved.tar.gz"); };
        QCOMPARE(source("https://github.com/maker/fox/releases/download/v1.0/fox-1.0.tar.gz"), QString("repos/maker/fox|fox-1.0.tar.gz"));
        QCOMPARE(source("https://github.com/maker/fox/releases/latest/download/fox.tar.gz"), QString("repos/maker/fox|fox.tar.gz"));
        QCOMPARE(source("https://release-assets.githubusercontent.com/github-production-release-asset/5788/45ac-74?sp=r&rscd=attachment%3B+filename%3Dfox-1.0.tar.gz&x=1"),
                 QString("repositories/5788|fox-1.0.tar.gz"));
        QCOMPARE(source("https://release-assets.githubusercontent.com/github-production-release-asset/5788/45ac-74"), QString("repositories/5788|saved.tar.gz"));
        for (const char *url : {"", "http://github.com/maker/fox/releases/download/v1/f.tar.gz", "https://github.com/maker/fox/archive/v1.tar.gz",
                                "https://github.com.evil.net/maker/fox/releases/download/v1/f.tar.gz", "https://github.com/../user/releases/download/v1/f",
                                "https://evilgithubusercontent.com/github-production-release-asset/5/4"})
            QCOMPARE(source(url), QString());
    }

    void updatesFromTheProject() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const auto make = [&](const QByteArray &version) {
            return pack(dir, "fox-" + version + ".tar.gz", {{"fox/fox", program()}, {"fox/data", version},
                {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=" + version + "\n"}});
        };
        AppImage app = AppImage::read(make("1.9"));
        app.source = "repos/maker/fox|fox-1.9.tar.gz";
        QCOMPARE(library.install(app, true), QString());
        QCOMPARE(library.entries().first().source, app.source);
        QCOMPARE(library.entries().first().sum.size(), 64);
        const QByteArray newer = bytes(make("1.10"));
        const auto announce = [&](const QByteArray &digest, const QByteArray &name = "fox-1.10.tar.gz") {
            server.pages["/repos/maker/fox/releases/latest"] = "{\"tag_name\":\"v1.10\",\"assets\":[{\"name\":\"fox-1.10-arm64.tar.gz\"},{\"name\":\""
                + name + "\",\"size\":" + QByteArray::number(newer.size()) + ",\"digest\":\"" + digest
                + "\",\"browser_download_url\":\"" + server.address().toUtf8() + "/dl/fox\"}]}";
        };
        const QByteArray sum = "sha256:" + QCryptographicHash::hash(newer, QCryptographicHash::Sha256).toHex();
        Updates updates(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        // Without a checksum, or a file of the same kind, there is nothing to offer.
        for (const auto &[digest, name] : {std::pair<QByteArray, QByteArray>{"", "fox-1.10.tar.gz"}, {sum, "fox-1.10-musl.tar.gz"}}) {
            announce(digest, name);
            const auto count = server.asked.size();
            updates.check(true);
            QTRY_COMPARE(server.asked.size(), count + 1);
            QTest::qWait(150);
            QVERIFY(updates.found().isEmpty());
        }
        announce(sum);
        updates.check(true);
        QTRY_COMPARE(updates.found().size(), 1);

        // A damaged download changes nothing.
        QByteArray damaged = newer;
        damaged[newer.size() / 2] = char(damaged[newer.size() / 2] ^ 1);
        server.pages["/dl/fox"] = damaged;
        updates.update("fox");
        QTRY_COMPARE(updates.problems().size(), 1);
        QCOMPARE(library.entries().first().version, QString("1.9"));

        server.pages["/dl/fox"] = newer;
        QSignalSpy installed(&updates, &Updates::installed);
        updates.update("fox");
        QTRY_COMPARE(installed.count(), 1);
        QCOMPARE(library.entries().size(), 1);
        QCOMPARE(library.entries().first().version, QString("1.10"));
        QCOMPARE(library.entries().first().source, app.source); // for the next time
        QCOMPARE("sha256:" + library.entries().first().sum, sum);
        QCOMPARE(bytes(dir.filePath("Applications/Fox/data")), QByteArray("1.10"));
        QCOMPARE(library.previous("fox").version, QString("1.9"));
        updates.check(true);
        QTest::qWait(300);
        QVERIFY(updates.found().isEmpty());
    }

    void updatesFromTheMaker() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        Server server;
        server.ranges = true;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const auto make = [&](const QByteArray &version, const QByteArray &commit) {
            return pack(dir, "coder-" + version + ".tar.gz", {{"Coder/coder", program()}, {"Coder/resources/app/product.json",
                "{\"nameLong\":\"Coder\",\"applicationName\":\"coder\",\"version\":\"" + version + "\",\"quality\":\"stable\",\"commit\":\""
                + commit + "\",\"updateUrl\":\"" + server.address().toUtf8() + "\"}"}});
        };
        QCOMPARE(library.install(AppImage::read(make("1.5", "aaa")), true), QString());
        const QByteArray newer = bytes(make("1.6", "bbb"));
        const QString kind = QSysInfo::currentCpuArchitecture() == "arm64" ? "linux-arm64" : "linux-x64";
        const QString place = "/api/update/" + kind + "/stable/";
        Updates updates(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        server.pages[place + "aaa"] = ""; // the newest already
        updates.check(true);
        QTRY_COMPARE(server.asked.size(), 1);
        QTest::qWait(150);
        QVERIFY(updates.found().isEmpty());

        server.pages[place + "aaa"] = "{\"url\":\"" + server.address().toUtf8() + "/dl/coder.tar.gz\",\"productVersion\":\"1.6\",\"sha256hash\":\""
            + QCryptographicHash::hash(newer, QCryptographicHash::Sha256).toHex() + "\"}";
        server.pages["/dl/coder.tar.gz"] = newer;
        updates.check(true);
        QTRY_COMPARE(updates.found().size(), 1);
        QCOMPARE(updates.found().value("coder").toMap().value("version").toString(), QString("1.6"));
        QSignalSpy installed(&updates, &Updates::installed);
        updates.update("coder");
        QTRY_COMPARE(installed.count(), 1);
        QCOMPARE(library.entries().size(), 1);
        QCOMPARE(library.entries().first().version, QString("1.6"));
        QVERIFY(updates.found().isEmpty());
    }

    void findsAndInstallsAnUpdate() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QByteArray address = "gh-releases-zsync|maker|notes|latest|Notes-*.AppImage.zsync";
        const QByteArray newer = bytes(appImage(dir, "new", {}, {}, {}, address, "1.10"));
        const QString old = appImage(dir, "old", {}, {}, {}, address, "1.9");
        QCOMPARE(AppImage::updateAddress(old), QString::fromLatin1(address));
        QCOMPARE(library.install(AppImage::read(old), true), QString());
        const QString file = library.entries().first().file;

        server.pages["/repos/maker/notes/releases/latest"] = QString(R"({"tag_name":"v1.10","assets":[
            {"name":"other.zsync","browser_download_url":"%1/no"},
            {"name":"Notes-1.10.AppImage.zsync","browser_download_url":"%1/dl/Notes.zsync"}]})").arg(server.address()).toUtf8();
        server.pages["/dl/Notes.zsync"] = controlFile(newer, "Notes.AppImage");
        server.pages["/dl/Notes.AppImage"] = newer;
        const auto make = [&] {
            return std::make_unique<Updates>(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        };
        auto updates = make();
        updates->check();
        QTRY_COMPARE(updates->found().size(), 1);
        QCOMPARE(updates->found().value("field-notes").toMap().value("version").toString(), QString("v1.10"));
        QCOMPARE(server.asked.size(), 2);

        // Within a day it is remembered, not asked for again.
        updates = make();
        updates->check();
        QTRY_COMPARE(updates->found().size(), 1);
        QCOMPARE(server.asked.size(), 2);

        // A damaged download changes nothing.
        const QByteArray before = bytes(file);
        server.pages["/dl/Notes.AppImage"][newer.size() - 1] = char(newer.back() ^ 1);
        updates->update("field-notes");
        QTRY_COMPARE(updates->problems().size(), 1);
        QCOMPARE(bytes(file), before);
        // Nor does one that is longer than announced.
        server.pages["/dl/Notes.AppImage"] = newer + "more";
        updates->update("field-notes");
        QVERIFY(updates->problems().isEmpty());
        QTRY_COMPARE(updates->problems().size(), 1);
        QCOMPARE(bytes(file), before);

        server.pages["/dl/Notes.AppImage"] = newer;
        QSignalSpy installed(updates.get(), &Updates::installed);
        updates->update("field-notes");
        QTRY_COMPARE(installed.count(), 1);
        QCOMPARE(bytes(file), newer);
        QCOMPARE(library.entries().size(), 1);
        QCOMPARE(library.entries().first().version, QString("1.10"));
        QVERIFY(updates->found().isEmpty());
        QCOMPARE(QDir(library.folder()).entryList(QDir::Files | QDir::Hidden).size(), 1);

        // Up to date now, also when asked again.
        updates->check(true);
        QTRY_COMPARE(server.asked.count("/dl/Notes.zsync"), 2);
        QTest::qWait(200);
        QVERIFY(updates->found().isEmpty());

        // Switched off, it asks nobody.
        const auto count = server.asked.size();
        updates->setEnabled(false);
        updates->check(true);
        QTest::qWait(200);
        QCOMPARE(server.asked.size(), count);
    }

    void tellsAboutANewDropwell() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString page = "/repos/nuel34/dropwell/releases/latest";
        const auto make = [&](const QString &version) {
            auto updates = std::make_unique<Updates>(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
            updates->setOwnVersion(version);
            return updates;
        };
        // No answer isn't remembered, so the next look asks again.
        auto updates = make("0.9.0");
        updates->check();
        QTRY_COMPARE(server.asked.size(), 1);
        QTest::qWait(150);
        QCOMPARE(updates->newDropwell(), QString());

        server.pages[page] = R"({"tag_name":"v0.10.0"})";
        updates->check();
        QTRY_COMPARE(updates->newDropwell(), QString("0.10.0"));
        QCOMPARE(server.asked.size(), 2);
        // Within a day it is remembered, and gone once Dropwell is updated.
        updates = make("0.9.0");
        updates->check();
        QCOMPARE(updates->newDropwell(), QString("0.10.0"));
        updates->setEnabled(false);
        QCOMPARE(updates->newDropwell(), QString());
        updates->check(true);
        QTest::qWait(150);
        QCOMPARE(server.asked.size(), 2);
        make("0.9.0")->setEnabled(true);
        for (const char *version : {"0.10.0", "0.11.0"}) {
            updates = make(version);
            updates->check();
            QCOMPARE(updates->newDropwell(), QString());
        }

    }

    void asksAgainAfterAnAnswerWithoutAVersion() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString page = "/repos/nuel34/dropwell/releases/latest";
        Updates updates(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        updates.setOwnVersion("0.9.0");
        int count = 0;
        for (const char *answer : {"", "<html>", "{}", R"({"tag_name":"v9.0 <b>call us</b>"})", R"({"tag_name":"v9.0\n"})"}) {
            server.pages[page] = answer;
            ++count;
            updates.check();
            QTRY_COMPARE(server.asked.size(), count);
            QTest::qWait(100);
            QCOMPARE(updates.newDropwell(), QString());
        }
        server.pages[page] = R"({"tag_name":"v0.10.0"})";
        updates.check();
        QTRY_COMPARE(updates.newDropwell(), QString("0.10.0"));
        // What is known stays when a later answer is of no use.
        server.pages[page] = "<html>";
        updates.check(true);
        QTRY_COMPARE(server.asked.size(), count + 2);
        QTest::qWait(100);
        QCOMPARE(updates.newDropwell(), QString("0.10.0"));
    }

    void asksForANewDropwellOneAtATime() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString page = "/repos/nuel34/dropwell/releases/latest";
        server.pages[page] = R"({"tag_name":"v0.10.0"})";
        Updates updates(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        updates.setOwnVersion("0.9.0");
        // Switched off, an answer under way is of no interest.
        updates.check(true);
        updates.setEnabled(false);
        QTest::qWait(200);
        QVERIFY(!QSettings(dir.filePath("conf"), QSettings::IniFormat).contains("dropwell/version"));

        server.asked.clear();
        server.stopsHalfway = page;
        updates.setEnabled(true); // asks
        QTRY_COMPARE(server.asked.size(), 1);
        updates.check(true);
        QTest::qWait(150);
        QCOMPARE(server.asked.size(), 1);
        // Off and on again doesn't wait for the one that was given up.
        updates.setEnabled(false);
        server.stopsHalfway.clear();
        updates.setEnabled(true);
        QTRY_COMPARE(updates.newDropwell(), QString("0.10.0"));
        QCOMPARE(server.asked.size(), 2);
    }

    void updatesARealApp_data() {
        QTest::addColumn<bool>("almostNew");
        QTest::newRow("from an older version") << false;
        // Nearly all of it is here, so the real server is asked for pieces.
        QTest::newRow("from nearly the same") << true;
    }

    void updatesARealApp() {
        QFETCH(bool, almostNew);
        // An old version and the newest one: "old=new".
        const QString real = qEnvironmentVariable("DROPWELL_LIVE_APP");
        if (real.isEmpty())
            QSKIP("DROPWELL_LIVE_APP names no files");
        QTemporaryDir dir;
        const QByteArray newest = bytes(real.section('=', 1));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        QString old = real.section('=', 0, 0);
        if (almostNew) {
            old = dir.filePath("almost");
            QVERIFY(write(old, newest.left(5'000'000) + noise(100'000, 1) + newest.mid(5'050'000)));
        }
        QCOMPARE(library.install(AppImage::read(old), true), QString());
        const Library::Entry entry = library.entries().first();
        qInfo() << AppImage::updateAddress(entry.file);
        Updates updates(library, dir.filePath("conf"));
        updates.check(true);
        QTRY_COMPARE_WITH_TIMEOUT(updates.found().size(), 1, 30000);
        updates.prepare(entry.id);
        QTRY_VERIFY_WITH_TIMEOUT(updates.found().value(entry.id).toMap().value("prepared").toBool(), 30000);
        qInfo() << updates.found();
        if (almostNew)
            QVERIFY(updates.found().value(entry.id).toMap().contains("part"));
        QSignalSpy installed(&updates, &Updates::installed);
        updates.update(entry.id);
        QTRY_COMPARE_WITH_TIMEOUT(installed.count(), 1, 60000);
        QVERIFY(bytes(entry.file) == newest);
    }

    void rebuildsAFileFromAnother_data() {
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QByteArray>("after");
        QTest::addColumn<qint64>("most");
        const QByteArray a = noise(200000, 1), b = noise(150001, 2), c = noise(3000, 3), zeros(300000, 0);
        QTest::newRow("same") << a << a << qint64(0);
        QTest::newRow("shifted") << a + b << c + a + c + b << qint64(3 * 2048 + 2 * 3000 + 8192);
        QTest::newRow("shorter") << a + c + b << a + b << qint64(3 * 2048);
        QTest::newRow("swapped") << a + b << b + a << qint64(4 * 2048);
        QTest::newRow("zeros") << zeros << zeros + a + zeros << qint64(a.size() + 3 * 2048);
        QTest::newRow("nothing alike") << a << b << qint64(b.size());
        QTest::newRow("from nothing") << QByteArray() << c << qint64(c.size());
        QTest::newRow("tiny") << QByteArray("abc") << QByteArray("abc") << qint64(0);
    }

    void rebuildsAFileFromAnother() {
        QFETCH(QByteArray, before);
        QFETCH(QByteArray, after);
        QFETCH(qint64, most);
        const int kinds[][3] = {{2, 2, 5}, {1, 4, 16}, {2, 3, 4}, {1, 3, 8}};
        for (const auto &kind : kinds) {
            const auto control = delta::Control::read(fullControlFile(after, "x", 2048, kind[0], kind[1], kind[2]));
            QVERIFY(control);
            const delta::Plan plan = delta::compare(*control, before);
            QVERIFY2(plan.toFetch <= most, qPrintable(QString::number(plan.toFetch)));
            QTemporaryDir dir;
            QFile file(dir.filePath("new"));
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(delta::copyKnown(plan, before, file));
            for (const delta::Range &range : plan.missing) {
                QVERIFY(file.seek(range.start));
                file.write(after.mid(range.start, range.end - range.start));
            }
            file.close();
            QVERIFY(bytes(file.fileName()) == after);
        }
    }

    void refusesBrokenControlFiles() {
        const QByteArray good = fullControlFile(noise(10000, 1), "x", 2048, 2, 2, 5);
        QVERIFY(delta::Control::read(good));
        QVERIFY(!delta::Control::read(good.chopped(1)));
        QVERIFY(!delta::Control::read(good + 'x'));
        QVERIFY(!delta::Control::read("zsync: 1\n"));
        for (const auto &[from, to] : {std::pair<QByteArray, QByteArray>{"Blocksize: 2048", "Blocksize: 0"},
                                       {"Length: 10000", "Length: 99999999999999"}, {"2,2,5", "2,0,5"}, {"2,2,5", "2,2,99"}})
            QVERIFY(!delta::Control::read(QByteArray(good).replace(from, to)));
    }

    void comparesALargeFileQuickly() {
        const QByteArray before = noise(100'000'000, 1);
        const QByteArray after = before.left(30'000'000) + noise(5'000'000, 2) + before.mid(33'333'333);
        const auto control = delta::Control::read(fullControlFile(after, "x", 4096, 2, 3, 5));
        QElapsedTimer timer;
        timer.start();
        const delta::Plan plan = delta::compare(*control, before);
        qInfo() << timer.elapsed() << "ms, to fetch" << plan.toFetch;
        QVERIFY(plan.toFetch < 5'100'000);
        QVERIFY(timer.elapsed() < 20000);
    }

    void fetchesOnlyWhatIsNew() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QByteArray address = "zsync|" + server.address().toUtf8() + "/a.zsync";
        // What follows the packed files is ignored, so it can stand for an app.
        const QByteArray large = noise(3'000'000, 1), fresh = noise(200'000, 2);
        const QByteArray newer = bytes(appImage(dir, "new", {}, {}, {}, address, "2.0")) + large.left(1'000'000) + fresh
            + large.mid(1'000'000);
        const QString old = appImage(dir, "old", {}, {}, {}, address);
        QVERIFY(write(old, bytes(old) + large));
        QCOMPARE(library.install(AppImage::read(old), true), QString());
        const QString file = library.entries().first().file;
        const QByteArray before = bytes(file);
        server.pages["/a.zsync"] = fullControlFile(newer, "a.AppImage", 2048, 2, 2, 5);
        server.pages["/a.AppImage"] = newer;

        // A server that can't send parts: nothing is fetched unasked.
        Updates updates(library, dir.filePath("conf"), "unsquashfs", {}, true);
        updates.check(true);
        QTRY_COMPARE(updates.found().size(), 1);
        updates.prepare("field-notes");
        QTRY_VERIFY(updates.found().value("field-notes").toMap().value("prepared").toBool());
        QVERIFY(updates.found().value("field-notes").toMap().contains("part"));
        updates.update("field-notes");
        QTRY_COMPARE(updates.problems().size(), 1);
        QVERIFY(!updates.found().value("field-notes").toMap().contains("part"));
        QCOMPARE(bytes(file), before);
        QCOMPARE(QDir(library.folder()).entryList(QDir::Files | QDir::Hidden).size(), 1);

        // One that can, without waiting for the sizes first.
        server.ranges = true;
        Updates again(library, dir.filePath("conf"), "unsquashfs", {}, true);
        again.check();
        QTRY_COMPARE(again.found().size(), 1);
        QSignalSpy installed(&again, &Updates::installed);
        server.sent = 0;
        again.update("field-notes");
        QTRY_COMPARE(installed.count(), 1);
        QVERIFY(bytes(file) == newer);
        QCOMPARE(library.entries().first().version, QString("2.0"));
        qInfo() << "sent" << server.sent << "of" << newer.size();
        QVERIFY(server.sent < 300'000);
    }

    void takesUpdatesOnlyOverSafeConnections() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString app = appImage(dir, "a", {}, {}, {}, "zsync|" + server.address().toUtf8() + "/a.zsync");
        QCOMPARE(library.install(AppImage::read(app), true), QString());
        server.pages["/a.zsync"] = controlFile("other", "a.AppImage");
        Updates strict(library, dir.filePath("conf"));
        strict.check(true);
        QTest::qWait(200);
        QVERIFY(server.asked.isEmpty());
        Updates loose(library, dir.filePath("conf"), "unsquashfs", {}, true);
        loose.check(true);
        QTRY_COMPARE(loose.found().size(), 1);
    }

    void cancelsADownload() {
        QTemporaryDir dir;
        Server server;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString app = appImage(dir, "a", {}, {}, {}, "zsync|" + server.address().toUtf8() + "/a.zsync");
        QCOMPARE(library.install(AppImage::read(app), true), QString());
        server.pages["/a.zsync"] = controlFile(QByteArray(50 * 1024 * 1024, 'y'), "a.AppImage");
        server.pages["/a.AppImage"] = QByteArray(50 * 1024 * 1024, 'y');
        server.stopsHalfway = "/a.AppImage";
        Updates updates(library, dir.filePath("conf"), "unsquashfs", {}, true);
        updates.check(true);
        QTRY_COMPARE(updates.found().size(), 1);
        updates.update("field-notes");
        QCOMPARE(updates.progress().size(), 1);
        QTRY_VERIFY(updates.progress().value("field-notes").toDouble() > 0);
        updates.cancel("field-notes");
        QVERIFY(updates.progress().isEmpty());
        QVERIFY(updates.problems().isEmpty());
        QTest::qWait(100);
        QVERIFY(updates.problems().isEmpty());
        QCOMPARE(updates.found().size(), 1);
        QCOMPARE(QDir(library.folder()).entryList(QDir::Files | QDir::Hidden).size(), 1);
    }

    void noticesWhenAnAppUpdatedItself() {
        QTemporaryDir dir;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        AppImage app = AppImage::read(appImage(dir, "Notes.AppImage"));
        app.origin = "notes.example";
        QCOMPARE(library.install(app, true), QString());
        const Library::Entry before = library.entries().first();
        QVERIFY(before.changed.isEmpty());

        // Half written at first, then whole.
        const QByteArray newer = bytes(appImage(dir, "new", {}, {}, {}, {}, "1.10"));
        QVERIFY(write(before.file, newer.left(100)));
        QVERIFY(!library.entries().first().changed.isEmpty());
        Backend backend(library);
        QTest::qWait(200);
        QCOMPARE(library.entries().first().version, QString("1.2.3"));
        QVERIFY(write(before.file, newer));
        backend.refresh();
        QTRY_COMPARE(backend.apps().first().toMap().value("version").toString(), QString("1.10"));

        const Library::Entry after = library.entries().first();
        QVERIFY(after.changed.isEmpty());
        QCOMPARE(after.name, before.name);
        QCOMPARE(after.origin, QString("notes.example"));
        QCOMPARE(after.installed, before.installed);
        QVERIFY(after.updated.isValid());
        QVERIFY(bytes(after.file) == newer);
    }

    void readsArchives_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QMap<QString, QByteArray>>("files");
        QTest::addColumn<int>("problem");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("program");
        QTest::addColumn<QString>("version");
        QTest::addColumn<int>("icon");
        using Files = QMap<QString, QByteArray>;
        const QByteArray elf = program();
        QTest::newRow("launcher file") << "pen-linux-x86_64.tar.gz" << Files{
            {"pen.app/bin/pen", elf}, {"pen.app/libexec/pen-editor", elf}, {"pen.app/lib/libpen.so.1", elf},
            {"pen.app/share/applications/dev.pen.desktop", "[Desktop Entry]\nName=Pen\nExec=pen --new %U\nIcon=pen\n"},
            {"pen.app/share/icons/hicolor/64x64/apps/pen.png", png(64)},
            {"pen.app/share/icons/hicolor/512x512/apps/pen.png", png(512)},
            {"pen.app/share/icons/hicolor/1024x1024/apps/other.png", png(1024)}} << 0 << "Pen" << "bin/pen" << "" << 512;
        QTest::newRow("like Firefox") << "fox-1.tar.gz" << Files{
            {"fox/fox", elf}, {"fox/fox-bin", elf}, {"fox/updater", elf}, {"fox/icons/updater.png", png(300)},
            {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=162.0.2\n[Gecko]\nName=No\n"},
            {"fox/browser/chrome/icons/default/default128.png", png(128)}} << 0 << "Fox" << "fox" << "162.0.2" << 128;
        QTest::newRow("like VS Code") << "coder-17.tar.gz" << Files{
            {"Coder-linux-x64/coder", elf}, {"Coder-linux-x64/bin/coder", "#!/bin/sh\n"}, {"Coder-linux-x64/crash", elf},
            {"Coder-linux-x64/resources/app/extensions/a/resources/app/product.json", "{}"},
            {"Coder-linux-x64/resources/app/product.json", R"({"nameLong":"Coder Studio","applicationName":"coder","version":"1.5"})"},
            {"Coder-linux-x64/resources/app/resources/linux/code.png", png(256)}} << 0 << "Coder Studio" << "coder" << "1.5" << 256;
        QTest::newRow("only programs") << "setup-linux-x64-7.6.0.tar.gz" << Files{
            {"Chatter/Chatter", elf}, {"Chatter/Updater", elf}, {"Chatter/Helpers/Helper", elf}} << 0 << "Chatter" << "Chatter" << "7.6.0" << 0;
        QTest::newRow("picture beside it") << "mix-4.5.0-linux-x64.tar.gz" << Files{
            {"mix-4.5.0-linux-x64/mix", elf}, {"mix-4.5.0-linux-x64/mix-thumbnailer", elf}, {"mix-4.5.0-linux-x64/mix.png", png(200)},
            {"mix-4.5.0-linux-x64/mix.desktop", "[Desktop Entry]\nName=Mix\nExec=mix %f\nIcon=mix\n"}}
            << 0 << "Mix" << "mix" << "4.5.0" << 200;
        QTest::newRow("no folder") << "tool-2.1.tar.gz" << Files{{"tool", elf}, {"README", "x"}} << 0 << "tool" << "tool" << "2.1" << 0;
        QTest::newRow("source code") << "hello-2.12.tar.gz" << Files{
            {"hello-2.12/configure", "#!/bin/sh\n"}, {"hello-2.12/hello.c", "int"}} << int(AppImage::SourceCode) << "" << "" << "" << 0;
        QTest::newRow("unclear") << "things.tar.gz" << Files{{"things/one", elf}, {"things/two", elf}} << int(AppImage::Unclear)
                                 << "" << "" << "" << 0;
        QTest::newRow("helpers beside it") << "wave-2.0.tar.gz" << Files{
            {"wave-linux/wavebox", elf}, {"wave-linux/chrome-sandbox", elf}, {"wave-linux/chrome_crashpad_handler", elf},
            {"wave-linux/uninstall.sh", "#!/bin/sh\n"}, {"wave-linux/notes.txt", "#!no"}} << 0 << "wave" << "wavebox" << "2.0" << 0;
        QTest::newRow("in bin") << "edit-3.1.tar.gz" << Files{{"edit/bin/edit", elf}, {"edit/bin/edit-tool", elf}, {"edit/README", "x"}}
                                << 0 << "edit" << "bin/edit" << "3.1" << 0;
        QTest::newRow("zip") << "chat-1.4.zip" << Files{{"chat/chat", elf}, {"chat/other", elf}, {"chat/chat.png", png(64)},
            {"chat/a [1].png", png(32)}} << 0 << "chat" << "chat" << "1.4" << 64;
        QTest::newRow("zip of documents") << "photos.zip" << Files{{"photos/a.png", png(9)}}
                                          << int(AppImage::NoProgram) << "" << "" << "" << 0;
        QTest::newRow("documents") << "photos.tar.gz" << Files{{"photos/a.png", png(9)}} << int(AppImage::NoProgram) << "" << "" << "" << 0;
        QTest::newRow("Arch package") << "a.pkg.tar.gz" << Files{{".PKGINFO", "x"}, {"usr/bin/a", elf}}
                                      << int(AppImage::SystemPackage) << "" << "" << "" << 0;
    }

    void readsArchives() {
        QFETCH(QString, file);
        QFETCH(int, problem);
        using Files = QMap<QString, QByteArray>;
        QFETCH(Files, files);
        QTemporaryDir dir;
        const AppImage app = AppImage::read(file.endsWith(".zip") ? zipped(dir, file, files) : pack(dir, file, files));
        QCOMPARE(int(app.problem), problem);
        if (problem != 0)
            return;
        QTEST(app.name, "name");
        QTEST(app.program, "program");
        QTEST(app.version, "version");
        QTEST(QImage::fromData(app.icon).width(), "icon");
    }

    // Small to download, but made to fill the disk as soon as it is looked at.
    void stopsUnpackingWhatIsFarTooMuch_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<int>("count");
        QTest::addColumn<int>("size");
        QTest::addColumn<int>("most");
        constexpr int mb = 1024 * 1024;
        QTest::newRow("a large file") << "fox.tar.gz" << 1 << 200 * mb << 10 * mb;
        QTest::newRow("a large file in a zip") << "fox.zip" << 1 << 40 * mb << 10 * mb;
        // It is looked at now and then, so some more gets through.
        QTest::newRow("many files") << "fox.tar.gz" << 60 << 7 * mb << 300 * mb;
    }

    void stopsUnpackingWhatIsFarTooMuch() {
        QFETCH(QString, file);
        QFETCH(int, count);
        QFETCH(int, size);
        QFETCH(int, most);
        QTemporaryDir dir, temporary;
        QMap<QString, QByteArray> files{{"fox/fox", program()}, {"fox/application.ini", "[App]\nName=Fox\nVersion=1.0\n"}};
        for (int i = 0; i < count; ++i)
            files.insert(QString("fox/share/apps/%1.png").arg(i), QByteArray(size, 0));
        const QString path = file.endsWith(".zip") ? zipped(dir, file, files) : pack(dir, file, files);

        const QByteArray before = qgetenv("TMPDIR");
        qputenv("TMPDIR", temporary.path().toUtf8());
        const auto back = qScopeGuard([&] { before.isNull() ? qunsetenv("TMPDIR") : qputenv("TMPDIR", before); });
        AppImage app;
        const std::unique_ptr<QThread> reading(QThread::create([&] { app = AppImage::read(path); }));
        reading->start();
        qint64 peak = 0;
        do {
            qint64 now = 0;
            QDirIterator it(temporary.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (it.hasNext())
                now += it.nextFileInfo().size();
            peak = qMax(peak, now);
        } while (!reading->wait(2));
        QVERIFY2(peak <= most, qPrintable(QString("It took %1 MB").arg(peak / 1024 / 1024)));
        // The app itself is still fine.
        QCOMPARE(int(app.problem), int(AppImage::None));
        QCOMPARE(app.program, QString("fox"));
        QVERIFY(QDir(temporary.path()).isEmpty());
    }

    void refusesAnEndlessList() {
        QTemporaryDir dir;
        const QString tar = dir.filePath("tar");
        QVERIFY(write(tar, "#!/bin/sh\ncase $1 in -t*) yes '-rw-r--r-- 0/0 1 2027-01-01 00:00 a/b';; esac\n"));
        QFile::setPermissions(tar, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QCOMPARE(archive::read(pack(dir, "fox.tar.gz", {{"fox/fox", program()}}), {}, tar).problem, AppImage::Unreadable);
        QVERIFY(write(tar, "#!/bin/sh\ncase $1 in -t*) yes | tr -d '\\n';; esac\n"));
        QCOMPARE(archive::read(dir.filePath("fox.tar.gz"), {}, tar).problem, AppImage::Unreadable);
    }

    void refusesABrokenArchive() {
        QTemporaryDir dir;
        const QByteArray whole = bytes(pack(dir, "a.tar.gz", {{"a/a", program() + noise(50000, 1)}}));
        QVERIFY(write(dir.filePath("half.tar.gz"), whole.left(whole.size() / 2)));
        QCOMPARE(AppImage::read(dir.filePath("half.tar.gz")).problem, AppImage::Unreadable);
    }

    void installsAnArchive() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const auto make = [&](const QByteArray &version) {
            return pack(dir, "fox.tar.gz", {{"fox/fox", program()}, {"fox/lib/data", version},
                {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=" + version + "\n"}});
        };
        QCOMPARE(library.install(AppImage::read(make("1.0")), true), QString());
        const Library::Entry entry = library.entries().first();
        const QString folder = dir.filePath("Applications/Fox");
        QCOMPARE(entry.folder, folder);
        QCOMPARE(entry.file, folder + "/fox");
        QVERIFY(entry.size > 0);
        QVERIFY(QFileInfo(entry.file).isExecutable());
        QCOMPARE(bytes(folder + "/lib/data"), QByteArray("1.0"));

        // It updates itself, as Firefox does.
        QVERIFY(write(folder + "/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=1.5\n"));
        QVERIFY(write(folder + "/fox", program() + "newer"));
        QVERIFY(!library.entries().first().changed.isEmpty());
        QVERIFY(library.readAgain("fox", "unsquashfs"));
        QCOMPARE(library.entries().first().version, QString("1.5"));
        QCOMPARE(library.entries().first().folder, folder);

        // The old version, with what the user kept in it, is in the trash.
        QVERIFY(write(folder + "/my notes", "mine"));
        QCOMPARE(library.install(AppImage::read(make("2.0")), true), QString());
        QCOMPARE(library.entries().size(), 1);
        QCOMPARE(library.entries().first().version, QString("2.0"));
        QCOMPARE(bytes(dir.filePath("Applications/.previous/fox/app/my notes")), QByteArray("mine"));
        QCOMPARE(QDir(library.folder()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"Fox"});

        // An entry that was tampered with can't send anything else to the trash.
        const QString path = dir.filePath("data/applications/dropwell-fox.desktop");
        const QByteArray good = bytes(path);
        QVERIFY(QDir().mkpath(dir.filePath("Documents")));
        for (const QString &other : {dir.filePath("Documents"), library.folder(), library.folder() + "/Fox/lib",
                                     library.folder() + "/../Documents"}) {
            QVERIFY(write(path, QByteArray(good).replace("X-Dropwell-Folder=" + folder.toUtf8(), "X-Dropwell-Folder=" + other.toUtf8())));
            QVERIFY(!library.remove("fox").isEmpty());
            QVERIFY(QFileInfo::exists(other));
        }
        QVERIFY(write(path, good));
        QCOMPARE(library.remove("fox"), QString());
        QVERIFY(!QFileInfo::exists(folder));
        QVERIFY(library.entries().isEmpty());
    }

    void passesOnWhatIsNoApp() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const QByteArray config = qgetenv("XDG_CONFIG_HOME");
        const auto putBack = qScopeGuard([&] {
            config.isNull() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", config);
        });
        qputenv("XDG_CONFIG_HOME", dir.filePath("config").toUtf8());
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString photos = pack(dir, "my photos.tar.gz", {{"my photos/a.png", png(9)}, {"my photos/b.png", png(9)}});

        // Unpacked beside it, under a name that is free, and without a folder
        // in a folder.
        QVERIFY(QDir().mkpath(dir.filePath("my photos")));
        const QString folder = handover::unpackBeside(photos);
        QCOMPARE(folder, dir.filePath("my photos 2"));
        QVERIFY(QFileInfo::exists(folder + "/a.png"));
        QVERIFY(QDir(dir.filePath("my photos")).removeRecursively());
        QCOMPARE(handover::unpackBeside(photos), dir.filePath("my photos"));
        QVERIFY(QFileInfo::exists(dir.filePath("my photos/a.png")));
        QVERIFY(QFileInfo::exists(photos));

        // With another program: the one that was the default comes first.
        QVERIFY(QDir().mkpath(dir.filePath("data/applications")));
        QVERIFY(write(dir.filePath("data/applications/mimeinfo.cache"),
                      "[MIME Cache]\napplication/x-compressed-tar=dropwell.desktop;other.desktop;\n"));
        QVERIFY(write(dir.filePath("open"), "#!/bin/sh\nprintf '%s|' \"$@\" > '" + dir.filePath("opened").toUtf8() + "'\n"));
        QFile::setPermissions(dir.filePath("open"), QFile::ReadOwner | QFile::ExeOwner);
        QVERIFY(write(dir.filePath("data/applications/other.desktop"), "[Desktop Entry]\nName=Other\nExec=/bin/false %U\n"));
        QCOMPARE(handover::programFor(photos).name, QString("Other"));
        QVERIFY(write(dir.filePath("data/applications/boxes.desktop"), "[Desktop Entry]\nName=Boxes\nExec=\""
                          + dir.filePath("open").toUtf8() + "\" --new %U %i\n[Desktop Action x]\nExec=no\n"));
        QVERIFY(QDir().mkpath(dir.filePath("config/dropwell")));
        QVERIFY(write(dir.filePath("config/dropwell/previous-apps"), "application/x-compressed-tar=boxes.desktop\n"));

        Backend backend(library);
        backend.read(QUrl::fromLocalFile(photos));
        QTRY_COMPARE(backend.state(), QString("failed"));
        QVERIFY(backend.otherArchive());
        QCOMPARE(backend.error(), QString("There is no app in this archive."));
        QCOMPARE(backend.otherProgram(), QString("Boxes"));
        QSignalSpy passed(&backend, &Backend::passedOn);
        backend.passOn();
        QCOMPARE(passed.count(), 1);
        QTRY_COMPARE(bytes(dir.filePath("opened")), "--new|" + photos.toUtf8() + '|');

        // What isn't an archive has nowhere to go.
        backend.read(QUrl::fromLocalFile(dir.filePath("open")));
        QTRY_COMPARE(backend.state(), QString("failed"));
        QVERIFY(!backend.otherArchive());
    }

    void letsTheProgramBeChosen() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString file = zipped(dir, "things-1.2.zip", {{"things/one", program()}, {"things/two", program()},
            {"things/two.png", png(48)}, {"things/uninstall", program()}, {"things/lib/data", "x"}});
        Backend backend(library);
        backend.read(QUrl::fromLocalFile(file));
        QTRY_COMPARE(backend.state(), QString("choosing"));
        QCOMPARE(backend.choices(), QStringList({"one", "two"}));
        QVERIFY(backend.otherArchive()); // it can still be unpacked instead
        backend.choose(7);
        QCOMPARE(backend.state(), QString("choosing"));
        backend.choose(1);
        QTRY_COMPARE(backend.state(), QString("ready"));
        QVERIFY(backend.choices().isEmpty());
        QCOMPARE(backend.app().value("name").toString(), QString("things"));
        QVERIFY(!backend.app().value("icon").toString().isEmpty());
        backend.install();
        QTRY_COMPARE(backend.state(), QString("done"));
        const Library::Entry entry = library.entries().first();
        QCOMPARE(entry.file, dir.filePath("Applications/things/two"));
        QCOMPARE(bytes(dir.filePath("Applications/things/lib/data")), QByteArray("x"));

        // The choice is remembered when the app updates itself.
        QVERIFY(write(entry.file, program() + "newer"));
        QVERIFY(!library.entries().first().changed.isEmpty());
        QVERIFY(library.readAgain(entry.id, "unsquashfs"));
        QCOMPARE(library.entries().first().file, entry.file);
        // Only what is in the archive can be chosen.
        QCOMPARE(AppImage::read(file, "unsquashfs", "../../sh").problem, AppImage::Unclear);
    }

    void keepsZipsInsideTheirFolder() {
        QTemporaryDir dir;
        const QString out = dir.filePath("a/b/out");
        QVERIFY(QDir().mkpath(out) && QDir().mkpath(dir.filePath("goal")));
        archive::unpack(zipped(dir, "bad.zip", {{"app/app", program()}, {"../../escaped", "x"},
            {"app/way", "link:" + dir.filePath("goal").toUtf8()}, {"app/way/through", "x"}}), out);
        QVERIFY(QFileInfo::exists(out + "/app/app"));
        QVERIFY(!QFileInfo::exists(dir.filePath("a/escaped")) && !QFileInfo::exists(dir.filePath("escaped")));
        QVERIFY(QDir(dir.filePath("goal")).isEmpty());
        QVERIFY(write(dir.filePath("half.zip"), bytes(dir.filePath("bad.zip")).left(60)));
        QCOMPARE(AppImage::read(dir.filePath("half.zip")).problem, AppImage::Unreadable);
        QCOMPARE(archive::read(dir.filePath("bad.zip"), {}, "tar", "/no/unzip").problem, AppImage::NoUnzip);
    }

    void tellsWhichLibrariesAreMissing() {
        QTemporaryDir dir;
        const QString app = dir.filePath("app"), lists = dir.filePath("ldconfig");
        QVERIFY(QDir().mkpath(app + "/lib"));
        const QByteArray kind = QSysInfo::currentCpuArchitecture() == "x86_64" ? "libc6,x86-64" : "libc6,AArch64";
        QVERIFY(write(lists, "#!/bin/sh\nprintf '1 libs\\n\\tlibc.so.6 (" + kind + ") => /lib/libc.so.6\\n"
                                 "\\tlibold.so.1 (libc6) => /lib32/libold.so.1\\n'\n"));
        QFile::setPermissions(lists, QFile::ReadOwner | QFile::ExeOwner);
        QVERIFY(write(app + "/app", needing({"libc.so.6", "libown.so.2", "libgone.so.3"})));
        QVERIFY(write(app + "/lib/libown.so.2", needing({"libc.so.6", "libdeeper.so.4", "libown.so.2"})));
        QCOMPARE(needs::of(app + "/app"), QStringList({"libc.so.6", "libown.so.2", "libgone.so.3"}));
        QCOMPARE(needs::missing(app + "/app", app, lists), QStringList({"libgone.so.3", "libdeeper.so.4"}));
        if (QSysInfo::currentCpuArchitecture() == "x86_64") {
            QVERIFY(write(app + "/app", needing({"libold.so.1"})));
            QCOMPARE(needs::missing(app + "/app", app, lists), QStringList({"libold.so.1"}));
        }
        // Broken files and systems that don't say are no reason to warn.
        const QByteArray whole = needing({"libgone.so.3"});
        for (qsizetype size = 0; size < whole.size(); size += 7) {
            QVERIFY(write(app + "/half", whole.left(size)));
            needs::of(app + "/half");
        }
        QCOMPARE(needs::missing(app + "/app", app, "/bin/false"), QStringList());
        // This test itself runs, so nothing it needs is missing.
        QCOMPARE(needs::missing(QCoreApplication::applicationFilePath(), app), QStringList());
    }

    void findsOnlyWhatBelongsToAnApp() {
        QTemporaryDir dir;
        const QString home = dir.path();
        leftovers::Places places;
        places.home = home;
        places.folders = QStringList{home + "/.config", home + "/.local/share", home + "/.cache"};
        places.programs = QStringList{home + "/usr/bin"};
        places.entries = QStringList{home + "/usr/share/applications"};
        for (const char *folder : {".config/Chatter", ".config/chatter-beta", ".config/Chat", ".config/applications", ".config/data", ".config/fonts",
                                   ".local/share/ChatterDesktop", ".local/share/org.chatter.chatter_app", ".local/share/org.other.thing",
                                   ".local/share/applications", ".cache/chatter", ".cache/fontconfig", ".chatter-files", ".ssh", "Documents/Chatter",
                                   "usr/bin", "usr/share/applications", "elsewhere"})
            QVERIFY(QDir().mkpath(home + '/' + folder));
        QVERIFY(QFile::link(home + "/elsewhere", home + "/.local/share/chatter"));
        const QStringList own{home + "/.config/Chatter", home + "/.local/share/ChatterDesktop", home + "/.local/share/org.chatter.chatter_app",
                              home + "/.cache/chatter"};
        const leftovers::App chatter{"Chatter", "/x/Chatter.AppImage", "", ""};
        QCOMPARE(leftovers::of(chatter, places).size(), own.size());
        for (const QString &folder : own)
            QVERIFY2(leftovers::of(chatter, places).contains(folder), qPrintable(folder));
        // Names that many share, or that say nothing.
        for (const char *name : {"Applications", "Data", "Fonts", "fontconfig", "App", "a", "", "..", ".", "/", "ssh", "Desktop"})
            QCOMPARE(leftovers::of({name, QString("/x/") + name, "", name}, places), QStringList());

        // The folder in the home folder that VS Code names.
        const QString app = home + "/Applications/Chatter", product = app + "/resources/app/product.json";
        QVERIFY(QDir().mkpath(app + "/resources/app"));
        const auto naming = [](const QByteArray &name) { return "{\"dataFolderName\":\"" + name + "\"}"; };
        QVERIFY(write(product, naming(".chatter-files")));
        QCOMPARE(leftovers::of({"Chatter", app + "/x", app, ""}, places).size(), own.size() + 1);
        for (const char *name : {".ssh", "Documents", "../..", ".config", ".local/share", ".", ""}) {
            QVERIFY(write(product, naming(name)));
            QCOMPARE(leftovers::of({"Chatter", app + "/x", app, ""}, places).size(), own.size());
        }

        // The system's own copy uses the same folders.
        QVERIFY(write(home + "/usr/share/applications/chat.desktop", "[Desktop Entry]\nName=chatter\nExec=c\n"));
        QCOMPARE(leftovers::of(chatter, places), QStringList());
        QVERIFY(QFile::remove(home + "/usr/share/applications/chat.desktop"));
        QVERIFY(write(home + "/usr/bin/Chatter.AppImage", "x"));
        QCOMPARE(leftovers::of(chatter, places), QStringList());
    }

    void removesLeftoversOnlyWhenAsked() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const QByteArray config = qgetenv("XDG_CONFIG_HOME");
        const auto putBack = qScopeGuard([&] {
            config.isNull() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", config);
        });
        qputenv("XDG_CONFIG_HOME", dir.filePath("config").toUtf8());
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString file = pack(dir, "Dwtestling.tar.gz", {{"Dwtestling/dwtestling", program()}});
        const QString kept = dir.filePath("config/dwtestling");
        QVERIFY(QDir().mkpath(kept) && write(kept + "/settings", QByteArray(5000, 'x')));
        Backend backend(library);
        for (const bool also : {false, true}) {
            QCOMPARE(library.install(AppImage::read(file), true), QString());
            backend.findLeftovers("dwtestling");
            QTRY_COMPARE(backend.leftovers().value("folders").toStringList(), QStringList{kept});
            // An answer about one app is not one about another.
            QCOMPARE(library.install(AppImage::read(pack(dir, "Second.tar.gz", {{"Second/second", program()}})), true), QString());
            backend.remove("second", false);
            QVERIFY(QFileInfo::exists(kept));
            backend.findLeftovers("dwtestling");
            QTRY_VERIFY(!backend.leftovers().isEmpty());
            backend.remove("dwtestling", also);
            QCOMPARE(QFileInfo::exists(kept), !also);
            QVERIFY(backend.leftovers().isEmpty());
        }
    }

    void warnsWhenItComesFromElsewhere() {
        QVERIFY(Library::sameSite("dl.example.com", "www.example.com"));
        QVERIFY(Library::sameSite("github.com", "release-assets.githubusercontent.com"));
        QVERIFY(!Library::sameSite("example.com", "example.com.evil.net"));
        QVERIFY(!Library::sameSite("one.co.uk", "two.co.uk"));
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        AppImage app = AppImage::read(pack(dir, "Fox.tar.gz", {{"Fox/fox", program()}}));
        app.origin = "dl.fox.example";
        QCOMPARE(library.otherOrigin(app), QString());
        QCOMPARE(library.install(app, true), QString());
        app.origin = "www.fox.example";
        QCOMPARE(library.otherOrigin(app), QString());
        for (const char *origin : {"fox-download.test", ""}) {
            app.origin = origin;
            QCOMPARE(library.otherOrigin(app), QString("dl.fox.example"));
        }
    }

    void tellsMakersApartOnASharedSite() {
        const auto origin = [](const char *url) { return AppImage::originOf(url); };
        QCOMPARE(origin("https://github.com/maker/fox/releases/download/v1/Fox.tar.gz"), QString("github.com/maker"));
        QCOMPARE(origin("https://github.com/maker/fox/releases/latest/download/Fox.tar.gz"), QString("github.com/maker"));
        QCOMPARE(origin("https://release-assets.githubusercontent.com/github-production-release-asset/5788/45ac-74?sp=r"),
                 QString("github.com, project 5788"));
        QCOMPARE(origin("https://gitlab.com/maker/group/fox/-/releases/v1/downloads/Fox.tar.gz"), QString("gitlab.com/maker"));
        QCOMPARE(origin("https://downloads.sourceforge.net/project/fox/Fox.tar.gz"), QString("sourceforge.net/fox"));
        QCOMPARE(origin("https://sourceforge.net/projects/fox/files/Fox.tar.gz/download"), QString("sourceforge.net/fox"));
        QCOMPARE(origin("https://dl.fox.example/Fox.tar.gz"), QString("dl.fox.example"));
        QCOMPARE(origin(""), QString());
        // Others can put files at these addresses, in a fork or a comment.
        QCOMPARE(origin("https://github.com/maker/fox/raw/0123abcd/Fox.tar.gz"), QString("github.com"));
        QCOMPARE(origin("https://github.com/maker/fox/files/12/Fox.tar.gz"), QString("github.com"));
        QCOMPARE(origin("https://github.com/../maker/releases/download/v1/Fox"), QString("github.com"));
        QCOMPARE(origin("http://github.com/maker/fox/releases/download/v1/Fox.tar.gz"), QString("github.com"));
        QCOMPARE(origin("https://gitlab.com/maker/fox/-/raw/x/-/releases/v1/downloads/Fox.tar.gz"), QString("gitlab.com"));

        QVERIFY(Library::sameMaker("github.com/maker", "github.com/Maker"));
        QVERIFY(!Library::sameMaker("github.com/maker", "github.com/evil"));
        QVERIFY(!Library::sameMaker("github.com", "github.com"));
        QVERIFY(!Library::sameMaker("github.com, project 1", "github.com, project 2"));
        QVERIFY(!Library::sameMaker("raw.githubusercontent.com", "github.com"));
        QVERIFY(!Library::sameMaker("maker.github.io", "evil.github.io"));
        QVERIFY(!Library::sameMaker("s3.amazonaws.com", "s3.amazonaws.com"));
        QVERIFY(!Library::sameMaker("dl.google.com", "drive.google.com"));
        QVERIFY(Library::sameMaker("maker.github.io", "maker.github.io"));
        QVERIFY(Library::sameMaker("dl.fox.example", "www.fox.example"));

        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        AppImage app = AppImage::read(pack(dir, "Fox.tar.gz", {{"Fox/fox", program()}}));
        const auto from = [&](const char *origin, const char *source) {
            app.origin = origin;
            app.source = source;
            return library.otherOrigin(app);
        };
        // As an older Dropwell wrote it down.
        from("github.com", "repos/maker/fox|Fox.tar.gz");
        QCOMPARE(library.install(app, true), QString());
        QCOMPARE(from("github.com/maker", "repos/maker/fox|Fox-2.tar.gz"), QString());
        QCOMPARE(from("github.com/maker", "repos/maker/other|Fox.tar.gz"), QString());
        QCOMPARE(from("github.com/evil", "repos/evil/fox|Fox.tar.gz"), QString("github.com/maker"));
        QCOMPARE(from("github.com", ""), QString("github.com/maker"));
        // After an update the address can be written in the other way.
        from("github.com/maker", "repositories/5788|Fox.tar.gz");
        QCOMPARE(library.install(app, true), QString());
        QCOMPARE(from("github.com, project 5788", "repositories/5788|Fox.tar.gz"), QString());
        QCOMPARE(from("github.com, project 66", "repositories/66|Fox.tar.gz"), QString("github.com/maker"));
    }

    void keepsNoSecondCopyOfTheSameVersion() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const auto make = [&](const QByteArray &version) {
            return pack(dir, "fox-" + version + ".tar.gz", {{"fox/fox", program()},
                {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=" + version + "\n"}});
        };
        for (const auto &files : {QStringList{make("1.0"), make("2.0")},
                                  QStringList{appImage(dir, "a", {}, {}, {}, {}, "1.0"), appImage(dir, "b", {}, {}, {}, {}, "2.0")}}) {
            const AppImage one = AppImage::read(files.at(0)), two = AppImage::read(files.at(1));
            const QString id = Library::idFor(one.name);
            for (int i = 0; i < 2; ++i) {
                QCOMPARE(library.install(one, true), QString());
                QVERIFY(!library.previous(id).there);
            }
            // Nor does it push out the version that is kept.
            for (int i = 0; i < 2; ++i) {
                QCOMPARE(library.install(two, true), QString());
                QCOMPARE(library.previous(id).version, QString("1.0"));
            }
            QCOMPARE(library.goBack(id), QString());
            QCOMPARE(library.previous(id).version, QString("2.0"));
        }
    }

    void installsSeveralAtOnce() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        AppImage had = AppImage::read(pack(dir, "Old.tar.gz", {{"Old/old", program()}}));
        had.origin = "old.example";
        QCOMPARE(library.install(had, true), QString());
        QVERIFY(write(dir.filePath("words.txt"), "words"));
        const QStringList paths{pack(dir, "One.tar.gz", {{"One/one", program()}}), pack(dir, "Two.tar.gz", {{"Two/two", program()}}),
                                dir.filePath("words.txt"), pack(dir, "One-again.tar.gz", {{"One/one", program()}}),
                                dir.filePath("Old.tar.gz"), pack(dir, "Three.tar.gz", {{"Three/three", program()}})};
        QList<QUrl> urls;
        for (const QString &path : paths)
            urls << QUrl::fromLocalFile(path);
        urls << urls.first(); // the same file twice is one
        Backend backend(library);
        const auto column = [&](const char *key) {
            QVariantList values;
            for (const QVariant &app : backend.several())
                values << app.toMap().value(key);
            return values;
        };
        backend.readAll(urls);
        QTRY_COMPARE(backend.state(), QString("several"));
        QCOMPARE(backend.several().size(), 6);
        QCOMPARE(column("ok"), (QVariantList{true, true, false, false, true, true}));
        // The one that is from elsewhere needs a yes of its own.
        QCOMPARE(column("careful").at(4), QVariant(true));
        QCOMPARE(column("chosen").at(4), QVariant(false));
        QVERIFY(!backend.several().at(2).toMap().value("note").toString().isEmpty());
        // What can't be installed can't be chosen either.
        backend.toggle(2);
        backend.toggle(99);
        QCOMPARE(column("chosen").at(2), QVariant(false));
        backend.toggle(5);
        QCOMPARE(column("chosen").at(5), QVariant(false));

        backend.installSeveral();
        backend.readAll(urls); // not in the middle of it
        QTRY_COMPARE(backend.state(), QString("finished"));
        QCOMPARE(column("done").mid(0, 3), (QVariantList{true, true, false}));
        QCOMPARE(column("done").mid(4), (QVariantList{false, false}));
        QVERIFY(QFileInfo::exists(dir.filePath("Applications/One")) && QFileInfo::exists(dir.filePath("Applications/Two")));
        QVERIFY(!QFileInfo::exists(dir.filePath("Applications/Three")));
        QVERIFY(!backend.downloads().isEmpty());
        backend.answerDownloads(true);
        QVERIFY(backend.downloads().isEmpty());
        QVERIFY(!QFileInfo::exists(paths.at(0)) && !QFileInfo::exists(paths.at(1)));
        for (const int kept : {2, 4, 5})
            QVERIFY(QFileInfo::exists(paths.at(kept)));

        // One file goes the usual way.
        backend.showApplications();
        backend.readAll({urls.at(5)});
        QTRY_COMPARE(backend.state(), QString("ready"));
    }

    void goesBackToTheOldVersion() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        QVERIFY(library.keepsOld());
        const auto make = [&](const QByteArray &version, int icon) {
            return pack(dir, "fox-" + version + ".tar.gz", {{"fox/fox", program()}, {"fox/lib/data", version}, {"fox/fox.png", png(icon)},
                {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=" + version + "\n"}});
        };
        const QString data = dir.filePath("Applications/Fox/lib/data"), icon = dir.filePath("data/dropwell/icons/fox.png");
        QCOMPARE(library.install(AppImage::read(make("1.0", 32)), true), QString());
        QVERIFY(!library.previous("fox").there);
        QVERIFY(!library.goBack("fox").isEmpty());
        QCOMPARE(library.install(AppImage::read(make("2.0", 64)), true), QString());
        QCOMPARE(library.previous("fox").version, QString("1.0"));
        QVERIFY(library.previous("fox").size > 0);

        // There and back again.
        for (const char *version : {"1.0", "2.0", "1.0"}) {
            QCOMPARE(library.goBack("fox"), QString());
            QCOMPARE(library.entries().size(), 1);
            QCOMPARE(library.entries().first().version, QString(version));
            QVERIFY(library.entries().first().changed.isEmpty());
            QCOMPARE(bytes(data), QByteArray(version));
            QCOMPARE(QImage(icon).width(), QByteArray(version) == "1.0" ? 32 : 64);
            QVERIFY(library.previous("fox").there);
        }
        // Only one is kept.
        QCOMPARE(library.install(AppImage::read(make("3.0", 32)), true), QString());
        QCOMPARE(library.previous("fox").version, QString("1.0"));

        // An entry that was tampered with moves nothing.
        const QString entry = dir.filePath("Applications/.previous/fox/entry");
        const QByteArray whole = bytes(entry);
        QVERIFY(write(entry, QByteArray(whole).replace(dir.filePath("Applications/Fox").toUtf8(), dir.filePath("elsewhere").toUtf8())));
        QVERIFY(!library.goBack("fox").isEmpty());
        QCOMPARE(bytes(data), QByteArray("3.0"));
        QVERIFY(!QFileInfo::exists(dir.filePath("elsewhere")));
        QVERIFY(write(entry, whole));

        library.setKeepsOld(false);
        QCOMPARE(library.install(AppImage::read(make("4.0", 32)), true), QString());
        QVERIFY(!library.previous("fox").there);
        QVERIFY(!QFileInfo::exists(dir.filePath("Applications/.previous")));
        // 2.0 had to go for 3.0, and now 1.0 and 3.0 themselves.
        QCOMPARE(bytes(dir.filePath("data/Trash/files/Fox/lib/data")), QByteArray("2.0"));
        QCOMPARE(QDir(dir.filePath("data/Trash/files")).entryList({"Fox*"}, QDir::Dirs).size(), 3);
        library.setKeepsOld(true);

        // From one file to a folder, and back.
        const QString single = appImage(dir, "Notes.AppImage", {}, {}, {}, {}, "1.0");
        QCOMPARE(library.install(AppImage::read(single), true), QString());
        const Library::Entry notes = library.entries().first();
        const QByteArray before = bytes(notes.file);
        AppImage changed = AppImage::read(make("5.0", 32));
        changed.name = notes.name;
        QCOMPARE(library.install(changed, true), QString());
        QVERIFY(!QFileInfo::exists(notes.file));
        QCOMPARE(library.goBack(notes.id), QString());
        QVERIFY(bytes(notes.file) == before);
        QVERIFY(QFileInfo(notes.file).isExecutable());
        QCOMPARE(library.previous(notes.id).version, QString("5.0"));
        QCOMPARE(library.remove(notes.id), QString());
        QCOMPARE(library.remove("fox"), QString());
        QCOMPARE(QDir(dir.filePath("Applications")).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList());
    }

    void opensLinksAndFiles() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QByteArray note = "#!/bin/sh\nprintf '%s|' \"$@\" > '" + dir.filePath("opened").toUtf8() + "'\n";
        const QByteArray product = "{\"nameLong\":\"Coder's Studio\",\"applicationName\":\"coder\",\"urlProtocol\":\"coder\"}";
        const QString coder = pack(dir, "coder.tar.gz", {{"Coder/coder", note}, {"Coder/resources/app/product.json", product}});
        QCOMPARE(library.install(AppImage::read(coder), true), QString());
        const Library::Entry entry = library.entries().first();
        QCOMPARE(library.entries().size(), 1); // the one for links isn't another app
        const QString starter = dir.filePath("data/dropwell/bin/") + entry.id;
        const QByteArray links = bytes(dir.filePath("data/applications/dropwell-" + entry.id + ".links.desktop"));
        QVERIFY(links.contains("\nExec=" + starter.toUtf8() + " --open-url %U\n"));
        QVERIFY(links.contains("\nMimeType=x-scheme-handler/coder;\n") && links.contains("\nNoDisplay=true\n"));
        QVERIFY(bytes(dir.filePath("data/applications/dropwell-" + entry.id + ".desktop")).contains("\nExec=" + starter.toUtf8() + " %F\n"));
        // The path has a space and a quote in it.
        QCOMPARE(QProcess::execute(starter, {"--open-url", "coder://a b"}), 0);
        QCOMPARE(bytes(dir.filePath("opened")), QByteArray("--open-url|coder://a b|"));
        QVERIFY(QFile::remove(dir.filePath("opened")));
        QVERIFY(library.open(entry.id));
        QTRY_COMPARE(bytes(dir.filePath("opened")), QByteArray("|"));
        QCOMPARE(library.remove(entry.id), QString());
        QVERIFY(!QFileInfo::exists(starter));
        QCOMPARE(QDir(dir.filePath("data/applications")).entryList({"dropwell-*"}), QStringList());

        // Without anything to quote, the program itself is named.
        QCOMPARE(library.install(AppImage::read(pack(dir, "fox.tar.gz", {{"fox/fox", program()}, {"fox/browser/x", "x"},
            {"fox/application.ini", "[App]\nName=Fox\nRemotingName=fox\nVersion=1\n"}})), true), QString());
        const QByteArray fox = bytes(dir.filePath("data/applications/dropwell-fox.desktop"));
        QVERIFY(fox.contains("\nExec=" + dir.filePath("Applications/Fox/fox").toUtf8() + " %u\n"));
        QVERIFY(fox.contains("x-scheme-handler/https;") && fox.contains("WebBrowser;"));
    }

    void showsAnAppOnlyOnce() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        QCOMPARE(library.install(AppImage::read(pack(dir, "chat.tar.gz", {{"Chat/Chat", program()}, {"Chat/Updater", program()}})),
                                 true), QString());
        const QString ours = dir.filePath("data/applications/dropwell-chat.desktop");
        const QString theirs = dir.filePath("data/applications/org.chat._1.desktop");
        const QString file = library.entries().first().file;
        Backend backend(library);
        QCOMPARE(backend.apps().first().toMap().value("icon").toString(), QString());

        // A shortcut of another name isn't the same thing.
        QVERIFY(write(theirs, "[Desktop Entry]\nName=Chat in secret\nExec=" + file.toUtf8() + " --secret\n"));
        library.hideTwins();
        QVERIFY(!bytes(ours).contains("NoDisplay"));

        // What Telegram does when it first starts.
        QVERIFY(QDir().mkpath(dir.filePath("data/icons/hicolor/256x256/apps")));
        QVERIFY(write(dir.filePath("data/icons/hicolor/256x256/apps/org.chat.png"), png(256)));
        QVERIFY(write(theirs, "[Desktop Entry]\nName=Chat\nExec=" + file.toUtf8()
                                  + " -- %U\nIcon=org.chat\n\n[Desktop Action quit]\nName=Quit\nExec=x\n"));
        QTRY_VERIFY(bytes(ours).contains("\nNoDisplay=true\n"));
        QTRY_VERIFY(backend.apps().first().toMap().value("icon").toString().endsWith("chat.png"));
        QCOMPARE(backend.apps().size(), 1);
        const QByteArray settled = bytes(ours);
        library.hideTwins();
        QCOMPARE(bytes(ours), settled);

        // Without the other one it is needed again.
        QVERIFY(QFile::rename(theirs, dir.filePath("away")));
        library.hideTwins();
        QVERIFY(!bytes(ours).contains("NoDisplay"));
        // One that starts it through a script.
        QVERIFY(write(theirs, "[Desktop Entry]\nName=Chat\nExec=/usr/bin/true %U\nTryExec=/usr/bin/true\n"));
        library.hideTwins();
        QVERIFY(!bytes(ours).contains("NoDisplay"));
        QVERIFY(write(theirs, "[Desktop Entry]\nName=Chat\nExec=/usr/bin/true %U\nTryExec=" + file.toUtf8() + "\n"));
        library.hideTwins();
        QVERIFY(bytes(ours).contains("\nNoDisplay=true\n"));

        QCOMPARE(library.remove("chat"), QString());
        QVERIFY(!QFileInfo::exists(ours));
        QVERIFY(!QFileInfo::exists(theirs));
    }

    void changesFromOneKindToTheOther() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString image = appImage(dir, "Notes.AppImage");
        const QString packed = pack(dir, "notes.tar.gz", {{"n/n", program()},
            {"n/n.desktop", "[Desktop Entry]\nName=Field Notes\nExec=n\n"}});
        for (const QString &path : {image, packed, image}) {
            QCOMPARE(library.install(AppImage::read(path), true), QString());
            QCOMPARE(library.entries().size(), 1);
            QCOMPARE(library.entries().first().folder.isEmpty(), path == image);
            QCOMPARE(QDir(library.folder()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), 1);
        }
    }

    void keepsArchivesInsideTheirFolder() {
        QTemporaryDir dir;
        const OwnData own(dir.filePath("data"));
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        const QString inside = dir.filePath("pack");
        pack(dir, "x.tar.gz", {{"a/a", program()}, {"a/b", program()}});
        // A file outside the folder, and one through a link that leads out.
        QCOMPARE(QProcess::execute("tar", {"-czPf", dir.filePath("bad.tar.gz"), "-C", inside, "a/a", "--transform",
                                           "s|a/b|../../../escaped|", "a/b"}), 0);
        QVERIFY(QFile::link(dir.path(), inside + "/a/way"));
        library.install(AppImage::read(dir.filePath("bad.tar.gz")), true);
        QVERIFY(!QFileInfo::exists(dir.filePath("escaped")));
        QVERIFY(!QFileInfo::exists(dir.filePath("../escaped")));
        QVERIFY(QDir(library.folder()).entryList(QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot).filter(".part").isEmpty());
        // The program itself may not be a link to one of the system's.
        QVERIFY(QFile::remove(inside + "/a/a") && QFile::remove(inside + "/a/b"));
        QVERIFY(QFile::link("/bin/sh", inside + "/a/a"));
        QCOMPARE(QProcess::execute("tar", {"-czf", dir.filePath("link.tar.gz"), "-C", inside, "a"}), 0);
        QCOMPARE(AppImage::read(dir.filePath("link.tar.gz")).problem, AppImage::NoProgram);
    }

    void installsRealArchives() {
        // "file=name=program=version", separated by semicolons.
        const QStringList apps = qEnvironmentVariable("DROPWELL_REAL_ARCHIVES").split(';', Qt::SkipEmptyParts);
        if (apps.isEmpty())
            QSKIP("DROPWELL_REAL_ARCHIVES names no files");
        for (const QString &one : apps) {
            const QStringList part = one.split('=');
            QTemporaryDir dir;
            const OwnData own(dir.filePath("data"));
            const Library library(dir.filePath("Applications"), dir.filePath("data"));
            QElapsedTimer timer;
            timer.start();
            const AppImage app = AppImage::read(part[0]);
            const qint64 read = timer.restart();
            QCOMPARE(app.problem, AppImage::None);
            QCOMPARE(library.install(app, true), QString());
            qInfo() << app.name << app.program << app.version << "picture" << app.iconSuffix << parts::widthOf(app.icon)
                    << app.arguments << app.windowClass << app.size / 1000000 << "MB, read" << read << "ms, installed" << timer.elapsed();
            QCOMPARE(app.name, part[1]);
            QCOMPARE(app.program, part[2]);
            if (!part.value(3).isEmpty())
                QCOMPARE(app.version, part[3]);
            QVERIFY(archive::isProgram(library.entries().first().file));
            QVERIFY(library.readAgain(Library::idFor(app.name), "unsquashfs"));
            QCOMPARE(library.remove(Library::idFor(app.name)), QString());
            QVERIFY(QDir(library.folder()).isEmpty());
        }
    }

    void leavesOtherFilesAlone() {
        QTemporaryDir dir;
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        QVERIFY(QDir(dir.path()).mkpath("Applications"));
        QVERIFY(write(dir.filePath("Applications/Field Notes.AppImage"), "mine"));
        QVERIFY(!library.install(AppImage::read(appImage(dir, "Notes.AppImage")), true).isEmpty());
        QCOMPARE(QFileInfo(dir.filePath("Applications/Field Notes.AppImage")).size(), 4);
        QVERIFY(library.entries().isEmpty());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        // Its own trash as well, never the user's.
        const QByteArray dataHome = qgetenv("XDG_DATA_HOME");
        const auto putBack = qScopeGuard([&] {
            dataHome.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", dataHome);
        });
        qputenv("XDG_DATA_HOME", dir.filePath("data").toUtf8());
        const Library library(dir.filePath("Applications"), dir.filePath("data"));
        Server server;
        const QByteArray address = "zsync|" + server.address().toUtf8() + "/a.zsync";
        const QByteArray newer = bytes(appImage(dir, "new", {}, {}, {}, address, "2.0"));
        server.pages["/a.zsync"] = controlFile(newer, "a.AppImage");
        server.pages["/a.AppImage"] = newer;
        const QString path = appImage(dir, "Notes.AppImage", {}, {}, {}, address);
        Backend backend(library);
        server.pages["/repos/nuel34/dropwell/releases/latest"] = R"({"tag_name":"v2.0.0"})";
        Updates updates(library, dir.filePath("conf"), "unsquashfs", server.address(), true);
        updates.setOwnVersion("1.0.0");
        connect(&backend, &Backend::removing, &updates, &Updates::forget);
        connect(&updates, &Updates::installed, &backend, &Backend::refresh);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("updates", &updates);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // A newer Dropwell shows, also before there are apps.
        QTRY_VERIFY(item(window->contentItem(), "newDropwell")->isVisible());
        QVERIFY(item(window->contentItem(), "getDropwell")->isVisible());
        {
            Browser browser;
            const QString releases = "https://github.com/nuel34/dropwell/releases/latest";
            QTest::keyClick(window, Qt::Key_D);
            QTRY_COMPARE(browser.opened, QStringList{releases});
            QTest::mouseClick(window, Qt::LeftButton, {}, middle(item(window->contentItem(), "getDropwell")));
            QTRY_COMPARE(browser.opened, QStringList({releases, releases}));
        }

        // Dropped beside the folder, the app goes back and nothing happens.
        backend.read(QUrl::fromLocalFile(path));
        QTRY_COMPARE(backend.state(), QString("ready"));
        auto *icon = item(window->contentItem(), "icon");
        auto *folder = item(window->contentItem(), "folder");
        QVERIFY(icon && folder);
        QTest::qWait(400);
        const QPoint home = middle(icon);
        drag(window, home, QPoint(320, 380));
        QTRY_COMPARE(middle(icon), home);
        QCOMPARE(backend.state(), QString("ready"));
        // Onto the folder, it is installed.
        drag(window, home, middle(folder));
        QTRY_COMPARE(backend.state(), QString("done"));
        QCOMPARE(library.entries().size(), 1);

        // The download is only moved to the trash after a yes.
        auto *askDownload = window->findChild<QObject *>("askDownload");
        QTRY_VERIFY(askDownload->property("opened").toBool());
        QVERIFY(QFile::exists(path));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!QFile::exists(path));
        QTRY_VERIFY(!askDownload->property("visible").toBool());
        QCOMPARE(backend.state(), QString("done"));

        // The keyboard picks the program that starts an app.
        backend.read(QUrl::fromLocalFile(pack(dir, "pair.tar.gz", {{"pair/a", program()}, {"pair/b", program()}})));
        QTRY_COMPARE(backend.state(), QString("choosing"));
        QTRY_VERIFY(item(window->contentItem(), "choices")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.state(), QString("ready"));
        QCOMPARE(backend.app().value("name").toString(), QString("pair"));

        // The details show the newer version, and put it in place.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(updates.found().size(), 1);
        QTRY_VERIFY(item(window->contentItem(), "badge-field-notes"));
        QTRY_VERIFY(item(window->contentItem(), "badge-field-notes")->isVisible());
        QTest::keyClick(window, Qt::Key_Space);
        auto *info = window->findChild<QObject *>("info");
        QTRY_VERIFY(info->property("opened").toBool());
        auto *updateButton = item(info->property("contentItem").value<QQuickItem *>(), "updateButton");
        QVERIFY(updateButton && updateButton->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, middle(updateButton));
        QTRY_COMPARE(library.entries().first().version, QString("2.0"));
        QTRY_VERIFY(!updateButton->isVisible());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!info->property("visible").toBool());

        // From the Applications folder to the trash, which asks first.
        QTRY_COMPARE(backend.state(), QString());
        QTRY_VERIFY(item(window->contentItem(), "app-field-notes"));
        QTest::qWait(100);
        auto *ask = window->findChild<QObject *>("ask");
        drag(window, middle(item(window->contentItem(), "app-field-notes")), middle(item(window->contentItem(), "trash")));
        QTRY_VERIFY(ask->property("opened").toBool());
        QCOMPARE(library.entries().size(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(library.entries().isEmpty());
        QVERIFY(!QFile::exists(dir.filePath("Applications/Field Notes.AppImage")));
        QTRY_VERIFY(!ask->property("visible").toBool());

        // Two at once, with the keyboard.
        const QString first = pack(dir, "First.tar.gz", {{"First/first", program()}}), second = pack(dir, "Second.tar.gz", {{"Second/second", program()}});
        backend.readAll({QUrl::fromLocalFile(first), QUrl::fromLocalFile(second)});
        QTRY_COMPARE(backend.state(), QString("several"));
        QTRY_VERIFY(item(window->contentItem(), "choose-1"));
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!item(window->contentItem(), "choose-1")->property("checked").toBool());
        QTest::mouseClick(window, Qt::LeftButton, {}, middle(item(window->contentItem(), "choose-1")));
        QTRY_VERIFY(item(window->contentItem(), "choose-1")->property("checked").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        auto *askDownloads = window->findChild<QObject *>("askDownloads");
        QTRY_VERIFY(askDownloads->property("opened").toBool());
        QCOMPARE(library.entries().size(), 2);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!askDownloads->property("visible").toBool());
        QVERIFY(QFileInfo::exists(first) && QFileInfo::exists(second));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.state(), QString());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(DropwellTests)
#include "dropwell_tests.moc"
