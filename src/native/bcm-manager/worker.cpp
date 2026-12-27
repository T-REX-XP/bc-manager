// One-shot root worker. Uses the existing AutoRoot installer; no daemon or boot hook.
#include "catalog.hpp"
#include <openssl/sha.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <signal.h>
#ifdef __QNXNTO__
#include <sys/pathmgr.h>
#endif

using namespace bcm;
static const QString State = "/var/rootdata/bcm-manager";
static void report(const QString &message) { QByteArray bytes = (message + "\n").toUtf8(); fwrite(bytes.constData(), 1, bytes.size(), stdout); fflush(stdout); }
static QByteArray sha256(const QByteArray &bytes) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(bytes.constData()), bytes.size(), digest);
    return QByteArray(reinterpret_cast<const char *>(digest), sizeof(digest)).toHex();
}
struct PreflightStaging {
    QString path;
    QStringList files;
    bool keep;
    explicit PreflightStaging(const QString &directory) : path(directory), keep(false) {}
    ~PreflightStaging() {
        if (keep) return;
        bool clean = true;
        foreach (QString file, files) {
            if (QFileInfo(file).exists() && !QFile::remove(file)) clean = false;
        }
        if (!QDir().rmdir(path)) clean = false;
        if (!clean) report("Preflight staging cleanup incomplete: " + path);
    }
};
static void regularParents(const QString &path) {
    QString parent = path;
    struct stat info;
    while (parent != "/" && !parent.isEmpty()) {
        if (lstat(parent.toLocal8Bit().constData(), &info) == 0)
            require(!S_ISLNK(info.st_mode), "Symlink in managed path: " + parent);
        parent = QFileInfo(parent).absolutePath();
    }
}
static void privateDirectory(const QString &path) {
    regularParents(path);
    if (::mkdir(path.toLocal8Bit().constData(), 0700) != 0) {
        struct stat info;
        require(lstat(path.toLocal8Bit().constData(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == 0 &&
            (info.st_mode & 0077) == 0, "Unsafe root state directory: " + path);
    }
}
static QString verify(const QString &resources, const Package &p) {
    QStringList args; args << resources + "/package-verify.sh" << "/var/addons/" + p.id;
    args += p.verify.split(' ');
    return run("/bin/sh", args).trimmed();
}
static void savePackage(const Package &p) {
    QString path = State + "/packages/" + p.name;
    QByteArray record = ("BCM-PACKAGE-1 " + p.name + " " + p.id + " " + p.version + " " + p.sha256 + "\n" + p.verify + "\n").toUtf8();
    writeFile(path + ".new", record);
    require(::rename((path + ".new").toLocal8Bit().constData(), path.toLocal8Bit().constData()) == 0, "Cannot record installed package version.");
}
static QString missingAddon(const Package &p) {
    foreach (QString addon, p.requiredAddons) {
        QString directory = "/var/addons/" + addon;
        if (!QFileInfo(directory).isDir()) return addon;
        if (addon == "neo-bridge" && (!QFileInfo(directory + "/data/bridge.json").isFile() || !QFileInfo(directory + "/init/neo-bridge").isFile())) return addon;
    }
    return QString();
}
static void checkCheckpoint(const Catalog &catalog) {
    if (QFileInfo(State + "/checkpoint").exists()) {
        QList<QByteArray> checkpoint = readFile(State + "/checkpoint", 1024).trimmed().split(' ');
        bool ok = false; int sequence = checkpoint.value(0).toInt(&ok);
        require(checkpoint.size() == 2 && ok && sequence > 0 && QRegExp("[0-9a-f]{64}").exactMatch(QString::fromLatin1(checkpoint.value(1))), "Invalid installed release checkpoint.");
        require(catalog.sequence >= sequence && (catalog.sequence != sequence || catalog.payloadHash == checkpoint[1]), "The service returned an older or conflicting release. Contact the publisher.");
    }
}
static QString pendingTransaction() {
    QString pending = State + "/pending";
    regularParents(pending);
    QString transaction = QString::fromUtf8(readFile(pending, 512)).trimmed();
    require(QRegExp(State + "/release-[0-9]+-[0-9]+-[0-9]+").exactMatch(transaction),
        "Invalid pending transaction. PC recovery is required.");
    regularParents(transaction);
    return transaction;
}
static bool readyToRecover() {
    if (!QFileInfo(State + "/pending").exists()) return false;
    try {
        QString ready = pendingTransaction() + "/commit-ready";
        regularParents(ready);
        return QFileInfo(ready).isFile();
    } catch (const Failure &) { return false; }
}
static void showStatus(const Catalog &catalog, const QString &resources) {
    checkCheckpoint(catalog);
    bool pending = QFileInfo(State + "/pending").exists() || QFileInfo(State + "/bridge-pending").exists();
    foreach (Package p, catalog.packages) {
        QString state = verify(resources, p), version = "-";
        require(state == "installed" || state == "different" || state == "absent", "Invalid installed-package state.");
        if (state == "installed") version = p.version;
        else if (state != "absent" && QFileInfo(State + "/packages/" + p.name).isFile()) {
            QString path = State + "/packages/" + p.name; regularParents(path);
            QList<QByteArray> lines = readFile(path, 70000).split('\n');
            QList<QByteArray> fields = lines.value(0).split(' ');
            require(fields.size() == 5 && fields[0] == "BCM-PACKAGE-1" && fields[1] == p.name.toUtf8() && fields[2] == p.id.toUtf8() &&
                safeName(QString::fromUtf8(fields[3])) && QRegExp("[0-9a-f]{64}").exactMatch(QString::fromLatin1(fields[4])), "Invalid installed package record.");
            Package previous = p; previous.verify = QString::fromUtf8(lines.value(1)); validateProof(previous.verify, p.id);
            if (verify(resources, previous) == "installed") version = QString::fromUtf8(fields[3]);
        }
        QString missing = missingAddon(p);
        report("BCM_PACKAGE " + p.name + " " + state + " " + version + " " + (missing.isEmpty() ? "-" : missing));
    }
    if (pending) report("BCM_STATUS_BLOCKED recovery");
    if (pending && readyToRecover()) report("BCM_STATUS_CAN_RECOVER");
    report("BCM_STATUS_OK " + QString::number(catalog.packages.size()));
}
static QStringList patchSources(const QByteArray &recipe) {
    QStringList sources;
    foreach (QByteArray line, recipe.split('\n')) {
        line = line.trimmed(); if (line.startsWith('!')) line.remove(0, 1);
        if (!line.startsWith('/')) continue;
        QString path = QString::fromUtf8(line);
        require(QRegExp("/[A-Za-z0-9_./+-]+").exactMatch(path) && !path.split('/').contains("..") &&
            !path.split('/').contains(".") && !path.contains("//"), "Unsafe native recipe input.");
        sources.append(path);
    }
    return sources;
}
static void checkSourceCoverage(const Package &p, const Entries &entries) {
    if (p.requiredSources.isEmpty()) return;
    QSet<QString> sources;
    foreach (QString stage, QStringList() << "data" << "init")
        sources.unite(QSet<QString>::fromList(patchSources(entries.value(stage + "/patch"))));
    require(sources == QSet<QString>::fromList(p.requiredSources.keys()),
        "Firmware source requirements do not match the native recipes for " + p.name + ".");
}
static void checkFirmwareSource(const Package &p, const QString &source) {
    if (p.requiredSources.isEmpty()) return;
    const QString resolved = QFileInfo(source).canonicalFilePath();
    QFileInfo file(resolved);
    require(firmwareSourcePath(resolved) && file.isFile() && file.size() <= MaxArchive,
        "Required stock firmware source is missing or unsupported for " + p.name + ": " + source);
    require(fileHash(resolved) == p.requiredSources.value(source).toLatin1(),
        "Stock firmware source checksum mismatch for " + p.name + ": " + source);
}
static bool overlay(const QString &path) {
    // Match the host wrapper's QNX link/prefix inspection. Never unlink OS paths.
    QString result = run("/bin/sh", QStringList() << "-c" << "if test -L " + quote(path) + "; then ls -ldn " + quote(path) + "; fi");
    return result.contains("/var/addons/");
}
struct MappingClaim {
    QString name, id, target;
    MappingClaim() {}
    MappingClaim(const Package &p, const QString &destination) : name(p.name), id(p.id), target(destination) {}
};
static void checkMappings(const QList<Package> &packages) {
    const QString addonRoot = "/var/addons/";
    QMap<QString, MappingClaim> claims;
    foreach (const Package &p, packages) {
        foreach (QString row, p.verify.split(' ')) {
            if (!row.startsWith("l:")) continue;
            const QStringList fields = row.split(':');
            const QString path = QDir::cleanPath(fields[1]);
            const QString target = QDir::cleanPath(fields[2]);
            if (claims.contains(path)) {
                const MappingClaim &other = claims[path];
                require(other.id == p.id && other.target == target,
                    "Mapping conflict at " + path + " between " + other.name + " and " + p.name + ".");
            } else {
                claims.insert(path, MappingClaim(p, target));
            }
        }
    }
    QMap<QString, QString> liveOwners;
    for (QMap<QString, MappingClaim>::const_iterator it = claims.constBegin(); it != claims.constEnd(); ++it) {
        const MappingClaim &claim = it.value();
        for (QString path = it.key(); path != "/"; path = QFileInfo(path).absolutePath()) {
            QMap<QString, MappingClaim>::const_iterator other = claims.constFind(path);
            require(other == claims.constEnd() || other.value().id == claim.id,
                "Mapping conflict between " + it.key() + " and " + path + ".");
            if (!liveOwners.contains(path)) {
                const QString target = QDir::cleanPath(QFile::symLinkTarget(path));
                const QString owner = target.startsWith(addonRoot) ? target.mid(addonRoot.size()).section('/', 0, 0) : QString();
                liveOwners.insert(path, owner);
            }
            const QString owner = liveOwners.value(path);
            require(owner.isEmpty() || owner == claim.id,
                "Mapping conflict at " + path + ". The active mapping belongs to " + owner + ".");
        }
    }
}
static const QString BBIDSource = "/base/usr/sbin/eagent-msm8x60";
static const QString BBIDAlias = "/base/usr/sbin/eagent";
static const QString BBIDOutput = "/var/addons/bbid-fix/init/eagent-msm8x60";
static const QString BBIDLinks = "/var/addons/bbid-fix/init/links";
static const QByteArray BBIDStockHash = "8ac710039de2935901b9f3ad4a3a41be2636b79071bde1c02e6d2033e795ae02";

static bool patch2BBIDLinks() {
    regularParents(BBIDLinks);
    if (!QFileInfo(BBIDLinks).isFile()) return false;
    const QByteArray source = "ln:eagent-msm8x60:" + BBIDSource.toLatin1();
    const QByteArray alias = "ln:eagent-msm8x60:" + BBIDAlias.toLatin1();
    bool sourceFound = false, aliasFound = false;
    foreach (QByteArray entry, readFile(BBIDLinks, 4096).split('\n')) {
        entry = entry.trimmed();
        if (entry == source) sourceFound = true;
        else if (entry == alias) aliasFound = true;
        else if (!entry.isEmpty() && entry != "#") return false;
    }
    return sourceFound && aliasFound;
}
static bool patch2BBID(const Package &p, const Entries &entries) {
    if (p.name != "bbid" || p.id != "bbid-fix" || !QFileInfo(BBIDOutput).isFile()) return false;
    const QString recipe = "/var/addons/bbid-fix/init/patch";
    regularParents(recipe);
    regularParents(BBIDOutput);
    return QFileInfo(recipe).isFile() && patchSources(entries.value("init/patch")) == (QStringList() << BBIDSource) &&
        sha256(entries.value("init/patch")) ==
            "2026f1b1f0cec62a874cb1ef14d5cfa35a1f594ff90e31644e2098392a773ed7" &&
        fileHash(recipe) == "e0419eeec0a5f4c926a2990ca821a65214326c56f8014a8b7cbd707f67554f82" &&
        fileHash(BBIDOutput) == "49ff1e091be625f832fd9b63185599aa97094ece58396f3df8de1757f6d91243" &&
        QFile::symLinkTarget(BBIDSource) == BBIDOutput && QFile::symLinkTarget(BBIDAlias) == BBIDOutput && patch2BBIDLinks();
}

static void detachPatch2BBID() {
#ifdef __QNXNTO__
    require(QFile::symLinkTarget(BBIDSource) == BBIDOutput &&
            pathmgr_unlink(BBIDSource.toLocal8Bit().constData()) == 0,
            "Cannot detach the verified Patch 2 BBID mapping.");
#else
    throw Failure("BBID migration requires the QNX path manager.");
#endif
}

static bool restorePatch2BBIDMapping() {
#ifdef __QNXNTO__
    foreach (QString path, QStringList() << BBIDSource << BBIDAlias) {
        if (QFile::symLinkTarget(path) == BBIDOutput) continue;
        if (pathmgr_symlink(BBIDOutput.toLocal8Bit().constData(), path.toLocal8Bit().constData()) != 0 ||
            QFile::symLinkTarget(path) != BBIDOutput) return false;
    }
    return true;
#else
    return false;
#endif
}

static void preflight(const Package &p, const Entries &entries, bool installed, bool migrateBBID) {
    const QString addon = "/var/addons/" + p.id;
    regularParents(addon);
    for (Entries::const_iterator it = entries.begin(); it != entries.end(); ++it)
        regularParents(addon + "/" + it.key());
    foreach (QString stage, QStringList() << "data" << "init") {
        QString recipe = stage + "/patch", links = stage + "/links";
        const QString old = addon + "/" + recipe;
        if (QFileInfo(old).exists()) {
            regularParents(old);
            require(entries.contains(recipe), "This release removes an existing recipe. PC recovery is required for " + p.name + ".");
            if (stage == "init" && migrateBBID) continue;
            require(readFile(old, 1024 * 1024) == entries[recipe], "This release changes an installed byte recipe. PC recovery is required for " + p.name + ".");
            // Reuse is only allowed with verified outputs and identical declared
            // links. Native-generated links may follow the incoming declaration.
            require(installed, "Installed files differ from this release. Recipe reuse requires an independently verified baseline.");
            QByteArray existingLinks;
            if (QFileInfo(addon + "/" + links).exists()) existingLinks = readFile(addon + "/" + links, 1024 * 1024);
            require(existingLinks.startsWith(entries.value(links)), "Installed native mappings changed. PC recovery is required.");
        } else if (entries.contains(recipe)) {
            foreach (QString source, patchSources(entries[recipe])) {
                require(!overlay(source), "An active overlay hides an OEM patch input. PC recovery is required: " + source);
                checkFirmwareSource(p, source);
            }
        }
    }
    if (!entries.contains("init/start.sh"))
        require(!QFileInfo(addon + "/init/start.sh").exists(), "A stale startup script requires PC recovery: " + p.name);
}
static QString filteredProof(const Package &p, const Entries &incoming) {
    // Verify only the immutable recipe outputs and their mappings before reuse.
    // New runtime files may legitimately differ from the incoming release.
    // Full installed verification is still required after native installation.
    QStringList outputPaths;
    foreach (QString stage, QStringList() << "data" << "init") {
        if (!incoming.contains(stage + "/patch")) continue;
        foreach (QString source, patchSources(incoming[stage + "/patch"]))
            outputPaths << "/var/addons/" + p.id + "/" + stage + "/" + QFileInfo(source).fileName();
    }
    QStringList selected; QSet<QString> proven;
    QStringList mappingControls;
    mappingControls << "/var/addons/" + p.id + "/data/links"
                    << "/var/addons/" + p.id + "/init/links"
                    << "/var/addons/" + p.id + "/data/prefixes";
    foreach (QString row, p.verify.split(' ')) {
        QStringList parts = row.split(':');
        if ((parts[0] == "f" || parts[0] == "n" || parts[0] == "a") && mappingControls.contains(parts[1])) selected << row;
        if ((parts[0] == "f" || parts[0] == "p") && outputPaths.contains(parts[1])) {
            selected << row;
            if (parts[0] == "f") proven.insert(parts[1]);
        }
        if (parts[0] == "l" && outputPaths.contains(parts[2])) selected << row;
    }
    foreach (QString path, outputPaths) require(proven.contains(path), "Release is missing independently verified OEM output checksums.");
    return selected.join(" ");
}
static int lockUpdates() {
    // A kernel lock is released on process exit, including a crash. The previous
    // transaction marker still blocks retries following an interrupted install.
    int lock = open((State + "/lock").toLocal8Bit().constData(), O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    require(lock >= 0, "Cannot lock updater.");
    struct flock region; memset(&region, 0, sizeof(region)); region.l_type = F_WRLCK; region.l_whence = SEEK_SET;
    require(fcntl(lock, F_SETLK, &region) != -1, "Another update is running.");
    return lock;
}
static void commitRelease(const Catalog &catalog) {
    QByteArray checkpoint = QByteArray::number(catalog.sequence) + " " + catalog.payloadHash + "\n";
    writeFile(State + "/checkpoint.new", checkpoint);
    require(::rename((State + "/checkpoint.new").toLocal8Bit().constData(), (State + "/checkpoint").toLocal8Bit().constData()) == 0, "Cannot commit installed release checkpoint.");
    require(QFile::remove(State + "/pending"), "Cannot clear completed transaction marker.");
}
static void cleanCommittedStaging(const Catalog &catalog, const QString &transaction) {
    // Preserve backups, catalog and install logs for support and recovery.
    foreach (Package p, catalog.packages) {
        foreach (QString name, QStringList() << p.name + ".zip" << "native-" + p.name + ".zip") {
            const QString path = transaction + "/" + name;
            if (QFileInfo(path).exists() && !QFile::remove(path)) report("Staging cleanup incomplete: " + path);
        }
    }
}
static void recoverRelease(const QString &resources) {
    umask(0077); privateDirectory(State);
    int lock = lockUpdates();
    const QString transaction = pendingTransaction();
    require(QFileInfo(transaction).isDir(), "Pending transaction directory is missing. PC recovery is required.");
    privateDirectory(transaction);
    regularParents(transaction + "/commit-ready");
    regularParents(transaction + "/catalog.json");
    require(QFileInfo(transaction + "/commit-ready").isFile(), "This update stopped before verified completion. PC recovery is required.");
    Catalog catalog = parseCatalog(readFile(transaction + "/catalog.json", 1024 * 1024), readFile(resources + "/release-key.pem", 16384));
    checkCheckpoint(catalog);
    QStringList ready = QString::fromUtf8(readFile(transaction + "/commit-ready", 16384)).trimmed().split(' ');
    require(ready.size() >= 2 && ready.takeFirst().toLatin1() == catalog.payloadHash, "Invalid recovery checkpoint.");
    catalog.packages = selectPackages(catalog, ready);
    QStringList selected;
    foreach (Package p, catalog.packages) {
        selected << p.name;
        require(missingAddon(p).isEmpty() && verify(resources, p) == "installed",
            "Installed state no longer matches the verified update. PC recovery is required for " + p.name + ".");
    }
    require(selected == ready, "The recovery selection does not match the signed catalog order.");
    commitRelease(catalog);
    cleanCommittedStaging(catalog, transaction);
    report("BCM_RECOVERY_OK");
    close(lock);
}
static const QString NativeInstaller = "/var/rootdata/installer";
static void requireNativeInstaller() {
    require(fileHash(NativeInstaller) == "b5b98e0ad73c944810bd4d9135386f9d83b01a630fcbd077d9c2a2de9b65e740",
        "The matching staged AutoRoot v4 installer is required.");
}

static void installCommunity(const QString &input, const QString &id, const QString &version,
                             const QByteArray &digest) {
    umask(0077);
    require(safeName(id) && safeName(version) && QRegExp("[0-9a-f]{64}").exactMatch(QString::fromLatin1(digest)),
        "Invalid community add-on request.");
    privateDirectory(State); privateDirectory(State + "/packages");
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists(),
        "Recover the interrupted update before installing an add-on.");
    requireNativeInstaller();
    const QString addon = "/var/addons/" + id;
    require(!QFileInfo(addon).exists(), "This add-on is already installed. Use PC recovery for updates.");
    const QString source = input + "/community.zip";
    QFileInfo file(source);
    require(file.isFile() && !file.isSymLink() && file.size() > 0 && file.size() <= MaxArchive,
        "Missing or oversized community ZIP.");
    QString transaction = State + "/community-" + id + "-" + QString::number(QDateTime::currentDateTimeUtc().toTime_t()) +
        "-" + QString::number(getpid());
    privateDirectory(transaction);
    PreflightStaging staging(transaction);
    const QString staged = transaction + "/package.zip";
    staging.files << staged;
    require(QFile::copy(source, staged) && fileHash(staged) == digest, "Community ZIP checksum mismatch.");
    QString manifestId;
    Entries entries = readArchive(staged, &manifestId);
    require(manifestId == id, "Community ZIP package identity mismatch.");
    QByteArray manifest = entries.value("MANIFEST", entries.value("MANIFEST.MF"));
    require(manifest.contains("Package-Version: " + version.toUtf8() + "\n") ||
        manifest.endsWith("Package-Version: " + version.toUtf8()), "Community ZIP version mismatch.");
    Package package; package.id = id; package.name = id;
    preflight(package, entries, false, false);
    staging.keep = true;
    report("Installing community add-on: " + id + " " + version);
    const QString log = run(NativeInstaller, QStringList() << staged, QByteArray(), -1, transaction + "/install.log");
    require(QRegExp("(^|[\\r\\n])[^\\r\\n]*(Error:|Warning:)", Qt::CaseInsensitive).indexIn(log) == -1,
        "The native installer reported an error. Inspect " + transaction + "/install.log.");
    require(QFileInfo(addon + "/MANIFEST").isFile() &&
        readFile(addon + "/MANIFEST", 65536).split('\n').contains("Package-Version: " + version.toUtf8()),
        "Installed add-on version could not be verified. Inspect " + transaction + ".");
    report("BCM_COMMUNITY_OK " + id + " " + version);
    close(lock);
}
static void communityStatus(const QStringList &ids) {
    foreach (QString id, ids) {
        require(safeName(id), "Invalid community add-on ID.");
        const QString path = "/var/addons/" + id + "/MANIFEST";
        QString version = "-";
        if (QFileInfo(path).isFile()) {
            regularParents(path);
            foreach (QByteArray line, readFile(path, 65536).split('\n')) if (line.startsWith("Package-Version: ")) {
                version = QString::fromUtf8(line.mid(17)).trimmed();
            }
            if (!safeName(version)) version = "unknown";
        }
        report("BCM_COMMUNITY_STATUS " + id + " " + version);
    }
}
static void uninstallCommunity(const QString &id) {
    require(safeName(id), "Invalid community add-on ID.");
    umask(0077); privateDirectory(State);
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists(),
        "Recover the interrupted update before removing an add-on.");
    const QString addon = "/var/addons/" + id;
    regularParents(addon + "/MANIFEST");
    require(QFileInfo(addon + "/MANIFEST").isFile(), "The add-on is not installed.");
    const QByteArray manifest = readFile(addon + "/MANIFEST", 65536);
    require(manifest.split('\n').contains("Package-Id: " + id.toUtf8()), "Installed add-on identity mismatch.");
    const QString backup = State + "/removed-" + id + "-" + QString::number(QDateTime::currentDateTimeUtc().toTime_t());
    require(!QFileInfo(backup).exists(), "Removal backup already exists. Retry in a moment.");
    require(QFile::rename(addon, backup), "Could not preserve the add-on for removal. Use PC recovery.");
    report("BCM_COMMUNITY_REMOVED " + id);
    report("Restart the handset to restore the stock service behavior. Backup: " + backup);
    close(lock);
}

static QByteArray unlockBridge(const QByteArray &envelope, const QByteArray &hexKey) {
    static const char header[] = "NEOBRIDGE-AES256-GCM-1\0";
    const QByteArray magic(header, sizeof(header) - 1);
    require(hexKey.size() == 64 && QRegExp("[0-9a-fA-F]{64}").exactMatch(QString::fromLatin1(hexKey)) &&
        envelope.startsWith(magic) && envelope.size() > magic.size() + 28, "Invalid private BAR or unlock key.");
    QByteArray key = QByteArray::fromHex(hexKey);
    const unsigned char *body = reinterpret_cast<const unsigned char *>(envelope.constData()) + magic.size();
    int amount = 0, tail = 0;
    const int size = envelope.size() - magic.size() - 28;
    QByteArray plaintext(size + 16, '\0');
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    bool valid = ctx && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), 0, 0, 0) == 1 &&
        EVP_DecryptInit_ex(ctx, 0, 0, reinterpret_cast<const unsigned char *>(key.constData()), body) == 1 &&
        EVP_DecryptUpdate(ctx, 0, &amount, reinterpret_cast<const unsigned char *>(magic.constData()), magic.size()) == 1 &&
        EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(plaintext.data()), &amount, body + 12, size) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, const_cast<unsigned char *>(body + 12 + size)) == 1 &&
        EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(plaintext.data()) + amount, &tail) == 1 &&
        amount + tail == size;
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key.data(), key.size());
    if (!valid) OPENSSL_cleanse(plaintext.data(), plaintext.size());
    require(valid, "The unlock key does not match this private BAR.");
    plaintext.resize(size);
    return plaintext;
}

static bool matchingBridgeKey(const QByteArray &certificate, QByteArray privateKey) {
    BIO *certificateBio = BIO_new_mem_buf(const_cast<char *>(certificate.constData()), certificate.size());
    BIO *keyBio = BIO_new_mem_buf(privateKey.data(), privateKey.size());
    X509 *leaf = certificateBio ? PEM_read_bio_X509(certificateBio, 0, 0, 0) : 0;
    EVP_PKEY *key = keyBio ? PEM_read_bio_PrivateKey(keyBio, 0, 0, 0) : 0;
    bool matches = leaf && key && X509_check_private_key(leaf, key) == 1;
    if (certificateBio) BIO_free(certificateBio);
    if (keyBio) BIO_free(keyBio);
    if (leaf) X509_free(leaf);
    if (key) EVP_PKEY_free(key);
    OPENSSL_cleanse(privateKey.data(), privateKey.size());
    return matches;
}

static void privateBridge(const QString &input, const QString &resources, const QByteArray &approval) {
    umask(0077); privateDirectory(State);
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists(),
        "A previous update requires recovery.");
    requireNativeInstaller();
    regularParents(input + "/bridge.bar"); regularParents(input + "/bridge.unlock");
    const Entries assets = readPrivateBridgeBAR(input + "/bridge.bar");
    const Catalog catalog = parseCatalog(assets.value("native/assets/bridge/catalog.json"), readFile(resources + "/release-key.pem", 16384));
    require(catalog.packages.size() == 1, "Expected one private Neo-bridge package.");
    const Package p = catalog.packages.first();
    require(p.name == "neo-bridge" && p.id == "neo-bridge" && p.requires.isEmpty() && p.requiredSources.isEmpty() &&
        p.url == "https://bcm.blackcurrant.cloud/packages/private-neo-bridge.enc" &&
        (p.requiredAddons.isEmpty() || p.requiredAddons == (QStringList() << "neo-bridge")), "Invalid private bridge catalog.");
    const bool initial = p.requiredAddons.isEmpty();
    const QString addon = "/var/addons/neo-bridge";
    const QString checkpoint = State + "/bridge-checkpoint";
    if (QFileInfo(checkpoint).exists()) {
        regularParents(checkpoint);
        const QList<QByteArray> previous = readFile(checkpoint, 256).trimmed().split(' ');
        bool ok = false; const int sequence = previous.value(0).toInt(&ok);
        require(previous.size() == 2 && ok && sequence > 0 && (sequence < catalog.sequence ||
            (sequence == catalog.sequence && previous.value(1) == catalog.payloadHash)), "Private BAR is older than the installed bridge release.");
    }
    regularParents(addon);
    require(initial ? !QFileInfo(addon).exists() : QFileInfo(addon).isDir(),
        initial ? "An identity already exists. Use a private bridge update BAR." : "Install a device-specific bridge identity first.");
    const QByteArray ciphertext = assets.value("native/assets/bridge/neo-bridge.enc");
    require(ciphertext.size() == p.size && sha256(ciphertext) == p.sha256.toLatin1(), "Private BAR payload checksum mismatch.");
    QByteArray key = readFile(input + "/bridge.unlock", 80);
    QByteArray plaintext = unlockBridge(ciphertext, key.trimmed());
    OPENSSL_cleanse(key.data(), key.size());
    QString id; QMap<QString, int> modes;
    Entries entries = readPrivateBridgeArchive(plaintext, &id, &modes, initial);
    OPENSSL_cleanse(plaintext.data(), plaintext.size());
    require(id == p.id && entries.contains("init/neo-bridge") && entries.contains("init/start.sh") &&
        !entries.contains("pkg.bar") && !entries.contains("data/patch") && !entries.contains("init/patch"), "Unexpected bridge package contents.");
    checkMappings(catalog.packages);
    for (Entries::const_iterator it = entries.constBegin(); it != entries.constEnd(); ++it) regularParents(addon + "/" + it.key());
    const QMap<QString, QString> identities = bridgeIdentityFiles(entries.value("data/bridge.json"));
    QStringList retainedIdentity;
    foreach (QString path, QStringList() << "data/server.pem" << "data/appworld-server.pem")
        require(!entries.contains(path) || identities.contains(path), "Unexpected bridge identity certificate.");
    foreach (QString path, QStringList() << "data/server.key" << "data/appworld-server.key")
        require(!entries.contains(path) || identities.values().contains(path), "Unexpected bridge identity key.");
    foreach (QString cert, identities.keys()) {
        const QString secret = identities.value(cert);
        if (initial) {
            require(matchingBridgeKey(entries.value(cert), entries.value(secret)), "Private BAR contains an invalid bridge key pair.");
        } else {
            regularParents(addon + "/" + secret);
            struct stat status;
            require(lstat((addon + "/" + secret).toLocal8Bit().constData(), &status) == 0 && S_ISREG(status.st_mode) &&
                status.st_uid == 0 && (status.st_mode & 0777) == 0600 &&
                readFile(addon + "/" + cert, 65536) == entries.value(cert) &&
                matchingBridgeKey(entries.value(cert), readFile(addon + "/" + secret, 65536)),
                "This private update BAR was prepared for a different bridge identity.");
            entries.remove(cert); // Leave the installed identity files untouched.
            if (!retainedIdentity.contains(secret)) retainedIdentity << secret;
            retainedIdentity << cert;
        }
    }
    const QString launcher = addon + "/init/start.sh";
    if (!initial) require(readFile(launcher, 65536) == entries.value("init/start.sh"), "Bridge launcher migration requires separate recovery.");
    if (approval.isEmpty()) {
        report(QString("BCM_BRIDGE_PLAN ") + (initial ? "install" : "update") + " " + p.version);
        report("BCM_BRIDGE_OK " + QString::fromLatin1(catalog.payloadHash));
        close(lock);
        return;
    }
    require(approval == catalog.payloadHash, "The private BAR changed after review.");
    struct statvfs space;
    require(statvfs(State.toLocal8Bit().constData(), &space) == 0 &&
        qint64(space.f_bavail) * qint64(space.f_frsize) > p.size * 3 + 32LL * 1024 * 1024, "Insufficient storage for bridge rollback.");
    const QString transaction = State + "/bridge-" + QUuid::createUuid().toString().remove('{').remove('}');
    require(::mkdir(transaction.toLocal8Bit().constData(), 0700) == 0, "Cannot create private bridge transaction.");
    PreflightStaging staging(transaction);
    const QString native = transaction + "/native.zip";
    staging.files << native;
    const QString backup = transaction + "/previous";
    Entries permissionFiles;
    if (!initial) {
        foreach (QString file, entries.keys()) {
            const QString live = addon + "/" + file;
            if (!QFileInfo(live).isFile()) continue;
            const QString saved = backup + "/" + file;
            require(QDir().mkpath(QFileInfo(saved).absolutePath()), "Cannot prepare bridge rollback directory.");
            run("/bin/sh", QStringList() << "-c" << "cp -p " + quote(live) + " " + quote(saved));
        }
        entries.remove("init/start.sh"); // Keep the existing worker running until the next boot.
        // AutoRoot reads permission files from the installed directory, including
        // paths absent from the transient update archive.
        const QStringList controls = QStringList() << "init/perms" << "data/perms";
        foreach (QString control, controls) {
            if (!entries.contains(control)) continue;
            permissionFiles[control] = entries.value(control);
            const QString stage = control.section('/', 0, 0) + "/";
            QList<QByteArray> rows;
            foreach (QByteArray row, permissionFiles.value(control).split('\n')) {
                const QString path = stage + QString::fromLatin1(row.split(':').first().trimmed());
                if (path != "init/start.sh" && !retainedIdentity.contains(path)) rows << row;
            }
            QByteArray transient;
            foreach (QByteArray row, rows) {
                if (!transient.isEmpty()) transient += '\n';
                transient += row;
            }
            entries[control] = transient;
        }
    }
    writeArchive(native, entries, modes);
    writeFile(State + "/bridge-pending", transaction.toUtf8() + "\n");
    staging.keep = true;
    const QString suspended = transaction + "/start.sh";
    try {
        if (!initial) {
            require(QFile::rename(launcher, suspended), "Cannot suspend the existing bridge launcher.");
            const QString runtime = addon + "/init/neo-bridge";
            require(QFile::rename(runtime, transaction + "/previous-runtime"), "Cannot preserve the running bridge executable.");
        }
        const QString log = run(NativeInstaller, QStringList() << native, QByteArray(), -1, transaction + "/install.log");
        require(QRegExp("(^|[\\r\\n])[^\\r\\n]*(Error:|Warning:)", Qt::CaseInsensitive).indexIn(log) == -1,
            "Native installer reported a warning or error.");
        if (!initial) {
            require(QFile::rename(suspended, launcher), "Cannot restore the bridge launcher.");
            foreach (QString control, permissionFiles.keys())
                writeFile(addon + "/" + control, permissionFiles.value(control));
        }
        require(verify(resources, p) == "installed", "Installed bridge files or mappings failed verification.");
        writeFile(checkpoint + ".new", QByteArray::number(catalog.sequence) + " " + catalog.payloadHash + "\n");
        require(::rename((checkpoint + ".new").toLocal8Bit().constData(), checkpoint.toLocal8Bit().constData()) == 0,
                "Cannot record the private bridge release.");
        require(QFile::remove(State + "/bridge-pending"), "Cannot clear bridge transaction marker.");
        require(QFile::remove(native), "Cannot remove the decrypted staging archive.");
    } catch (const Failure &failure) {
        QFile::remove(native);
        if (QFileInfo(suspended).isFile() && !QFileInfo(launcher).exists()) QFile::rename(suspended, launcher);
        foreach (QString control, permissionFiles.keys()) {
            const QString saved = backup + "/" + control;
            if (QFileInfo(saved).isFile()) {
                try { writeFile(addon + "/" + control, readFile(saved, 65536)); }
                catch (const Failure &) { report("Cannot restore bridge permissions file " + control); }
            }
        }
        throw Failure(failure.message + " Bridge recovery files: " + transaction);
    }
    report(QString("BCM_BRIDGE_APPLIED ") + (initial ? "installed" : "restart"));
    close(lock);
}
static void installApplicationBAR(const QString &input, const QByteArray &approvedHash) {
    umask(0077);
    privateDirectory(State);
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists(), "Recover the interrupted patch update first.");
    requireNativeInstaller();
    const QString source = input + "/application.bar";
    regularParents(source);
    int descriptor = open(source.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    require(descriptor >= 0, "Cannot open the reviewed application BAR.");
    QFile selected;
    if (!selected.open(descriptor, QIODevice::ReadOnly, QFile::AutoCloseHandle)) {
        close(descriptor);
        throw Failure("Cannot read the reviewed application BAR.");
    }
    struct stat status;
    require(fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0 &&
        status.st_size <= MaxArchive, "The reviewed application BAR is unavailable or too large.");
    const QByteArray bytes = selected.read(MaxArchive + 1);
    require(bytes.size() == status.st_size,
        "The application BAR changed after review. Select it again.");
    selected.close();

    const QString id = "bcm-local-app-" + QUuid::createUuid().toString().remove('{').remove('}');
    const QString addon = "/var/addons/" + id;
    struct stat existing;
    require(lstat(addon.toLocal8Bit().constData(), &existing) == -1 && errno == ENOENT, "Application staging add-on already exists.");
    const QString transaction = State + "/" + id;
    require(::mkdir(transaction.toLocal8Bit().constData(), 0700) == 0, "Cannot create application staging directory.");
    PreflightStaging staging(transaction);
    const QString bar = transaction + "/application.bar";
    const QString wrapper = transaction + "/application.zip";
    staging.files << bar << wrapper;
    writeFile(bar, bytes);
    require(fileHash(bar) == approvedHash, "The application BAR changed after review. Select it again.");
    inspectApplicationBAR(bar);
    Entries entries;
    entries.insert("MANIFEST", ("Package-Id: " + id + "\n").toLatin1());
    entries.insert("pkg.bar", bytes);
    writeArchive(wrapper, entries, QMap<QString, int>());
    const QString log = run(NativeInstaller, QStringList() << wrapper, QByteArray(), -1);
    report(log.trimmed());
    const QString success = "SUD: success /pps/system/installer/upd/current/job." + id;
    require(log.split(QRegExp("[\\r\\n]+")).contains(success) &&
        QRegExp("(^|[\r\n])[^\r\n]*(Error:|Warning:)", Qt::CaseInsensitive).indexIn(log) == -1,
        "The handset application installer did not confirm success. Check the installation log.");
    report("BCM_APPLICATION_OK");
    close(lock);
}
static void processRelease(const QString &input, const QString &resources, const QStringList &selection,
                           const QByteArray &approval) {
    umask(0077); privateDirectory(State); privateDirectory(State + "/packages");
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists(),
        "A previous update was interrupted. Preserve its rollback backup and recover it before retrying.");
    requireNativeInstaller();
    QByteArray envelope = readFile(input + "/catalog.json", 1024 * 1024);
    Catalog catalog = parseCatalog(envelope, readFile(resources + "/release-key.pem", 16384));
    catalog.packages = selectPackages(catalog, selection);
    foreach (Package p, catalog.packages) require(missingAddon(p).isEmpty(), "Package " + p.name + " requires an existing configured " + missingAddon(p) + " addon.");
    checkCheckpoint(catalog);
    checkMappings(catalog.packages);
    struct statvfs space;
    qint64 download = 0; foreach (Package p, catalog.packages) download += p.size;
    require(statvfs(State.toLocal8Bit().constData(), &space) == 0 &&
        qint64(space.f_bavail) * qint64(space.f_frsize) > download * 3 + 512LL * 1024 * 1024, "Free at least 512 MiB plus three times the download size, then retry.");
    QString transaction = State + "/release-" + QString::number(catalog.sequence) + "-" + QString::number(QDateTime::currentDateTimeUtc().toTime_t()) + "-" + QString::number(getpid());
    require(!QFileInfo(transaction).exists(), "Transaction path already exists."); privateDirectory(transaction);
    PreflightStaging staging(transaction);
    staging.files << transaction + "/catalog.json";
    writeFile(transaction + "/catalog.json", envelope);
    QStringList plan;
    QMap<QString, QString> plannedStates;
    QSet<QString> migrations;
    // Copy into root-owned staging, then hash and inspect those copies. The app's
    // writable download files are never handed to the privileged installer.
    foreach (Package p, catalog.packages) {
        QString state = verify(resources, p); require(state == "installed" || state == "absent" || state == "different", "Invalid installed-state response.");
        plannedStates.insert(p.name, state);
        QString source = input + "/" + p.name + ".zip";
        QString target = transaction + "/" + p.name + ".zip";
        staging.files << target;
        require(QFileInfo(source).size() == p.size && QFile::copy(source, target), "Cannot stage package: " + p.name);
        require(QFileInfo(target).size() == p.size && fileHash(target) == p.sha256.toLatin1(), "Package checksum mismatch: " + p.name);
        QString id; Entries entries = readArchive(target, &id);
        require(id == p.id, "Package manifest identity mismatch.");
        checkSourceCoverage(p, entries);
        if (state == "installed") { plan << p.name + " keep"; continue; }
        Package outputs = p; outputs.verify = filteredProof(p, entries);
        bool baseline = outputs.verify.isEmpty() || verify(resources, outputs) == "installed";
        bool migrateBBID = patch2BBID(p, entries);
        if (migrateBBID) migrations.insert(p.name);
        preflight(p, entries, baseline, migrateBBID);
        plan << p.name + " " + (migrateBBID ? "migrate" : state == "absent" ? "install" : "update");
    }
    QByteArray planInput = catalog.payloadHash + "\n" + plan.join("\n").toUtf8();
    const QByteArray fingerprint = sha256(planInput);
    if (approval.isEmpty()) {
        foreach (QString line, plan) report("BCM_PLAN " + line);
        report("BCM_PLAN_OK " + QString::fromLatin1(fingerprint));
        return;
    }
    require(approval == fingerprint, "The update plan changed. Review it again before installing.");
    writeFile(State + "/pending.new", transaction.toUtf8() + "\n");
    require(::rename((State + "/pending.new").toLocal8Bit().constData(), (State + "/pending").toLocal8Bit().constData()) == 0, "Cannot record pending transaction.");
    staging.keep = true;
    report("Rollback backup: " + transaction);
    // All packages passed preflight before the first installed file is changed.
    foreach (Package p, catalog.packages) {
        const QString state = verify(resources, p);
        require(state == plannedStates.value(p.name), "Installed state changed during the update. Inspect the rollback log.");
        if (state == "installed") { savePackage(p); report("Already verified: " + p.name); continue; }
        QString id; QMap<QString, int> modes;
        Entries entries = readArchive(transaction + "/" + p.name + ".zip", &id, &modes);
        QString addon = "/var/addons/" + p.id, backup = transaction + "/backup-" + p.id;
        if (QFileInfo(addon).exists()) run("/bin/sh", QStringList() << "-c" << "cp -Rp " + quote(addon) + " " + quote(backup));
        QStringList suspended, replaced;
        bool detachedBBID = false;
        const QString savedBBID = transaction + "/patch2-eagent-msm8x60";
        try {
            Entries installedControls;
            foreach (QString control, QStringList() << "data/patch" << "data/links" << "init/patch" << "init/links" << "init/start.sh") {
                if (QFileInfo(addon + "/" + control).exists()) installedControls[control] = readFile(addon + "/" + control, 1024 * 1024);
            }
            if (migrations.contains(p.name)) {
                require(patch2BBID(p, entries), "Patch 2 BBID state changed after review.");
                detachPatch2BBID();
                detachedBBID = true;
                require(!QFileInfo(BBIDSource).isSymLink() && QFileInfo(BBIDSource).isFile() &&
                        fileHash(BBIDSource) == BBIDStockHash,
                        "The original BBID firmware file is unavailable or has an unexpected checksum.");
                require(QFile::rename(BBIDOutput, savedBBID), "Cannot preserve the previous BBID enrollment executable.");
                installedControls.remove("init/patch");
                report("Migrating the verified Patch 2 BBID recipe from stock firmware.");
            }
            QStringList reusable;
            entries = prepareReuse(entries, installedControls, &reusable);
            foreach (QString stage, reusable) {
                QString recipe = stage + "/patch", old = addon + "/" + recipe;
                require(readFile(old, 1024 * 1024) == installedControls[recipe], "Installed recipe changed after preflight.");
                require(QFile::rename(old, transaction + "/" + p.name + "-" + stage + "-patch"), "Cannot suspend unchanged recipe.");
                suspended << stage;
            }
            // Move changed ELF inodes aside before the native copy. Existing
            // processes can finish using their old inode without ETXTBSY, while
            // the package's own start.sh remains responsible for activation.
            for (Entries::const_iterator it = entries.begin(); it != entries.end(); ++it) {
                QString old = addon + "/" + it.key();
                if (!it.value().startsWith(QByteArray("\177ELF", 4)) || !QFileInfo(old).isFile()) continue;
                QString saved = transaction + "/replaced-" + p.id + "/" + it.key();
                require(QDir().mkpath(QFileInfo(saved).absolutePath()), "Cannot preserve running executable.");
                require(QFile::rename(old, saved), "Cannot preserve running executable: " + it.key());
                replaced << it.key();
            }
            QString prepared = transaction + "/native-" + p.name + ".zip"; writeArchive(prepared, entries, modes);
            report("Installing: " + p.name);
            QString log = run("/var/rootdata/installer", QStringList() << prepared, QByteArray(), -1, transaction + "/" + p.name + ".log");
            require(QRegExp("(^|[\\r\\n])[^\\r\\n]*(Error:|Warning:)", Qt::CaseInsensitive).indexIn(log) == -1, "Native installer reported a warning/error. Inspect the rollback log.");
            if (detachedBBID) {
                require(patch2BBIDLinks() && QFile::symLinkTarget(BBIDSource) == BBIDOutput &&
                        QFile::symLinkTarget(BBIDAlias) == BBIDOutput, "Unexpected BBID mappings after migration.");
                // AutoRoot appends the regenerated primary path to the prior link list.
                // Keep one entry for each of the two verified prefixes.
                writeFile(BBIDLinks, "\n#\nln:eagent-msm8x60:" + BBIDSource.toLatin1() +
                          "\nln:eagent-msm8x60:" + BBIDAlias.toLatin1() + "\n");
            }
            foreach (QString stage, suspended)
                require(QFile::rename(transaction + "/" + p.name + "-" + stage + "-patch", addon + "/" + stage + "/patch"), "Cannot restore native recipe; recovery is required.");
            suspended.clear();
            bool complete = false;
            for (int attempt = 0; attempt < 20; ++attempt) {
                if (verify(resources, p) == "installed") { complete = true; break; }
                ::sleep(1); // Existing adapters attach mappings asynchronously.
            }
            require(complete, "Installed content verification failed: " + p.name + ". Rollback backup retained.");
            report("Verified: " + p.name);
            savePackage(p);
            writeFile(transaction + "/completed-" + p.name, p.sha256.toLatin1() + "\n");
        } catch (...) {
            if (detachedBBID) {
                bool restored = true;
                if (QFileInfo(savedBBID).exists()) {
                    if (QFileInfo(BBIDOutput).exists())
                        restored = QFile::rename(BBIDOutput, transaction + "/failed-new-eagent-msm8x60");
                    if (restored) restored = QFile::rename(savedBBID, BBIDOutput);
                    if (restored) {
                        try {
                            foreach (QString name, QStringList() << "MANIFEST" << "data/bbidd.conf" << "data/eagent.conf"
                                     << "data/isrgrootx1.pem" << "data/links" << "data/perms" << "init/patch"
                                     << "init/links" << "init/perms" << "init/start.sh" << "init/trusted") {
                                const QString original = backup + "/" + name;
                                regularParents(original);
                                regularParents(addon + "/" + name);
                                require(QFileInfo(original).isFile(), "Missing previous BBID file.");
                                run("/bin/sh", QStringList() << "-c" << "cp -p " + quote(original) + " " + quote(addon + "/" + name));
                            }
                        } catch (const Failure &) { restored = false; }
                    }
                }
                if (!restorePatch2BBIDMapping() || !restored)
                    report("BBID recovery requires the rollback backup at " + transaction);
            }
            foreach (QString path, replaced) {
                QString destination = addon + "/" + path;
                if (!QFileInfo(destination).exists() && !QFile::rename(transaction + "/replaced-" + p.id + "/" + path, destination))
                    report("Recovery required: previous executable remains in " + transaction);
            }
            foreach (QString stage, suspended) {
                if (!QFile::rename(transaction + "/" + p.name + "-" + stage + "-patch", addon + "/" + stage + "/patch"))
                    report("Recovery required: native recipe remains in " + transaction);
            }
            throw;
        }
    }
    QStringList ready; ready << QString::fromLatin1(catalog.payloadHash);
    foreach (Package p, catalog.packages) ready << p.name;
    writeFile(transaction + "/commit-ready.new", (ready.join(" ") + "\n").toUtf8());
    require(QFile::rename(transaction + "/commit-ready.new", transaction + "/commit-ready"), "Cannot record verified completion.");
    commitRelease(catalog);
    cleanCommittedStaging(catalog, transaction);
    report("BCM_SUCCESS " + QString::number(catalog.sequence));
    close(lock);
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    signal(SIGPIPE, SIG_IGN); // Finish a journaled transaction if its UI disappears.
    try {
        QStringList args = app.arguments();
        QString resources = QCoreApplication::applicationDirPath() + "/config";
        require(geteuid() == 0 && getuid() == 0, "AutoRoot access is required to inspect and update packages.");
        if (args.size() == 2 && args[1] == "--recover") { recoverRelease(resources); return 0; }
        if (args.size() >= 3 && (args[1] == "--plan-bridge" || args[1] == "--install-bridge")) {
            const bool applying = args[1] == "--install-bridge";
            require(args.size() == (applying ? 4 : 3) && (!applying || QRegExp("[0-9a-f]{64}").exactMatch(args[3])),
                "A reviewed private bridge BAR is required.");
            privateBridge(QFileInfo(args[2]).absoluteFilePath(), resources, args.value(3).toLatin1());
            return 0;
        }
        if (args.size() == 4 && args[1] == "--install-bar") {
            require(QRegExp("[0-9a-f]{64}").exactMatch(args[3]), "A reviewed application BAR is required.");
            installApplicationBAR(QFileInfo(args[2]).absoluteFilePath(), args[3].toLatin1());
            return 0;
        }
        if (args.size() == 6 && args[1] == "--install-community") {
            installCommunity(QFileInfo(args[2]).absoluteFilePath(), args[3], args[4], args[5].toLatin1());
            return 0;
        }
        if (args.size() >= 3 && args[1] == "--status-community") {
            communityStatus(args.mid(2)); return 0;
        }
        if (args.size() == 3 && args[1] == "--uninstall-community") {
            uninstallCommunity(args[2]); return 0;
        }
        require(args.size() >= 3 && (args[1] == "--install" || args[1] == "--plan" || args[1] == "--status"),
            "BCM worker requires a status, review, install or recovery request.");
        QString input = QFileInfo(args[2]).absoluteFilePath();
        if (args[1] == "--status") {
            require(args.size() == 3, "Status does not accept package selections.");
            Catalog catalog = parseCatalog(readFile(input + "/catalog.json", 1024 * 1024), readFile(resources + "/release-key.pem", 16384));
            showStatus(catalog, resources);
        } else if (args[1] == "--plan") {
            processRelease(input, resources, args.mid(3), QByteArray());
        } else {
            require(QRegExp("[0-9a-f]{64}").exactMatch(args.value(3)), "A verified update plan is required before installing.");
            processRelease(input, resources, args.mid(4), args[3].toLatin1());
        }
        return 0;
    } catch (const Failure &failure) { report("BCM_ERROR " + failure.message); return 1; }
}
