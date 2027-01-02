#ifndef BCM_CATALOG_HPP
#define BCM_CATALOG_HPP
#include <QtCore>

namespace bcm {
const qint64 MaxArchive = 128LL * 1024 * 1024;
struct Package {
    QString name, id, title, author, version, url, sha256, verify;
    QStringList requires, requiredAddons;
    QMap<QString, QString> requiredVersions;
    QMap<QString, QString> requiredSources;
    QByteArray icon;
    qint64 size;
    Package() : size(0) {}
};
struct Catalog {
    QString version, notes;
    int sequence;
    QByteArray payloadHash;
    QList<Package> packages;
    Catalog() : sequence(0) {}
};
struct Failure {
    QString message;
    explicit Failure(const QString &text) : message(text) {}
};
struct RegistryAddon {
    QString id, name, summary, author, maintainer, source, support, sourceRelease, icon;
    QString packageId, version, platform, license, risk, state;
    QString releaseUrl, artifactSha256;
    qint64 artifactSize;
    QStringList firmware, devices, requires, packageDependencies;
    RegistryAddon() : artifactSize(0) {}
};
QList<RegistryAddon> parseRegistry(const QByteArray &json);
QList<RegistryAddon> communityInstallOrder(const QList<RegistryAddon> &addons, const QString &selected);
void require(bool condition, const QString &message);
QByteArray readFile(const QString &path, qint64 limit);
void writeFile(const QString &path, const QByteArray &data);
QByteArray fileHash(const QString &path);
bool httpsUrl(const QString &url);
bool safeName(const QString &name);
bool validVersion(const QString &version);
bool firmwareSourcePath(const QString &path);
bool versionAtLeast(const QString &version, const QString &minimum);
QString quote(const QString &text);
Catalog parseCatalog(const QByteArray &envelope, const QByteArray &publicKey);
QList<Package> selectPackages(const Catalog &catalog, const QStringList &names);
QStringList dependencySummary(const Catalog &catalog, const Package &package);
void validateProof(const QString &proof, const QString &id);
typedef QMap<QString, QByteArray> Entries;
Entries prepareReuse(const Entries &incoming, const Entries &installed, QStringList *suspended);
Entries readArchive(const QString &path, QString *id, QMap<QString, int> *modes = 0);
Entries readBarMembers(const QByteArray &bar, const QStringList &names);
Entries readPrivateBridgeArchive(const QByteArray &bytes, QString *id, QMap<QString, int> *modes, bool initialInstall);
Entries readPrivateBridgeBAR(const QString &path);
QMap<QString, QString> bridgeIdentityFiles(const QByteArray &configuration);
QString inspectApplicationBAR(const QString &path);
void writeArchive(const QString &path, const Entries &entries, const QMap<QString, int> &modes);
QString run(const QString &program, const QStringList &arguments, const QByteArray &input = QByteArray(), int timeout = 120000, const QString &logPath = QString());
}
#endif
