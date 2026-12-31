#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include "appimage.h"
#include "handover.h"
#include "library.h"

// What the window shows: one app that waits to be installed, and those that
// already are.
class Backend : public QObject {
    Q_OBJECT
    // "" (no app), "reading", "ready", "installing", "done", "failed", "unpacking" or "choosing"
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QVariantMap app READ app NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // The programs to choose from, when it isn't clear which one is the app.
    Q_PROPERTY(QStringList choices READ choices NOTIFY changed)
    // An archive without an app in it, which another program can still open.
    Q_PROPERTY(bool otherArchive READ otherArchive NOTIFY changed)
    Q_PROPERTY(QString otherProgram READ otherProgram NOTIFY changed)
    // Files that were dropped together, and how large those are that are no
    // longer needed. The states for them: looking, several, putting, finished.
    Q_PROPERTY(QVariantList several READ several NOTIFY changed)
    Q_PROPERTY(QString downloads READ downloads NOTIFY changed)
    // What an app that may be removed has kept: its id, how much and where.
    Q_PROPERTY(QVariantMap leftovers READ leftovers NOTIFY leftoversChanged)
    Q_PROPERTY(bool keepsOld READ keepsOld WRITE setKeepsOld NOTIFY keepsOldChanged)
    Q_PROPERTY(QVariantList apps READ apps NOTIFY appsChanged)

public:
    explicit Backend(const Library &library = Library(), const QString &unsquashfs = "unsquashfs",
                     QObject *parent = nullptr);

    QString state() const { return m_state; }
    QVariantMap app() const { return m_shown; }
    QString error() const { return m_error; }
    bool otherArchive() const { return (m_state == "failed" || m_state == "choosing") && !m_other.isEmpty(); }
    QStringList choices() const { return m_choices; }
    QString otherProgram() const { return m_program.name; }
    QVariantMap leftovers() const { return m_leftovers; }
    bool keepsOld() const { return m_library.keepsOld(); }
    void setKeepsOld(bool keep);
    QVariantList apps() const { return m_apps; }

    Q_INVOKABLE void read(const QUrl &file);
    QVariantList several() const { return m_several; }
    QString downloads() const { return m_downloads; }
    Q_INVOKABLE void readAll(const QList<QUrl> &files);
    Q_INVOKABLE void toggle(int index);
    Q_INVOKABLE void installSeveral();
    Q_INVOKABLE void answerDownloads(bool trash);
    Q_INVOKABLE void choose(int choice);
    Q_INVOKABLE void install();
    // What becomes of the downloaded file, once the app is installed.
    Q_INVOKABLE void answerDownload(bool trash);
    // Opens that archive with the other program, or else unpacks it.
    Q_INVOKABLE void passOn();
    Q_INVOKABLE void openInstalled();
    Q_INVOKABLE void showApplications();
    Q_INVOKABLE void open(const QString &id);
    Q_INVOKABLE void findLeftovers(const QString &id);
    // `leftovers` also removes those that were found.
    Q_INVOKABLE void remove(const QString &id, bool leftovers = false);
    // Returns what went wrong, or an empty text.
    Q_INVOKABLE QString goBack(const QString &id);
    Q_INVOKABLE void refresh();

signals:
    void passedOn();
    void changed();
    void appsChanged();
    void leftoversChanged();
    void keepsOldChanged();
    void removing(const QString &id);

private:
    void readFile(const QString &path, const QString &program = {});
    static QString textOf(AppImage::Problem problem);
    QString iconOf(const AppImage &app, const QString &name) const;
    bool isLeftover(const AppImage &app) const;
    bool isBusy() const { return m_state == "installing" || m_state == "unpacking" || m_state == "putting"; }
    void addToSeveral(const AppImage &app);
    void set(const QString &state, const QString &error = {});

    Library m_library;
    QFileSystemWatcher m_watcher; // sees an app put itself in the launcher
    QTimer m_settled;
    QString m_unsquashfs;
    QTemporaryDir m_folder; // for the icon of an app that isn't installed yet
    AppImage m_app;
    QVariantMap m_leftovers;
    QList<AppImage> m_files; // as in m_several
    QVariantList m_several;
    QString m_downloads;
    QString m_other;
    QStringList m_choices;
    handover::Program m_program;
    QVariantMap m_shown;
    QString m_state;
    QString m_error;
    QVariantList m_apps;
    QHash<QString, QString> m_readAgain; // by app, the changed file that was looked at
    int m_turn = 0;
};
