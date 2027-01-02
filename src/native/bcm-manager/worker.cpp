// One-shot root worker. Uses the existing AutoRoot installer; no daemon or boot hook.
#include "catalog.hpp"
#include "known-releases.hpp"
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
static bool matchingCommunityCopy(const QString &source, const QString &destination) {
    if (!destination.startsWith("/pps/")) return fileHash(destination) == fileHash(source);
    // PPS serializes attributes in its own order when the object is read back.
    QFile object(destination);
    if (!object.open(QIODevice::ReadOnly)) return false;
    const QByteArray snapshot = object.read(65537);
    if (snapshot.isEmpty() || snapshot.size() > 65536) return false;
    QStringList expected = QString::fromUtf8(readFile(source, 65536)).split('\n', QString::SkipEmptyParts);
    QStringList actual = QString::fromUtf8(snapshot).split('\n', QString::SkipEmptyParts);
    expected.sort();
    actual.sort();
    return expected == actual;
}
static bool communityActivated(const QString &id) {
    const QString addon = "/var/addons/" + id;
    foreach (QString stage, QStringList() << "data" << "init") {
        const QString root = addon + "/" + stage;
        const QString recipePath = root + "/patch";
        if (QFileInfo(recipePath).isFile()) {
            QString source;
            foreach (QByteArray raw, readFile(recipePath, 1024 * 1024).split('\n')) {
                QByteArray line = raw.trimmed();
                if (line.startsWith('!')) line.remove(0, 1);
                if (line.startsWith('/')) {
                    source = root + "/" + QFileInfo(QString::fromUtf8(line)).fileName();
                    if (!QFileInfo(source).isFile()) return false;
                } else if (line.startsWith("0x")) {
                    QRegExp edit("^0x([0-9a-fA-F]+):\\s+0x[0-9a-fA-F]+\\s+0x([0-9a-fA-F]+)(\\s|$)");
                    if (source.isEmpty() || edit.indexIn(QString::fromLatin1(line)) != 0) return false;
                    bool offsetOk = false, byteOk = false;
                    const qint64 offset = edit.cap(1).toLongLong(&offsetOk, 16);
                    const int desired = edit.cap(2).toInt(&byteOk, 16);
                    QFile output(source);
                    if (!offsetOk || !byteOk || desired > 255 || !output.open(QIODevice::ReadOnly) ||
                        !output.seek(offset)) return false;
                    const QByteArray actual = output.read(1);
                    if (actual.size() != 1 || static_cast<unsigned char>(actual.at(0)) != desired) return false;
                }
            }
        }
        const QString links = root + "/links";
        if (!QFileInfo(links).isFile()) continue;
        foreach (QByteArray raw, readFile(links, 1024 * 1024).split('\n')) {
            const QString line = QString::fromUtf8(raw).trimmed();
            if (line.isEmpty() || line.startsWith('#')) continue;
            const QStringList parts = line.split(':');
            if (parts.size() != 3 || !safeName(parts[1]) || !parts[2].startsWith('/')) return false;
            const QString source = root + "/" + parts[1];
            if (!QFileInfo(source).isFile()) return false;
            if (parts[0] == "ln") {
                if (QFile::symLinkTarget(parts[2]) != source) return false;
            } else if (parts[0] == "cp") {
                if (!QFileInfo(parts[2]).isFile() || !matchingCommunityCopy(source, parts[2])) return false;
            } else return false;
        }
    }
    return true;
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
static int lockUpdates(bool restoring = false) {
    // A kernel lock is released on process exit, including a crash. The previous
    // transaction marker still blocks retries following an interrupted install.
    int lock = open((State + "/lock").toLocal8Bit().constData(), O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    require(lock >= 0, "Cannot lock updater.");
    struct flock region; memset(&region, 0, sizeof(region)); region.l_type = F_WRLCK; region.l_whence = SEEK_SET;
    require(fcntl(lock, F_SETLK, &region) != -1, "Another update is running.");
    if (!restoring) require(!QFileInfo(State + "/restore-pending").exists(),
        "A restore is interrupted. Recover it before changing packages.");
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
#ifdef BCM_TEST_PATHMGR
static const QString NativeInstaller = "/var/rootdata/test-installer";
static const int ActivationSeconds = 1;
static void requireNativeInstaller() {}
#else
static const QString NativeInstaller = "/var/rootdata/installer";
static const int ActivationSeconds = 30;
static void requireNativeInstaller() {
    require(fileHash(NativeInstaller) == "b5b98e0ad73c944810bd4d9135386f9d83b01a630fcbd077d9c2a2de9b65e740",
        "The matching staged AutoRoot v4 installer is required.");
}
#endif

static bool removalNeedsRecovery(const QString &id) {
    const QString addon = "/var/addons/" + id;
    QDir state(State);
    const QStringList backups = state.entryList(QStringList() << ("removed-" + id + "-*"),
        QDir::Dirs | QDir::NoSymLinks, QDir::Name | QDir::Reversed);
    if (backups.isEmpty()) return false;
    const QString backup = state.absoluteFilePath(backups.first());
    foreach (QString name, QStringList() << "data/links" << "init/links" << "data/prefixes") {
        const QString path = backup + "/" + name;
        if (!QFileInfo(path).isFile()) continue;
        regularParents(path);
        foreach (QByteArray entry, readFile(path, 1024 * 1024).split('\n')) {
            const QStringList fields = QString::fromUtf8(entry.trimmed()).split(':');
            if (fields.size() != 3 || !fields[2].startsWith('/')) continue;
            const QFileInfo target(fields[2]);
            if (fields[0] == "ln" && !target.exists() && target.symLinkTarget().startsWith(addon + "/")) return true;
            // Restoring file aliases does not restore a carrier PPS object the
            // package copied. Shared CA files are intentionally outside this check.
            if (fields[0] == "cp" && safeName(fields[1]) &&
                fields[2].startsWith("/pps/services/carrier_config/") && QDir::cleanPath(fields[2]) == fields[2]) {
                const QString source = QFileInfo(path).absolutePath() + "/" + fields[1];
                if (QFileInfo(source).isFile() && target.isFile()) {
                    regularParents(source);
                    if (matchingCommunityCopy(source, fields[2])) return true;
                }
            }
        }
    }
    return false;
}

struct RestoreLink {
    QString path, overlay;
    QByteArray hash;
    unsigned uid, gid, mode;
};
static const QString RestoreRecords = State + "/restore-originals";
static const QString CommunityDependencies = State + "/community-dependencies";
static const QString RestorePending = State + "/restore-pending";

static void durableRecord(const QString &path, const QByteArray &contents) {
    regularParents(path + ".new");
    QFile file(path + ".new");
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
        file.write(contents) == contents.size() && file.flush() && fsync(file.handle()) == 0,
        "Cannot save restore record: " + path);
    file.close();
    require(::rename((path + ".new").toLocal8Bit().constData(), path.toLocal8Bit().constData()) == 0,
        "Cannot publish restore record: " + path);
}

static bool originalFile(const QString &path, struct stat *info) {
    return lstat(path.toLocal8Bit().constData(), info) == 0 && S_ISREG(info->st_mode) &&
        info->st_size > 0 && info->st_size <= MaxArchive;
}
static bool originalMatches(const RestoreLink &link) {
    struct stat info;
    return originalFile(link.path, &info) && static_cast<unsigned>(info.st_uid) == link.uid &&
        static_cast<unsigned>(info.st_gid) == link.gid &&
        static_cast<unsigned>(info.st_mode & 07777) == link.mode && fileHash(link.path) == link.hash;
}
static QString restoreSnapshot(const QString &id, const QByteArray &record) {
    return RestoreRecords + "/" + id + "-" + QString::fromLatin1(sha256(record));
}

static QMap<QString, QString> restoreAliases(const QString &id, const Entries &entries) {
    // Only mapped files with a pre-install regular original can be restored.
    // BAR installs, copies, generated aliases and startup scripts need their
    // own recovery transaction and are deliberately outside this format.
    QMap<QString, QString> aliases;
    if (entries.contains("pkg.bar")) return aliases;
    foreach (QString stage, QStringList() << "data" << "init") {
        foreach (QString control, QStringList() << "patch" << "prefixes" << "start.sh" << "trusted" << "perms")
            if (entries.contains(stage + "/" + control)) return QMap<QString, QString>();
        foreach (QByteArray entry, entries.value(stage + "/links").split('\n')) {
            entry = entry.trimmed();
            if (entry.isEmpty() || entry.startsWith('#')) continue;
            const QStringList pieces = QString::fromUtf8(entry).split(':');
            if (pieces.size() != 3 || pieces[0] != "ln" || !safeName(pieces[1]) ||
                !firmwareSourcePath(pieces[2]) || aliases.contains(pieces[2]) ||
                !entries.contains(stage + "/" + pieces[1])) return QMap<QString, QString>();
            aliases.insert(pieces[2], "/var/addons/" + id + "/" + stage + "/" + pieces[1]);
        }
    }
    return aliases;
}

static QByteArray captureOriginals(const QString &id, const QString &version, const Entries &entries,
                                  const QString &transaction) {
    const QMap<QString, QString> aliases = restoreAliases(id, entries);
    if (aliases.isEmpty()) return QByteArray();
    const QString snapshot = transaction + "/original-files";
    privateDirectory(snapshot);
    QByteArray record = "BCM-RESTORE-1 " + id.toUtf8() + " " + version.toUtf8() + "\n";
    for (QMap<QString, QString>::const_iterator it = aliases.begin(); it != aliases.end(); ++it) {
        struct stat info;
        if (!originalFile(it.key(), &info) || overlay(it.key())) return QByteArray();
        const QByteArray digest = fileHash(it.key());
        const QString copy = snapshot + "/" + QString::fromLatin1(digest);
        if (!QFileInfo(copy).exists()) {
            const QByteArray payload = readFile(it.key(), MaxArchive);
            require(sha256(payload) == digest, "The original file changed while recording it: " + it.key());
            durableRecord(copy, payload);
        }
        record += it.key().toUtf8() + " " + it.value().toUtf8() + " " + digest + " " +
            QByteArray::number(info.st_uid) + " " + QByteArray::number(info.st_gid) + " " +
            QByteArray::number(info.st_mode & 07777) + "\n";
    }
    return record;
}

// Replacing an installed add-on. The native installer reads a stock file through
// any live mapping, so an installed package is detached and moved aside first;
// the installer then always starts from the verified original file.
#ifdef __QNXNTO__
static bool mapPath(const QString &target, const QString &path) {
    return pathmgr_symlink(target.toLocal8Bit().constData(), path.toLocal8Bit().constData()) == 0;
}
static bool unmapPath(const QString &path) { return pathmgr_unlink(path.toLocal8Bit().constData()) == 0; }
#elif defined(BCM_TEST_PATHMGR)
// Host tests keep the covered file beside its mapping.
static bool mapPath(const QString &target, const QString &path) {
    if (QFileInfo(path).exists() && !QFile::rename(path, path + ".under")) return false;
    return ::symlink(target.toLocal8Bit().constData(), path.toLocal8Bit().constData()) == 0;
}
static bool unmapPath(const QString &path) {
    return ::unlink(path.toLocal8Bit().constData()) == 0 &&
        (!QFileInfo(path + ".under").exists() || QFile::rename(path + ".under", path));
}
#else
static bool mapPath(const QString &, const QString &) { return false; }
static bool unmapPath(const QString &) { return false; }
#endif

struct StockFile { const char *path; const char *sha256; };
// Stock files of firmware 10.3.3.3216 that published recipes patch.
static const StockFile StockFiles[] = {
    { "/base/usr/sbin/eagent-msm8x60", "8ac710039de2935901b9f3ad4a3a41be2636b79071bde1c02e6d2033e795ae02" },
    { "/base/bin/rimlocp", "123f4a2d2154570dceb71c275382e78d8f33989ba7325ccd27b729aeecf185fb" },
    { "/base/usr/lib/libnbbase.so", "7cb8de8eed3c17833acdd5a61007580530b54992e1ba9971d52fb21fd8cebb09" },
    { "/apps/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/native/assets/Components/WeatherProviderLink.qml",
      "cb5f7d112c6854378a6a206d4a0cf76f0de8417ef542ad57231ba4db83471fcb" },
    { "/apps/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/native/assets/Components/LocationDropDown.qml",
      "97fec68106cf5d81ba653d99fb70778199c6776ae371c8bc6f90701e6de6c84a" },
    { "/apps/sys.appworld.gYABgNSvaLtte_snIx7wjRsOcyM/native/AppWorldDownloader",
      "94f1a834ae4fc1caf7f14164fa533b10877f461c82ddf9b7deb3aa9a1eb8d658" },
    { "/apps/sys.appworld.gYABgNSvaLtte_snIx7wjRsOcyM/native/libAppWorldStoreFront.so.1.0.0",
      "4b8b8751335decda04f7ff2b9076d287c7dd5f7a330fd48b4f7a2ca0212f223d" },
#ifdef BCM_TEST_PATHMGR
    { "/apps/sys.bcm-replace-test/native/known.qml", "5960be4583562c5db81c16e53778ce7bb69cc16884b9c7c3c21c3ac4504e6fa6" },
#endif
    { 0, 0 }
};
static QByteArray stockHash(const QString &path) {
#ifndef BCM_TEST_PATHMGR
    QFile version("/base/etc/os.version");
    if (!version.open(QIODevice::ReadOnly) || version.read(64).trimmed() != "10.3.3.3216") return QByteArray();
#endif
    for (const StockFile *file = StockFiles; file->path; ++file)
        if (path == QLatin1String(file->path)) return file->sha256;
    return QByteArray();
}

struct RecipeEdit { qint64 offset; char expected, desired; };
struct RecipeFile {
    QString source, output; // output is relative to the add-on directory
    bool generated;         // '!' recipes write an output without mapping it
    QList<RecipeEdit> edits;
};
static QList<RecipeFile> readRecipes(const QString &addon) {
    QList<RecipeFile> files;
    foreach (QString stage, QStringList() << "data" << "init") {
        const QString path = addon + "/" + stage + "/patch";
        if (!QFileInfo(path).isFile()) continue;
        foreach (QByteArray line, readFile(path, 1024 * 1024).split('\n')) {
            line = line.trimmed();
            const bool generated = line.startsWith('!');
            if (generated) line.remove(0, 1);
            if (line.startsWith('/')) {
                RecipeFile file;
                file.source = QString::fromUtf8(line); file.generated = generated;
                file.output = stage + "/" + QFileInfo(file.source).fileName();
                files << file;
            } else if (line.startsWith("0x")) {
                QRegExp edit("^0x([0-9a-fA-F]+):\\s+0x([0-9a-fA-F]{1,2})\\s+0x([0-9a-fA-F]{1,2})(\\s|$)");
                require(!files.isEmpty() && edit.indexIn(QString::fromLatin1(line)) == 0, "Unreadable installed recipe: " + path);
                RecipeEdit change;
                change.offset = edit.cap(1).toLongLong(0, 16);
                change.expected = char(edit.cap(2).toInt(0, 16));
                change.desired = char(edit.cap(3).toInt(0, 16));
                files.last().edits << change;
            }
        }
    }
    return files;
}
static bool isStock(const RecipeFile &recipe, const QByteArray &body) {
    const QByteArray expected = stockHash(recipe.source);
    if (!expected.isEmpty()) return sha256(body) == expected;
    foreach (RecipeEdit edit, recipe.edits)
        if (edit.offset >= body.size() || body.at(int(edit.offset)) != edit.expected) return false;
    return !body.isEmpty();
}
// Undo the recipe on its own output. The result is the stock file only when
// the output is undamaged, which also makes this the full-file damage check.
static bool stockFromOutput(const RecipeFile &recipe, const QString &output, QByteArray *stock) {
    if (!QFileInfo(output).isFile()) return false;
    *stock = readFile(output, MaxArchive);
    foreach (RecipeEdit edit, recipe.edits) {
        if (edit.offset >= stock->size() || stock->at(int(edit.offset)) != edit.desired) return false;
        (*stock)[int(edit.offset)] = edit.expected;
    }
    return isStock(recipe, *stock);
}
static QMap<QString, QString> declaredMappings(const QString &id) {
    const QString addon = "/var/addons/" + id;
    QMap<QString, QString> mappings;
    foreach (RecipeFile recipe, readRecipes(addon))
        if (!recipe.generated) mappings.insert(recipe.source, addon + "/" + recipe.output);
    foreach (QString declaration, QStringList() << "data/links" << "init/links" << "data/prefixes") {
        const QString path = addon + "/" + declaration;
        if (!QFileInfo(path).isFile()) continue;
        foreach (QByteArray entry, readFile(path, 1024 * 1024).split('\n')) {
            const QStringList fields = QString::fromUtf8(entry.trimmed()).split(':');
            if (fields.size() != 3 || fields[0] != "ln") continue;
            require(fields[2].startsWith('/') && QDir::cleanPath(fields[2]) == fields[2] &&
                !fields[1].split('/').contains(".."), "Unsafe installed mapping: " + fields[2]);
            mappings.insert(fields[2], addon + "/" + declaration.section('/', 0, 0) + "/" + fields[1]);
        }
    }
    return mappings;
}
static QString knownReleaseVersion(const QString &id);
static QString installedVersion(const QString &id) {
    QString version;
    foreach (QByteArray line, readFile("/var/addons/" + id + "/MANIFEST", 65536).split('\n'))
        if (line.startsWith("Package-Version: ")) version = QString::fromUtf8(line.mid(17)).trimmed();
    if (!safeName(version) || version == "-") version = knownReleaseVersion(id);
    return safeName(version) ? version : QString("unknown");
}
static bool reachableByApps(const QString &addon, const QString &file) {
    struct stat info;
    for (QString path = QFileInfo(file).absolutePath(); path.startsWith(addon); path = QFileInfo(path).absolutePath())
        if (stat(path.toLocal8Bit().constData(), &info) != 0 || !(info.st_mode & S_IXOTH)) return false;
    return true;
}
static bool communityIntact(const QString &id) {
    if (!communityActivated(id)) return false;
    const QString addon = "/var/addons/" + id;
    foreach (RecipeFile recipe, readRecipes(addon)) {
        QByteArray stock;
        if (!stockFromOutput(recipe, addon + "/" + recipe.output, &stock)) return false;
    }
    const QMap<QString, QString> mappings = declaredMappings(id);
    for (QMap<QString, QString>::const_iterator it = mappings.begin(); it != mappings.end(); ++it)
        if (QFile::symLinkTarget(it.key()) != it.value() || !reachableByApps(addon, it.value())) return false;
    const QString version = installedVersion(id);
    for (const KnownReleaseFile *file = KnownReleaseFiles; file->id; ++file) {
        if (id != QLatin1String(file->id) || version != QLatin1String(file->version)) continue;
        const QString path = addon + "/" + QLatin1String(file->path);
        if (!QFileInfo(path).isFile() || fileHash(path) != QByteArray(file->sha256)) return false;
    }
    return true;
}
static bool installedMatches(const QString &id, const Entries &entries) {
    const QString addon = "/var/addons/" + id;
    for (Entries::const_iterator it = entries.begin(); it != entries.end(); ++it) {
        if (!it.key().startsWith("data/") && !it.key().startsWith("init/")) continue;
        const QString path = addon + "/" + it.key();
        if (QFileInfo(path).isDir()) continue;
        if (!QFileInfo(path).isFile()) return false;
        const QByteArray body = readFile(path, MaxArchive);
        // The native installer appends the links it generates from a recipe.
        if (it.key().endsWith("/links") ? !body.startsWith(it.value()) : body != it.value()) return false;
    }
    return true;
}

struct Replacement {
    QString id, backup;
    QMap<QString, QString> attached;
    bool stopped;
    Replacement() : stopped(false) {}
};
static bool rollbackReplacement(const Replacement &change) {
    const QString addon = "/var/addons/" + change.id, backup = State + "/" + change.backup;
    if (QFileInfo(backup).isDir()) {
        if (QFileInfo(addon).exists()) {
            const QMap<QString, QString> partial = declaredMappings(change.id);
            for (QMap<QString, QString>::const_iterator it = partial.begin(); it != partial.end(); ++it)
                for (int i = 0; i < 8 && QFile::symLinkTarget(it.key()) == it.value(); ++i)
                    if (!unmapPath(it.key())) return false;
            const QString failed = State + "/failed-" + change.backup;
            if (QFileInfo(failed).exists() || !QDir().rename(addon, failed)) return false;
        }
        if (!QDir().rename(backup, addon)) return false;
    }
    if (!QFileInfo(addon + "/MANIFEST").isFile()) return false;
    for (QMap<QString, QString>::const_iterator it = change.attached.begin(); it != change.attached.end(); ++it)
        if (QFile::symLinkTarget(it.key()) != it.value() &&
            ((!QFile::symLinkTarget(it.key()).isEmpty() && !unmapPath(it.key())) || !mapPath(it.value(), it.key()) || QFile::symLinkTarget(it.key()) != it.value())) return false;
    return QFile::remove(RestorePending);
}
static void stopAddonProcesses(Replacement *change) {
    // Programs started from the add-on keep running after it moves. Services
    // that only use a mapped file are restarted by start.sh or the next boot.
    const QString listing = run("/bin/sh", QStringList() << "-c" <<
        "for p in /proc/[0-9]*; do e=$(cat $p/exefile 2>/dev/null) || continue; "
        "case \"$e\" in /var/addons/" + change->id + "/*) echo \"${p#/proc/}\";; esac; done; exit 0");
    foreach (QString line, listing.split('\n', QString::SkipEmptyParts)) {
        bool ok = false; const int pid = line.trimmed().toInt(&ok);
        if (ok && pid > 1 && pid != getpid() && ::kill(pid, SIGTERM) == 0) change->stopped = true;
    }
}
static void detachForReplacement(Replacement *change, const QString &kind) {
    const QString addon = "/var/addons/" + change->id;
    regularParents(addon);
    const QMap<QString, QString> declared = declaredMappings(change->id);
    for (QMap<QString, QString>::const_iterator it = declared.begin(); it != declared.end(); ++it) {
        const QString target = QFile::symLinkTarget(it.key());
        if (target == it.value()) change->attached.insert(it.key(), it.value());
        else require(!target.startsWith("/var/addons/"), "Another add-on owns this mapping: " + it.key());
    }
    change->backup = kind + "-" + change->id + "-" + QString::number(QDateTime::currentDateTimeUtc().toTime_t()) +
        "-" + QString::number(getpid());
    require(!QFileInfo(State + "/" + change->backup).exists(), "The package backup already exists.");
    QByteArray journal = "BCM-REPLACE-1 " + change->id.toUtf8() + " " + change->backup.toUtf8() + "\n";
    for (QMap<QString, QString>::const_iterator it = change->attached.begin(); it != change->attached.end(); ++it)
        journal += it.key().toUtf8() + " " + it.value().toUtf8() + "\n";
    durableRecord(RestorePending, journal);
    stopAddonProcesses(change);
    for (QMap<QString, QString>::const_iterator it = change->attached.begin(); it != change->attached.end(); ++it) {
        for (int i = 0; i < 8 && QFile::symLinkTarget(it.key()) == it.value(); ++i)
            require(unmapPath(it.key()), "Could not detach the mapping: " + it.key());
        require(QFile::symLinkTarget(it.key()) != it.value(), "The mapping is still attached: " + it.key());
    }
    require(QDir().rename(addon, State + "/" + change->backup), "Could not move the installed package aside.");
}
static void writeStock(const QString &path, const QByteArray &body, const QString &backup) {
    regularParents(QFileInfo(path).absolutePath());
    struct stat info;
    mode_t mode = 0640;
    if (lstat(path.toLocal8Bit().constData(), &info) == 0) {
        require(S_ISREG(info.st_mode), "The original file location is not a regular file: " + path);
        mode = info.st_mode & 07777;
        require(QFile::copy(path, backup + "/replaced-" + QFileInfo(path).fileName()), "Cannot keep the damaged file: " + path);
    } else {
        // An application owns its directory and every file the OS unpacked in it.
        require(errno == ENOENT && stat(QFileInfo(path).absolutePath().toLocal8Bit().constData(), &info) == 0,
            "The application folder is missing: " + path);
        if (body.startsWith("\177ELF")) mode = 0750;
    }
    QTemporaryFile output(path + ".bcm-stock-XXXXXX");
    require(output.open() && output.write(body) == body.size() && output.flush() &&
        fchown(output.handle(), info.st_uid, info.st_gid) == 0 && fchmod(output.handle(), mode) == 0 &&
        fsync(output.handle()) == 0 &&
        ::rename(output.fileName().toLocal8Bit().constData(), path.toLocal8Bit().constData()) == 0,
        "Could not restore the original file: " + path);
    output.setAutoRemove(false);
}
static void restoreMissingFile(const RestoreLink &link, const QString &snapshot);
static QList<RestoreLink> readRestoreLinks(const QString &id, const QByteArray &record, QString *version);
static void restoreStockFiles(const Replacement &change, const QByteArray &bar) {
    const QString backup = State + "/" + change.backup;
    const QString recorded = RestoreRecords + "/" + change.id;
    if (QFileInfo(recorded).isFile()) {
        QString version;
        const QByteArray record = readFile(recorded, 65536);
        foreach (RestoreLink link, readRestoreLinks(change.id, record, &version)) {
            if (!change.attached.contains(link.path)) continue;
            restoreMissingFile(link, restoreSnapshot(change.id, record));
            require(originalMatches(link), "The original file could not be verified: " + link.path);
        }
    }
    QMap<QString, RecipeFile> recipes;
    foreach (RecipeFile recipe, readRecipes(backup)) recipes.insert(recipe.source, recipe);
    QStringList paths = change.attached.keys(), members;
    foreach (QString source, recipes.keys()) if (!paths.contains(source)) paths << source;
    foreach (QString path, paths) if (path.startsWith("/apps/")) members << path.section('/', 3);
    const Entries originals = readBarMembers(bar, members);
    foreach (QString path, paths) {
        const bool present = QFileInfo(path).isFile();
        const QByteArray packed = path.startsWith("/apps/") ? originals.value(path.section('/', 3)) : QByteArray();
        if (!recipes.contains(path)) {
            if (present) continue;
            // /base is read-only, so a file missing there was added by the package
            // (stock firmware has no eagent.conf). Applications can lose theirs.
            if (!packed.isEmpty()) { writeStock(path, packed, backup); continue; }
            // The OS links eagent to its model-specific binary once per boot, and
            // mapping the alias replaces that link. Put it back the same way.
            foreach (RecipeFile recipe, recipes)
                if (!recipe.generated && change.attached.value(path) == "/var/addons/" + change.id + "/" + recipe.output)
                    require(mapPath(recipe.source, path) && QFile::symLinkTarget(path) == recipe.source,
                        "Could not restore the system link: " + path);
            continue;
        }
        const RecipeFile recipe = recipes.value(path);
        if (present && isStock(recipe, readFile(path, MaxArchive))) continue;
        QByteArray stock = packed;
        require(!path.startsWith("/base/"), "This firmware's original file is different: " + path);
        if (stock.isEmpty() || !isStock(recipe, stock))
            require(stockFromOutput(recipe, backup + "/" + recipe.output, &stock),
                "The original file is missing and could not be rebuilt: " + path);
        writeStock(path, stock, backup);
    }
}
static void ensureApplicationInstaller(const QString &id) {
#ifdef __QNXNTO__
    // The OS starts its application installer on demand and can miss a request,
    // which leaves the native installer waiting forever. Start the stock service
    // when this request is still untouched after 20 seconds.
    run("/bin/sh", QStringList() << "-c" << "( unset LD_LIBRARY_PATH; sleep 20; job=/pps/system/installer/upd/current/job." + id +
        "; test -f $job || exit 0; grep -qE '^(attempt|result):' $job && exit 0; "
        "pidin a | grep -v grep | grep -q /usr/sbin/sud.py || on -d /base/usr/sbin/sud.sh ) </dev/null >/dev/null 2>&1 &");
#else
    Q_UNUSED(id);
#endif
}
static void keepDeviceState(const Replacement &change) {
    foreach (QString stage, QStringList() << "data" << "init") {
        const QString kept = State + "/" + change.backup + "/" + stage + "/private";
        if (!QFileInfo(kept).isDir()) continue;
        const QString target = "/var/addons/" + change.id + "/" + stage;
        umask(0022);
        const bool created = QDir().mkpath(target);
        umask(0077);
        require(created, "Cannot prepare the add-on folder.");
        run("/bin/cp", QStringList() << "-Rp" << kept << target + "/");
    }
}
static void pruneBackups(const Replacement &change) {
    // Keep one rollback copy per package, otherwise repeated updates fill storage.
    const QRegExp owned("(previous|failed-previous)-" + QRegExp::escape(change.id) + "-[0-9]+-[0-9]+");
    foreach (QString name, QDir(State).entryList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot))
        if (name != change.backup && owned.exactMatch(name))
            run("/bin/rm", QStringList() << "-rf" << State + "/" + name);
}
static void recoverReplacement(const QByteArray &journal) {
    QList<QByteArray> lines = journal.trimmed().split('\n');
    const QList<QByteArray> header = lines.takeFirst().split(' ');
    Replacement change;
    change.id = QString::fromUtf8(header.value(1)); change.backup = QString::fromUtf8(header.value(2));
    require(header.size() == 3 && safeName(change.id) &&
        QRegExp("(previous|removed)-" + QRegExp::escape(change.id) + "-[0-9]+-[0-9]+").exactMatch(change.backup),
        "Invalid interrupted update record.");
    foreach (QByteArray line, lines) {
        const QStringList fields = QString::fromUtf8(line).split(' ');
        require(fields.size() == 2 && fields[0].startsWith('/') && QDir::cleanPath(fields[0]) == fields[0] &&
            fields[1].startsWith("/var/addons/" + change.id + "/") && QDir::cleanPath(fields[1]) == fields[1],
            "Invalid interrupted update mapping.");
        change.attached.insert(fields[0], fields[1]);
    }
    require(rollbackReplacement(change), "Could not put the previous version back. The recovery record is still available.");
}

static void installCommunity(const QString &input, const QString &id, const QString &version,
                             const QByteArray &digest, const QStringList &prerequisites) {
    umask(0077);
    require(safeName(id) && safeName(version) && QRegExp("[0-9a-f]{64}").exactMatch(QString::fromLatin1(digest)),
        "Invalid community add-on request.");
    privateDirectory(State); privateDirectory(State + "/packages");
    int lock = lockUpdates();
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists(),
        "Recover the interrupted update before installing an add-on.");
    requireNativeInstaller();
    Package package; package.id = id; package.name = id;
    foreach (QString prerequisite, prerequisites) {
        require(safeName(prerequisite) && prerequisite != id, "Invalid community add-on prerequisite.");
        if (prerequisite == "neo-bridge") {
            package.requiredAddons << prerequisite;
            require(missingAddon(package).isEmpty(), "This package requires a configured Neo Bridge on this handset.");
        } else {
            require(QFileInfo("/var/addons/" + prerequisite + "/MANIFEST").isFile() && communityActivated(prerequisite),
                "Required add-on is missing or incomplete: " + prerequisite);
        }
    }
    const QString addon = "/var/addons/" + id;
    require(id != "bcm-manager" && id != "neo-bridge", "This package has its own update path.");
    const bool replacing = QFileInfo(addon + "/MANIFEST").isFile();
    if (replacing) {
        const QString current = installedVersion(id);
        require(!validVersion(current) || !validVersion(version) || versionAtLeast(version, current),
            "A newer version is already installed: " + current + ".");
    }
    require(!removalNeedsRecovery(id), "A previous removal left mappings or configuration. Restore the originals before reinstalling.");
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
    if (replacing && installedVersion(id) == version && installedMatches(id, entries) && communityIntact(id)) {
        report("BCM_COMMUNITY_CURRENT " + id);
        report("Every installed file and mapping was verified. Nothing was changed.");
        report("BCM_COMMUNITY_OK " + id + " " + version);
        close(lock);
        return;
    }
    Replacement change; change.id = id;
    try {
    if (replacing) {
        report("Keeping the installed version as a backup and restoring the original files.");
        detachForReplacement(&change, "previous");
        restoreStockFiles(change, entries.value("pkg.bar"));
    }
    preflight(package, entries, false, false);
    if (replacing) keepDeviceState(change);
    staging.keep = true;
    privateDirectory(CommunityDependencies);
    durableRecord(CommunityDependencies + "/" + id, prerequisites.join("\n").toUtf8());
    const QByteArray originals = captureOriginals(id, version, entries, transaction);
    if (!originals.isEmpty()) durableRecord(transaction + "/originals", originals);
    report("Installing community add-on: " + id + " " + version);
    // Apps run under their own accounts and must be able to open the mapped files,
    // so the package folders cannot inherit this worker's private mask.
    umask(0022);
    if (entries.contains("pkg.bar")) ensureApplicationInstaller(id);
    const QString log = run(NativeInstaller, QStringList() << staged, QByteArray(), -1, transaction + "/install.log");
    umask(0077);
    require(QRegExp("(^|[\\r\\n])[^\\r\\n]*(Error:|Warning:)", Qt::CaseInsensitive).indexIn(log) == -1,
        "The native installer reported an error. Inspect " + transaction + "/install.log.");
    require(QRegExp("(^|[\\r\\n])[^\\r\\n]*Installation completed successfully\\.([\\r\\n]|$)").indexIn(log) >= 0,
        "The native installer did not confirm completion. Inspect " + transaction + "/install.log.");
    require(QFileInfo(addon + "/MANIFEST").isFile() &&
        readFile(addon + "/MANIFEST", 65536).split('\n').contains("Package-Version: " + version.toUtf8()),
        "Installed add-on version could not be verified. Inspect " + transaction + ".");
    foreach (QString stage, QStringList() << "data" << "init") {
        const QString recipe = stage + "/patch";
        if (entries.contains(recipe)) {
            require(QFileInfo(addon + "/" + recipe).isFile() &&
                readFile(addon + "/" + recipe, 1024 * 1024) == entries.value(recipe),
                "Installed add-on recipe is missing or different. Inspect " + transaction + ".");
        }
    }
    // The installer starts init/start.sh in the background; App World attaches its files there.
    bool intact = communityIntact(id);
    for (int i = 0; !intact && i < ActivationSeconds; ++i) { sleep(1); intact = communityIntact(id); }
    require(intact, "Installed add-on files or mappings are incomplete. Inspect " + transaction + ".");
    privateDirectory(RestoreRecords);
    if (!originals.isEmpty()) {
        const QString snapshot = restoreSnapshot(id, originals);
        if (!QFileInfo(snapshot).exists())
            require(QDir().rename(transaction + "/original-files", snapshot), "Cannot retain original file bytes.");
        durableRecord(RestoreRecords + "/" + id, originals);
    }
    else if (QFileInfo(RestoreRecords + "/" + id).exists())
        require(QFile::remove(RestoreRecords + "/" + id), "Cannot clear the old restore record.");
    if (replacing) require(QFile::remove(RestorePending), "The update finished, but its recovery record could not be cleared.");
    } catch (const Failure &failure) {
        if (!replacing || !QFileInfo(RestorePending).exists()) throw;
        if (!rollbackReplacement(change)) throw Failure(failure.message + "\nRecovery required. The previous version is kept.");
        throw Failure(failure.message + "\nThe previous version was put back." +
            (change.stopped ? " Restart the phone to start its service again." : ""));
    }
    if (replacing) pruneBackups(change);
    report("BCM_COMMUNITY_OK " + id + " " + version);
    close(lock);
}
static QString knownReleaseVersion(const QString &id) {
    // Packages from before Package-Version was recorded are named only when every
    // installed file matches one published release. A republished payload matches
    // several; the oldest is the honest answer and still offers the update.
    QString current;
    bool matches = false;
    for (const KnownReleaseFile *file = KnownReleaseFiles; file->id; ++file) {
        if (id != QLatin1String(file->id)) continue;
        if (current != QLatin1String(file->version)) {
            if (matches) return current;
            current = QLatin1String(file->version);
            matches = true;
        }
        const QString path = "/var/addons/" + id + "/" + QLatin1String(file->path);
        if (matches && (!QFileInfo(path).isFile() || fileHash(path) != QByteArray(file->sha256))) matches = false;
    }
    return matches ? current : QString();
}
static void communityStatus(const QStringList &ids) {
    if (QFileInfo(RestorePending).exists()) report("BCM_COMMUNITY_RESTORE_PENDING");
    foreach (QString id, ids) {
        require(safeName(id), "Invalid community add-on ID.");
        if (id == "neo-bridge") {
            Package package;
            package.requiredAddons << id;
            report("BCM_COMMUNITY_STATUS neo-bridge " + QString(missingAddon(package).isEmpty() ? "configured" : "-"));
            continue;
        }
        const QString path = "/var/addons/" + id + "/MANIFEST";
        QString version = "-";
        if (QFileInfo(path).isFile()) {
            regularParents(path);
            foreach (QByteArray line, readFile(path, 65536).split('\n')) if (line.startsWith("Package-Version: ")) {
                version = QString::fromUtf8(line.mid(17)).trimmed();
            }
            if (!safeName(version) || version == "-") version = knownReleaseVersion(id);
            if (!safeName(version)) version = "unknown";
            if (!communityIntact(id)) version = "!r";
        } else if (removalNeedsRecovery(id)) version = "!";
        report("BCM_COMMUNITY_STATUS " + id + " " + version);
    }
}
static QList<RestoreLink> readRestoreLinks(const QString &id, const QByteArray &record, QString *version) {
    QList<QByteArray> lines = record.trimmed().split('\n');
    const QList<QByteArray> header = lines.takeFirst().split(' ');
    require(header.size() == 3 && header[0] == "BCM-RESTORE-1" && header[1] == id.toUtf8() &&
        safeName(QString::fromUtf8(header[2])) && !lines.isEmpty(), "Invalid original-file record.");
    *version = QString::fromUtf8(header[2]);
    QList<RestoreLink> links;
    QSet<QString> paths;
    foreach (QByteArray line, lines) {
        const QList<QByteArray> fields = line.split(' ');
        RestoreLink link;
        link.path = QString::fromUtf8(fields.value(0)); link.overlay = QString::fromUtf8(fields.value(1));
        link.hash = fields.value(2);
        bool uid = false, gid = false, mode = false;
        link.uid = fields.value(3).toUInt(&uid);
        link.gid = fields.value(4).toUInt(&gid);
        link.mode = fields.value(5).toUInt(&mode);
        require(fields.size() == 6 && firmwareSourcePath(link.path) && !paths.contains(link.path) &&
            QRegExp("/var/addons/" + QRegExp::escape(id) + "/(data|init)/[A-Za-z0-9._-]+").exactMatch(link.overlay) &&
            QRegExp("[a-f0-9]{64}").exactMatch(QString::fromLatin1(link.hash)) &&
            uid && gid && mode && link.mode <= 07777, "Invalid original-file mapping.");
        paths.insert(link.path);
        links << link;
    }
    return links;
}

static void requireNoDependents(const QString &id) {
    const QDir dependencies(CommunityDependencies);
    foreach (QString dependent, dependencies.entryList(QDir::Files | QDir::NoSymLinks)) {
        if (safeName(dependent) && QFileInfo("/var/addons/" + dependent + "/MANIFEST").isFile())
            require(!readFile(dependencies.absoluteFilePath(dependent), 65536).split('\n').contains(id.toUtf8()),
                "Another installed package requires this add-on: " + dependent);
    }
}
// Packages with recipes, services or App World mappings need no saved originals:
// the recipe itself leads back to the verified stock file.
static bool removableByRecipe(const QString &id) {
    const QString addon = "/var/addons/" + id;
    if (QFileInfo(RestoreRecords + "/" + id).exists() || !QFileInfo(addon + "/MANIFEST").isFile()) return false;
    foreach (QString name, QStringList() << "data/patch" << "init/patch" << "data/prefixes" << "init/start.sh")
        if (QFileInfo(addon + "/" + name).isFile()) return true;
    return false;
}
static QByteArray planRecipeRemoval(const QString &id, QString *version) {
    require(safeName(id) && id != "neo-bridge" && id != "bcm-manager", "Invalid add-on for restore.");
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists() &&
        !QFileInfo(RestorePending).exists(), "Recover the interrupted transaction before planning removal.");
    const QString manifest = "/var/addons/" + id + "/MANIFEST";
    regularParents(manifest);
    requireNoDependents(id);
    require(communityIntact(id), "Some files of this package are damaged or missing. Repair it first, then uninstall it.");
    *version = installedVersion(id);
    QByteArray record = "BCM-REMOVE-1 " + id.toUtf8() + " " + version->toUtf8() + " " + fileHash(manifest) + "\n";
    const QMap<QString, QString> mappings = declaredMappings(id);
    for (QMap<QString, QString>::const_iterator it = mappings.begin(); it != mappings.end(); ++it)
        record += it.key().toUtf8() + " " + it.value().toUtf8() + "\n";
    return record;
}

static QByteArray planCommunityRemoval(const QString &id, QList<RestoreLink> *links, QString *version) {
    require(safeName(id) && id != "neo-bridge" && id != "bcm-manager", "Invalid add-on for restore.");
    require(!QFileInfo(State + "/pending").exists() && !QFileInfo(State + "/bridge-pending").exists() &&
        !QFileInfo(RestorePending).exists(), "Recover the interrupted transaction before planning removal.");
    const QString recordPath = RestoreRecords + "/" + id;
    require(QFileInfo(recordPath).isFile(), "Verified original-file record is missing. Use PC recovery for this package.");
    regularParents(recordPath);
    const QByteArray record = readFile(recordPath, 65536);
    *links = readRestoreLinks(id, record, version);
    const QString addon = "/var/addons/" + id;
    const QString manifestPath = addon + "/MANIFEST";
    regularParents(manifestPath);
    const QByteArray manifest = readFile(manifestPath, 65536);
    const QList<QByteArray> fields = manifest.split('\n');
    require(fields.contains("Package-Id: " + id.toUtf8()) &&
        fields.contains("Package-Version: " + version->toUtf8()), "The installed package changed since the originals were recorded.");
    requireNoDependents(id);
    Entries entries;
    foreach (QString stage, QStringList() << "data" << "init") {
        const QDir dir(addon + "/" + stage);
        foreach (QString name, dir.entryList(QDir::Files | QDir::NoDotAndDotDot)) {
            const QString key = stage + "/" + name;
            const QString path = addon + "/" + key;
            regularParents(path);
            entries.insert(key, name == "links" ? readFile(path, 1024 * 1024) : QByteArray());
        }
    }
    const QMap<QString, QString> aliases = restoreAliases(id, entries);
    require(aliases.size() == links->size(), "Installed link declarations changed since the originals were recorded.");
    foreach (RestoreLink link, *links) {
        require(aliases.value(link.path) == link.overlay && QFileInfo(link.path).symLinkTarget() == link.overlay &&
            QFileInfo(link.overlay).isFile(), "Live mapping changed: " + link.path);
    }
    return record;
}

static void showRemovalPlan(const QString &id) {
    if (safeName(id) && removableByRecipe(id)) {
        QString current;
        const QByteArray plan = planRecipeRemoval(id, &current);
        report("BCM_RESTORE_VERSION " + current);
        foreach (QString path, declaredMappings(id).keys()) report("BCM_RESTORE_PATH " + path);
        if (QFileInfo("/var/addons/" + id + "/init/start.sh").isFile()) report("BCM_RESTORE_RESTART");
        report("BCM_RESTORE_PLAN " + QString::fromLatin1(sha256(plan)));
        return;
    }
    QList<RestoreLink> links;
    QString version;
    const QByteArray record = planCommunityRemoval(id, &links, &version);
    report("BCM_RESTORE_VERSION " + version);
    foreach (RestoreLink link, links) report("BCM_RESTORE_PATH " + link.path);
    report("BCM_RESTORE_PLAN " + QString::fromLatin1(sha256(record)));
}

static bool rollbackRestore(const QList<RestoreLink> &links) {
#ifdef __QNXNTO__
    bool restored = true;
    foreach (RestoreLink link, links) {
        const QString target = QFileInfo(link.path).symLinkTarget();
        if (target == link.overlay) continue;
        if (!target.isEmpty() || !QFileInfo(link.overlay).isFile() ||
            pathmgr_symlink(link.overlay.toLocal8Bit().constData(), link.path.toLocal8Bit().constData()) != 0 ||
            QFileInfo(link.path).symLinkTarget() != link.overlay) restored = false;
    }
    return restored;
#else
    Q_UNUSED(links);
    return false;
#endif
}

static void verifyRestoredFiles(const QList<RestoreLink> &links) {
    foreach (RestoreLink link, links) {
        require(originalMatches(link),
            "The original file could not be verified after detaching its mapping: " + link.path);
    }
}

static void restoreMissingFile(const RestoreLink &link, const QString &snapshot) {
    struct stat current;
    if (lstat(link.path.toLocal8Bit().constData(), &current) == 0) return;
    require(errno == ENOENT, "Could not inspect the detached destination: " + link.path);
    regularParents(QFileInfo(link.path).absolutePath());
    const QString saved = snapshot + "/" + QString::fromLatin1(link.hash);
    regularParents(saved);
    const QByteArray payload = readFile(saved, MaxArchive);
    require(sha256(payload) == link.hash, "The saved original bytes differ: " + link.path);
    QTemporaryFile output(link.path + ".bcm-restore-XXXXXX");
    require(output.open() && output.write(payload) == payload.size() && output.flush() &&
        fchown(output.handle(), link.uid, link.gid) == 0 && fchmod(output.handle(), link.mode) == 0 &&
        fsync(output.handle()) == 0, "Could not stage the original file: " + link.path);
    require(::link(output.fileName().toLocal8Bit().constData(), link.path.toLocal8Bit().constData()) == 0,
        "Could not restore the original into the empty destination: " + link.path);
}

static void recoverCommunityRestore() {
    umask(0077);
    privateDirectory(State);
    int lock = lockUpdates(true);
    regularParents(RestorePending);
    const QByteArray journal = readFile(RestorePending, 65536);
    if (journal.startsWith("BCM-REPLACE-1 ")) {
        recoverReplacement(journal);
        report("BCM_COMMUNITY_RESTORE_RECOVERED");
        close(lock);
        return;
    }
    const int boundary = journal.indexOf('\n');
    require(boundary > 0, "Invalid interrupted restore record.");
    const int progress = journal.indexOf('\n', boundary + 1);
    require(progress > boundary + 1, "Invalid interrupted restore progress.");
    bool countOk = false;
    const int attempted = journal.mid(boundary + 1, progress - boundary - 1).toInt(&countOk);
    const QString archive = QString::fromUtf8(journal.left(boundary));
    const QByteArray record = journal.mid(progress + 1);
    const QString id = QString::fromUtf8(record.split('\n').value(0).split(' ').value(1));
    require(safeName(id) && QRegExp("removed-" + QRegExp::escape(id) + "-[0-9]+-[0-9]+").exactMatch(archive),
        "Invalid interrupted restore location.");
    QString version;
    const QList<RestoreLink> links = readRestoreLinks(id, record, &version);
    require(countOk && attempted >= 0 && attempted <= links.size(), "Invalid interrupted restore progress.");
    const bool live = QFileInfo("/var/addons/" + id + "/MANIFEST").isFile();
    const bool archived = QFileInfo(State + "/" + archive + "/MANIFEST").isFile();
    require(live != archived, "Cannot identify the add-on to recover. Preserve the journal and use PC recovery.");
    if (archived) verifyRestoredFiles(links);
    else require(attempted == 0 || rollbackRestore(links.mid(0, attempted)),
        "Could not restore all previous mappings. The journal is still available.");
    require(QFile::remove(RestorePending), "Could not clear the recovered transaction marker.");
    report("BCM_COMMUNITY_RESTORE_RECOVERED");
    close(lock);
}

static void uninstallCommunity(const QString &id, const QByteArray &approval) {
    umask(0077);
    privateDirectory(State);
    int lock = lockUpdates();
    if (safeName(id) && removableByRecipe(id)) {
        QString current;
        require(sha256(planRecipeRemoval(id, &current)) == approval, "Restore plan changed. Review it again.");
        Replacement change; change.id = id;
        try {
            detachForReplacement(&change, "removed");
            restoreStockFiles(change, QByteArray());
        } catch (const Failure &failure) {
            if (!QFileInfo(RestorePending).exists()) throw;
            if (!rollbackReplacement(change)) throw Failure(failure.message + "\nRecovery required. The package is kept.");
            throw Failure(failure.message + "\nThe package was put back.");
        }
        require(QFile::remove(RestorePending), "The package was removed. Its recovery record could not be cleared.");
        QFile::remove(CommunityDependencies + "/" + id);
        report("BCM_COMMUNITY_REMOVED " + id);
        report("Original files verified. The package is kept in " + State + "/" + change.backup + ".");
        close(lock);
        return;
    }
    QList<RestoreLink> links;
    QString version;
    const QByteArray record = planCommunityRemoval(id, &links, &version);
    require(sha256(record) == approval, "Restore plan changed. Review it again.");
#ifdef __QNXNTO__
    const QString archive = "removed-" + id + "-" + QString::number(QDateTime::currentDateTimeUtc().toTime_t()) +
        "-" + QString::number(getpid());
    require(!QFileInfo(State + "/" + archive).exists(), "Removal backup already exists.");
    const QByteArray journal = archive.toUtf8() + "\n";
    durableRecord(RestorePending, journal + "0\n" + record);
    QList<RestoreLink> detached;
    try {
        foreach (RestoreLink link, links) {
            require(QFileInfo(link.path).symLinkTarget() == link.overlay, "The reviewed mapping changed: " + link.path);
            durableRecord(RestorePending, journal + QByteArray::number(detached.size() + 1) + "\n" + record);
            require(pathmgr_unlink(link.path.toLocal8Bit().constData()) == 0, "Could not detach the reviewed mapping: " + link.path);
            detached << link;
        }
        foreach (RestoreLink link, links) restoreMissingFile(link, restoreSnapshot(id, record));
        verifyRestoredFiles(links);
        require(QDir().rename("/var/addons/" + id, State + "/" + archive), "Could not preserve the removed add-on.");
    } catch (const Failure &failure) {
        if ((detached.isEmpty() || rollbackRestore(detached)) && QFile::remove(RestorePending)) throw;
        throw Failure(failure.message + "\nRecovery required. The restore record was retained.");
    }
    require(QFile::remove(RestorePending), "Original files were restored. The completed restore record still needs recovery.");
    report("BCM_COMMUNITY_REMOVED " + id);
    report("Original files verified. Reopen the affected app to test stock behavior.");
    close(lock);
#else
    close(lock);
    throw Failure("Applying a restore plan requires the QNX path manager.");
#endif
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
        if (args.size() >= 6 && args.size() <= 262 && args[1] == "--install-community") {
            installCommunity(QFileInfo(args[2]).absoluteFilePath(), args[3], args[4], args[5].toLatin1(), args.mid(6));
            return 0;
        }
        if (args.size() >= 3 && args[1] == "--status-community") {
            communityStatus(args.mid(2)); return 0;
        }
        if (args.size() == 3 && args[1] == "--plan-remove-community") {
            showRemovalPlan(args[2]); return 0;
        }
        if (args.size() == 4 && args[1] == "--uninstall-community") {
            uninstallCommunity(args[2], args[3].toLatin1()); return 0;
        }
        if (args.size() == 2 && args[1] == "--recover-community-restore") {
            recoverCommunityRestore(); return 0;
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
