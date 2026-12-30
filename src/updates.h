#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QUrl>
#include <QVariant>

#include <functional>

#include "library.h"

class QNetworkAccessManager;
class QNetworkReply;

// Looks for newer versions of the installed apps at the address each app's
// maker wrote into it, and puts them in place when asked to.
class Updates : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    // By app: { version, size } of what there is, 0 to 1, and what went wrong.
    Q_PROPERTY(QVariantMap found READ found NOTIFY changed)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY changed)
    Q_PROPERTY(QVariantMap problems READ problems NOTIFY changed)

public:
    // Tests pass a file and a server of their own, which has no certificate.
    explicit Updates(const Library &library = Library(), const QString &settings = {},
                     const QString &unsquashfs = "unsquashfs", const QString &github = "https://api.github.com",
                     bool plainAllowed = false, QObject *parent = nullptr);
    ~Updates() override;

    bool enabled() const;
    void setEnabled(bool enabled);
    QVariantMap found() const;
    QVariantMap progress() const { return m_progress; }
    QVariantMap problems() const { return m_problems; }

    // Asks again only after a day, unless it has to be now.
    Q_INVOKABLE void check(bool now = false);
    Q_INVOKABLE void update(const QString &id);
    Q_INVOKABLE void cancel(const QString &id);
    void forget(const QString &id);

    static bool isOlderOrSame(const QString &offered, const QString &installed);

signals:
    void enabledChanged();
    void changed();
    void installed();

private:
    struct Offer {
        QUrl url;
        qint64 length = 0;
        QByteArray sha1;
        QString version;
    };

    void ask(const Library::Entry &entry, const QString &address);
    void askGitHub(const Library::Entry &entry, const QStringList &parts);
    void readControlFile(const Library::Entry &entry, const QUrl &url, const QString &version);
    void compare(const Library::Entry &entry, const Offer &offer);
    void fail(const QString &id, const QString &problem);
    void put(const QString &id, const QString &file, const Offer &offer);
    bool allowed(const QUrl &url) const;
    QNetworkReply *get(const QUrl &url, const QByteArray &range = {});
    QString partOf(const QString &id) const;

    Library m_library;
    QString m_unsquashfs;
    QString m_github;
    bool m_plainAllowed;
    QSettings m_settings;
    QNetworkAccessManager *m_network;
    QHash<QString, Offer> m_offers;
    QHash<QString, QPointer<QNetworkReply>> m_downloads;
    QVariantMap m_progress;
    QVariantMap m_problems;
};
