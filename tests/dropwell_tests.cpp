#include <QDir>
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
#include <QScopeGuard>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "theme.h"
#include "translator.h"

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
QByteArray program() {
    QFile self("/proc/self/exe");
    if (!self.open(QIODevice::ReadOnly))
        return {};
    QByteArray head = self.read(64);
    head.replace(8, 3, "AI\x02");
    head.replace(40, 8, QByteArray(8, 0));
    head[40] = 64; // the table of sections would follow, with none in it
    head.replace(60, 2, QByteArray(2, 0));
    return head;
}

QString appImage(const QTemporaryDir &dir, const QString &name, const QByteArray &more = {}, const QString &icon = {},
                 const QString &way = {}) {
    const QString inside = dir.filePath("inside"), packed = dir.filePath("packed");
    QDir(inside).removeRecursively();
    QFile::remove(packed);
    QDir().mkpath(inside + "/usr/share");
    write(inside + "/usr/share/notes.desktop", "[Desktop Entry]\nType=Application\nName=Field Notes\n"
                                               "Exec=AppRun --no-sandbox $(touch\\ x) %U\nIcon=notes\n"
                                               "Categories=Office;\nX-AppImage-Version=1.2.3\n" + more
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
    if (!file.open(QIODevice::ReadOnly) || !write(dir.filePath(name), program() + file.readAll()))
        return {};
    return dir.filePath(name);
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
        QCOMPARE(AppImage::read(dir.filePath("a.AppImage")).problem, AppImage::NotAnAppImage);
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
        const QString path = appImage(dir, "Notes.AppImage");
        Backend backend(library);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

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

        // From the Applications folder to the trash, which asks first.
        QTest::keyClick(window, Qt::Key_Escape);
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
        QVERIFY(QFile::exists(path));
        QTRY_VERIFY(!ask->property("visible").toBool());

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
