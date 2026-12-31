#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QUrl>
#include <QVariant>

#include <memory>

#include "delta.h"
#include "library.h"

class QNetworkAccessManager;
class QNetworkReply;

// Looks for newer versions of the installed apps at the address each app's
// maker wrote into it, or else on the page it came from, and puts them in place when asked to.
class Updates : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    // By app: what there is, 0 to 1, and what went wrong. What there is has the
    // version, its size, and, once that is known, how much is to be fetched.
    Q_PROPERTY(QVariantMap found READ found NOTIFY changed)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY changed)
    Q_PROPERTY(QVariantMap problems READ problems NOTIFY changed)
    // The version of Dropwell itself that is newer than this one, or nothing.
    Q_PROPERTY(QString newDropwell READ newDropwell NOTIFY changed)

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
    QString newDropwell() const { return m_newDropwell; }
    // Without this, only the apps are looked after.
    void setOwnVersion(const QString &version) { m_ownVersion = version; }

    // Asks again only after a day, unless it has to be now.
    Q_INVOKABLE void check(bool now = false);
    // Works out how much of the new version is here already.
    Q_INVOKABLE void prepare(const QString &id);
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
        QByteArray sha256; // from makers that give this one instead
        QString version;
        QUrl control;
        bool prepared = false;
        std::shared_ptr<const delta::Plan> plan; // none when all of it is needed
    };
    // The requests of an app, which stop together.
    struct Job {
        bool stopped = false;
        QList<QPointer<QNetworkReply>> replies;
        void stop();
    };
    struct Pieces;

    void checkDropwell(bool now);
    void compareDropwell(const QString &tag);
    void ask(const Library::Entry &entry, const QString &address);
    void askGitHub(const Library::Entry &entry, const QStringList &parts);
    // For apps that don't hold an address themselves.
    void askProject(const Library::Entry &entry);
    void askMaker(const Library::Entry &entry);
    void measure(const Library::Entry &entry, const Offer &offer);
    void remember(const QString &id, const Offer &offer);
    void readControlFile(const Library::Entry &entry, const QUrl &url, const QString &version);
    void compare(const Library::Entry &entry, const Offer &offer);
    static bool readOffer(const QHash<QByteArray, QByteArray> &fields, Offer &offer);
    void fetchAll(const QString &id);
    void fetchPieces(const QString &id);
    void fetchNext(const std::shared_ptr<Pieces> &pieces);
    void checkPieces(const std::shared_ptr<Pieces> &pieces);
    void piecesFailed(const std::shared_ptr<Pieces> &pieces, bool useless);
    QString fileOf(const QString &id) const;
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
    QHash<QString, std::shared_ptr<Job>> m_jobs;
    QVariantMap m_progress;
    QVariantMap m_problems;
    QString m_ownVersion;
    QString m_newDropwell;
    QPointer<QNetworkReply> m_askingDropwell; // one at a time, so that no older answer comes last
};
