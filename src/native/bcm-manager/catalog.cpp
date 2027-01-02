#include "catalog.hpp"
#include "../vendor/cJSON.h"
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <archive.h>
#include <archive_entry.h>

namespace bcm {
void require(bool condition, const QString &message) { if (!condition) throw Failure(message); }
QByteArray readFile(const QString &path, qint64 limit) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.size() <= limit, "Cannot read file or file is too large: " + path);
    QByteArray data = file.readAll();
    require(data.size() == file.size(), "Incomplete file read: " + path);
    return data;
}
void writeFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot write: " + path);
    require(file.write(data) == data.size() && file.flush(), "Incomplete write: " + path);
}
QByteArray fileHash(const QString &path) {
    QFile file(path); require(file.open(QIODevice::ReadOnly), "Cannot hash: " + path);
    SHA256_CTX hash; SHA256_Init(&hash);
    while (!file.atEnd()) {
        QByteArray chunk = file.read(1024 * 1024);
        require(!chunk.isEmpty() || file.error() == QFile::NoError, "Hash read failed: " + path);
        SHA256_Update(&hash, chunk.constData(), chunk.size());
    }
    unsigned char result[SHA256_DIGEST_LENGTH]; SHA256_Final(result, &hash);
    return QByteArray(reinterpret_cast<char *>(result), sizeof(result)).toHex();
}
bool safeName(const QString &s) { return QRegExp("[A-Za-z0-9][A-Za-z0-9._-]{0,127}").exactMatch(s); }
bool firmwareSourcePath(const QString &path) {
    return path.size() <= 512 &&
        QRegExp("/(base/(bin|usr/(bin|lib|sbin|hmi))|usr/lib|apps/sys\\.[A-Za-z0-9_.+-]+/native)(/[A-Za-z0-9_.+-]+)+").exactMatch(path) &&
        QDir::cleanPath(path) == path &&
        !QRegExp(".*\\.(key|p12|pfx)", Qt::CaseInsensitive).exactMatch(path);
}
bool validVersion(const QString &version) {
    return QRegExp("v?[0-9]{1,9}\\.[0-9]{1,9}\\.[0-9]{1,9}(\\.[0-9]{1,9})?").exactMatch(version);
}
bool versionAtLeast(const QString &version, const QString &minimum) {
    require(validVersion(version) && validVersion(minimum), "Invalid dependency version.");
    QString left = version, right = minimum;
    if (left.startsWith('v')) left.remove(0, 1);
    if (right.startsWith('v')) right.remove(0, 1);
    QStringList a = left.split('.'), b = right.split('.');
    for (int i = 0; i < 4; ++i) {
        uint x = a.value(i, "0").toUInt(), y = b.value(i, "0").toUInt();
        if (x != y) return x > y;
    }
    return true;
}
bool httpsUrl(const QString &s) {
    QUrl url(s, QUrl::StrictMode);
    return url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
        url.userInfo().isEmpty() && !url.hasFragment() && !s.contains(QRegExp("\\s"));
}
QString quote(const QString &s) { QString t(s); return "'" + t.replace("'", "'\\''") + "'"; }

struct Json {
    cJSON *root;
    explicit Json(const QByteArray &bytes) : root(0) {
        require(!bytes.contains('\0'), "Invalid JSON byte.");
        // cJSON stores C strings: an escaped NUL would silently truncate credit.
        for (int i = 0; i < bytes.size(); ++i) if (bytes[i] == '\\') {
            require(bytes.mid(i, 6) != "\\u0000", "Unsupported JSON null character.");
            ++i;
        }
        root = cJSON_ParseWithOpts(bytes.constData(), 0, 1);
        require(root != 0, "Invalid JSON.");
    }
    ~Json() { cJSON_Delete(root); }
private:
    Json(const Json &);
    Json &operator=(const Json &);
};
static void uniqueKeys(cJSON *node, int depth = 0) {
    require(depth < 12, "Catalog nesting is too deep.");
    QSet<QByteArray> names;
    for (cJSON *child = node->child; child; child = child->next) {
        if (cJSON_IsObject(node)) {
            QByteArray name(child->string);
            require(!names.contains(name), "Duplicate catalog field."); names.insert(name);
        }
        uniqueKeys(child, depth + 1);
    }
}
static cJSON *field(cJSON *node, const char *name) {
    require(cJSON_IsObject(node), "Expected catalog object.");
    cJSON *value = cJSON_GetObjectItemCaseSensitive(node, name);
    require(value != 0, "Missing catalog field: " + QString::fromLatin1(name)); return value;
}
static QString stringField(cJSON *node, const char *name) {
    cJSON *value = field(node, name); require(cJSON_IsString(value), "Expected catalog text.");
    return QString::fromUtf8(value->valuestring);
}
static QString optionalString(cJSON *node, const char *name, const QString &fallback) {
    return cJSON_GetObjectItemCaseSensitive(node, name) ? stringField(node, name) : fallback;
}
static QStringList nameList(cJSON *node, const char *name) {
    cJSON *value = cJSON_GetObjectItemCaseSensitive(node, name); QStringList result;
    if (!value) return result;
    require(cJSON_IsArray(value) && cJSON_GetArraySize(value) <= 32, "Invalid package dependencies.");
    for (cJSON *entry = value->child; entry; entry = entry->next) {
        require(cJSON_IsString(entry), "Invalid dependency name.");
        QString dependency = QString::fromUtf8(entry->valuestring);
        require(safeName(dependency) && !result.contains(dependency), "Unsafe or duplicate package dependency.");
        result << dependency;
    }
    return result;
}
static qint64 numberField(cJSON *node, const char *name, qint64 maximum) {
    cJSON *value = field(node, name);
    require(cJSON_IsNumber(value) && value->valuedouble >= 1 && value->valuedouble <= maximum &&
        value->valuedouble == qint64(value->valuedouble), "Invalid catalog number.");
    return qint64(value->valuedouble);
}
static QByteArray base64(const QString &text) {
    QByteArray encoded = text.toLatin1(), decoded = QByteArray::fromBase64(encoded);
    require(decoded.toBase64() == encoded, "Invalid base64 in catalog."); return decoded;
}
static QStringList registryStrings(cJSON *node, const char *name) {
    cJSON *array = field(node, name);
    require(cJSON_IsArray(array) && cJSON_GetArraySize(array) > 0 && cJSON_GetArraySize(array) <= 32,
        "Invalid registry list: " + QString::fromLatin1(name));
    QStringList values;
    for (cJSON *item = array->child; item; item = item->next) {
        require(cJSON_IsString(item), "Invalid registry list item.");
        QString value = QString::fromUtf8(item->valuestring).trimmed();
        require(!value.isEmpty() && value.size() <= 256, "Invalid registry list text.");
        values << value;
    }
    return values;
}
static void appendCommunityPackage(const QMap<QString, RegistryAddon> &byId, const QString &id,
                                   QSet<QString> &visiting, QSet<QString> &added, QList<RegistryAddon> &order) {
    if (added.contains(id)) return;
    require(byId.contains(id), "Unknown registry dependency: " + id);
    require(!visiting.contains(id), "Cyclic registry dependency: " + id);
    visiting.insert(id);
    const RegistryAddon addon = byId.value(id);
    foreach (QString dependency, addon.packageDependencies) appendCommunityPackage(byId, dependency, visiting, added, order);
    visiting.remove(id);
    added.insert(id);
    order << addon;
}
QList<RegistryAddon> communityInstallOrder(const QList<RegistryAddon> &addons, const QString &selected) {
    QMap<QString, RegistryAddon> byId;
    foreach (RegistryAddon addon, addons) byId.insert(addon.id, addon);
    QList<RegistryAddon> order;
    QSet<QString> visiting, added;
    appendCommunityPackage(byId, selected, visiting, added, order);
    return order;
}
QList<RegistryAddon> parseRegistry(const QByteArray &bytes) {
    require(bytes.size() <= 512 * 1024, "Registry exceeds 512 KiB.");
    Json document(bytes); uniqueKeys(document.root);
    require(numberField(document.root, "schemaVersion", 1) == 1, "Unsupported registry schema.");
    cJSON *addons = field(document.root, "addons");
    require(cJSON_IsArray(addons) && cJSON_GetArraySize(addons) <= 256, "Invalid registry add-ons.");
    QList<RegistryAddon> result; QSet<QString> ids, packageIds;
    for (cJSON *item = addons->child; item; item = item->next) {
        RegistryAddon a;
        a.id = stringField(item, "id"); a.name = stringField(item, "name");
        a.summary = stringField(item, "summary"); a.author = stringField(item, "author");
        a.maintainer = stringField(item, "maintainer"); a.source = stringField(item, "source");
        a.support = stringField(item, "support"); a.sourceRelease = optionalString(item, "sourceRelease", "");
        a.packageId = stringField(item, "packageId"); a.version = stringField(item, "version");
        a.platform = stringField(item, "platform"); a.license = stringField(item, "license");
        a.risk = stringField(item, "risk"); a.state = stringField(item, "state");
        cJSON *icon = field(item, "icon");
        a.icon = stringField(icon, "path");
        require(QRegExp("icons/[a-z0-9-]+\\.(svg|png)").exactMatch(a.icon) &&
            !stringField(icon, "alt").trimmed().isEmpty(), "Invalid registry icon.");
        a.firmware = registryStrings(item, "firmware"); a.devices = registryStrings(item, "devices");
        a.requires = registryStrings(item, "requires");
        if (cJSON_GetObjectItemCaseSensitive(item, "packageDependencies"))
            a.packageDependencies = registryStrings(item, "packageDependencies");
        require(QRegExp("[a-z0-9]+(-[a-z0-9]+)*").exactMatch(a.id) && !ids.contains(a.id),
            "Invalid or duplicate registry ID.");
        require(safeName(a.packageId) && !packageIds.contains(a.packageId) && validVersion(a.version) &&
            (a.state == "source-only" || a.state == "installable") &&
            !a.name.isEmpty() && !a.summary.isEmpty() && !a.author.isEmpty() &&
            !a.maintainer.isEmpty() && !a.platform.isEmpty() && !a.license.isEmpty() && !a.risk.isEmpty(),
            "Incomplete registry add-on.");
        require(httpsUrl(a.source) && httpsUrl(a.support) &&
            (a.sourceRelease.isEmpty() || httpsUrl(a.sourceRelease)), "Invalid registry link.");
        cJSON *artifact = field(item, "artifact");
        if (a.state == "installable") {
            require(a.packageId != "neo-bridge", "A private bridge cannot be installed from the community registry.");
            require(cJSON_IsObject(artifact), "Installable add-on has no artifact.");
            a.releaseUrl = stringField(artifact, "releaseUrl");
            a.artifactSha256 = stringField(artifact, "sha256");
            a.artifactSize = numberField(artifact, "size", MaxArchive);
            require(stringField(artifact, "version") == a.version && a.artifactSize > 0 &&
                QRegExp("[0-9a-f]{64}").exactMatch(a.artifactSha256) &&
                a.releaseUrl == "https://github.com/T-REX-XP/bc-manager/releases/download/" + a.id + "-v" + a.version +
                    "/" + a.id + "-" + a.version + ".zip",
                "Invalid registry artifact.");
        } else require(cJSON_IsNull(artifact), "Source-only add-on must not contain an artifact.");
        ids.insert(a.id); packageIds.insert(a.packageId); result << a;
    }
    foreach (RegistryAddon addon, result) {
        require(QSet<QString>::fromList(addon.packageDependencies).size() == addon.packageDependencies.size(),
            "Duplicate registry dependency for " + addon.id + ".");
        communityInstallOrder(result, addon.id);
    }
    return result;
}
QMap<QString, QString> bridgeIdentityFiles(const QByteArray &configuration) {
    Json document(configuration); uniqueKeys(document.root);
    cJSON *services = field(document.root, "services");
    require(cJSON_IsArray(services) && cJSON_GetArraySize(services) > 0 && cJSON_GetArraySize(services) <= 16,
        "Invalid private bridge services.");
    QMap<QString, QString> identities;
    for (cJSON *service = services->child; service; service = service->next) {
        const QString cert = stringField(service, "cert_file");
        const QString key = stringField(service, "key_file");
        require((cert == "server.pem" || cert == "appworld-server.pem") &&
                (key == "server.key" || key == "appworld-server.key"), "Unexpected bridge identity path.");
        const QString certificatePath = "data/" + cert, keyPath = "data/" + key;
        require(!identities.contains(certificatePath) || identities.value(certificatePath) == keyPath,
                "Bridge certificate has conflicting key paths.");
        identities.insert(certificatePath, keyPath);
    }
    return identities;
}
void validateProof(const QString &proof, const QString &id) {
    require(!proof.isEmpty() && proof.size() <= 65536 &&
        QRegExp("[A-Za-z0-9_./:+ -]+").exactMatch(proof), "Invalid installed-state proof.");
    const QStringList rows = proof.split(' ');
    foreach (QString row, rows) {
        QStringList parts = row.split(':'); QString kind = parts.value(0), path = parts.value(1);
        int count = kind == "a" ? 2 : kind == "l" ? 3 : (kind == "f" || kind == "n") ? 4 :
            (kind == "p" || kind == "q") ? 5 : 0;
        require(count && parts.size() == count && path.startsWith('/') && !path.startsWith("/pps/"), "Invalid proof row.");
        foreach (QString part, parts) {
            require(!part.split('/').contains("..") && !part.split('/').contains(".") && !part.contains("//"), "Unsafe proof path.");
        }
        if (kind == "f" || kind == "n" || kind == "p" || kind == "q")
            require(path.startsWith("/var/addons/" + id + "/") ||
                (kind == "f" && QRegExp("/var/certmgr/common/user_trusted/[A-Za-z0-9._-]+").exactMatch(path)), "Proof escapes its addon/public trust store.");
        if (kind == "f") require(!QRegExp(".*\\.(key|p12|pfx)", Qt::CaseInsensitive).exactMatch(path), "Private key proof refused.");
        if (kind == "f" || kind == "n")
            require(QRegExp("[0-9]+").exactMatch(parts[2]) && QRegExp("[0-9]+").exactMatch(parts[3]), "Invalid proof checksum.");
        if (kind == "l") require(parts[2].startsWith("/var/addons/" + id + "/"), "Proof alias escapes its addon.");
        if (kind == "p" || kind == "q") {
            require(QRegExp("[0-9]+").exactMatch(parts[2]) && QRegExp("[rwxstST-]{9}").exactMatch(parts[kind == "p" ? 4 : 3]), "Invalid proof permissions.");
            require(kind == "p" ? QRegExp("[0-9]+").exactMatch(parts[3]) :
                QRegExp("/apps/[A-Za-z0-9._+-]+").exactMatch(parts[4]), "Invalid proof group.");
        }
    }
}
Catalog parseCatalog(const QByteArray &envelope, const QByteArray &publicKey) {
    require(envelope.size() <= 1024 * 1024, "Catalog exceeds 1 MiB.");
    Json outer(envelope); uniqueKeys(outer.root);
    require(numberField(outer.root, "schema", 1) == 1, "Unsupported catalog envelope.");
    QByteArray payload = base64(stringField(outer.root, "payload"));
    QByteArray signature = base64(stringField(outer.root, "signature"));
    require(payload.size() <= 512 * 1024 && signature.size() <= 1024, "Oversized catalog payload/signature.");
    BIO *bio = BIO_new_mem_buf(const_cast<char *>(publicKey.constData()), publicKey.size());
    EVP_PKEY *key = bio ? PEM_read_bio_PUBKEY(bio, 0, 0, 0) : 0;
    if (bio) BIO_free(bio);
    require(key != 0, "Publisher key is missing or invalid. Reinstall BCM from your publisher.");
    EVP_MD_CTX *context = EVP_MD_CTX_create();
    bool verified = context && EVP_PKEY_base_id(key) == EVP_PKEY_RSA && EVP_PKEY_bits(key) >= 2048 &&
        EVP_VerifyInit(context, EVP_sha256()) == 1 &&
        EVP_VerifyUpdate(context, payload.constData(), payload.size()) == 1 &&
        EVP_VerifyFinal(context, reinterpret_cast<const unsigned char *>(signature.constData()), signature.size(), key) == 1;
    if (context) EVP_MD_CTX_destroy(context);
    EVP_PKEY_free(key);
    require(verified, "The BCM release signature could not be verified. Retry or contact the publisher.");
    Json document(payload); uniqueKeys(document.root);
    const qint64 schema = numberField(document.root, "schema", 2);
    bool constrained = false;
    qint64 issued = numberField(document.root, "issued", 4102444800LL), expires = numberField(document.root, "expires", 4102444800LL);
    qint64 now = QDateTime::currentDateTimeUtc().toTime_t();
    require(issued <= now + 300 && expires > now && expires > issued && expires - issued <= 366LL * 86400,
        "Release catalog is expired or the phone's date is incorrect. Check Date and Time, then retry.");
    Catalog catalog;
    catalog.version = stringField(document.root, "version"); catalog.notes = stringField(document.root, "notes");
    catalog.sequence = int(numberField(document.root, "sequence", 2147483647));
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(payload.constData()), payload.size(), digest);
    catalog.payloadHash = QByteArray(reinterpret_cast<char *>(digest), sizeof(digest)).toHex();
    require(safeName(catalog.version) && catalog.notes.size() <= 32768, "Invalid release version or notes.");
    cJSON *packages = field(document.root, "packages");
    require(cJSON_IsArray(packages) && cJSON_GetArraySize(packages) > 0 && cJSON_GetArraySize(packages) <= 32, "Invalid package list.");
    QSet<QString> names, ids; QMap<QString, QString> versions; qint64 total = 0;
    for (cJSON *entry = packages->child; entry; entry = entry->next) {
        Package p;
        p.name = stringField(entry, "name"); p.id = stringField(entry, "id");
        p.version = optionalString(entry, "version", catalog.version);
        p.title = optionalString(entry, "title", p.name);
        if (cJSON_GetObjectItemCaseSensitive(entry, "author")) {
            p.author = stringField(entry, "author");
            require(!p.author.isEmpty() && p.author == p.author.trimmed() && p.author.toUtf8().size() <= 192,
                "Invalid package author.");
            for (int i = 0; i < p.author.size(); ++i) {
                ushort c = p.author[i].unicode();
                require(c >= 32 && !(c >= 127 && c <= 159) && c != 0x2028 && c != 0x2029, "Invalid package author.");
            }
        }
        QByteArray encodedIcon = optionalString(entry, "icon_png", QString()).toLatin1();
        if (!encodedIcon.isEmpty()) {
            require(encodedIcon.size() <= 43692, "Package icon is too large.");
            p.icon = QByteArray::fromBase64(encodedIcon);
            require(p.icon.size() >= 33 && p.icon.size() <= 32768 && p.icon.toBase64() == encodedIcon &&
                p.icon.startsWith(QByteArray("\211PNG\r\n\032\n", 8)) && p.icon.mid(12, 4) == "IHDR", "Invalid package icon.");
            const unsigned char *bytes = reinterpret_cast<const unsigned char *>(p.icon.constData());
            unsigned int width = (quint32(bytes[16]) << 24) | (quint32(bytes[17]) << 16) | (quint32(bytes[18]) << 8) | bytes[19];
            unsigned int height = (quint32(bytes[20]) << 24) | (quint32(bytes[21]) << 16) | (quint32(bytes[22]) << 8) | bytes[23];
            require(width > 0 && width <= 256 && height > 0 && height <= 256, "Package icon dimensions are invalid.");
        }
        p.requires = nameList(entry, "requires"); p.requiredAddons = nameList(entry, "required_addons");
        require(validVersion(p.version)
            && !p.title.isEmpty() && p.title.size() <= 96, "Invalid package version/title.");
        foreach (QString dependency, p.requires) require(names.contains(dependency), "A package dependency must precede its dependent.");
        cJSON *minimums = cJSON_GetObjectItemCaseSensitive(entry, "requires_versions");
        if (minimums) {
            require(cJSON_IsObject(minimums) && cJSON_GetArraySize(minimums) == p.requires.size(), "Invalid dependency versions.");
            for (cJSON *item = minimums->child; item; item = item->next) {
                QString name = QString::fromUtf8(item->string);
                require(p.requires.contains(name) && cJSON_IsString(item), "Invalid dependency version entry.");
                QString minimum = QString::fromUtf8(item->valuestring);
                require(versionAtLeast(versions.value(name), minimum),
                    "Package " + p.name + " requires " + name + " " + minimum + " or later. Contact the publisher for a compatible release.");
                p.requiredVersions.insert(name, minimum);
            }
        }
        cJSON *sources = cJSON_GetObjectItemCaseSensitive(entry, "required_sources");
        if (sources) {
            require(schema == 2 && cJSON_IsObject(sources) &&
                cJSON_GetArraySize(sources) >= 1 && cJSON_GetArraySize(sources) <= 32,
                "Invalid firmware source requirements.");
            for (cJSON *item = sources->child; item; item = item->next) {
                const QString path = QString::fromUtf8(item->string);
                require(cJSON_IsString(item) && firmwareSourcePath(path), "Invalid required firmware source path.");
                const QString hash = QString::fromLatin1(item->valuestring);
                require(QRegExp("[0-9a-f]{64}").exactMatch(hash), "Invalid required firmware source digest.");
                p.requiredSources.insert(path, hash);
            }
            constrained = true;
        }
        p.url = stringField(entry, "url"); p.sha256 = stringField(entry, "sha256");
        p.size = numberField(entry, "size", MaxArchive); p.verify = stringField(entry, "verify");
        require(safeName(p.name) && safeName(p.id) && !names.contains(p.name) && !ids.contains(p.id), "Duplicate or unsafe package identity.");
        require(httpsUrl(p.url) && QRegExp("[0-9a-f]{64}").exactMatch(p.sha256), "Invalid package URL or digest.");
        validateProof(p.verify, p.id); total += p.size;
        require(total <= 512LL * 1024 * 1024, "Release download exceeds 512 MiB.");
        names.insert(p.name); ids.insert(p.id); versions.insert(p.name, p.version); catalog.packages.append(p);
    }
    require(schema == 1 || constrained, "Catalog schema 2 requires firmware source requirements.");
    return catalog;
}
QList<Package> selectPackages(const Catalog &catalog, const QStringList &names) {
    if (names.isEmpty()) return catalog.packages;
    QSet<QString> selected;
    foreach (QString name, names) {
        require(safeName(name) && !selected.contains(name), "Unsafe or duplicate package selection.");
        bool found = false;
        foreach (Package p, catalog.packages) if (p.name == name) { found = true; selected.insert(name); }
        require(found, "Package is not in this signed catalog.");
    }
    for (int i = catalog.packages.size() - 1; i >= 0; --i) {
        const Package &p = catalog.packages[i];
        if (selected.contains(p.name)) foreach (QString dependency, p.requires) selected.insert(dependency);
    }
    QList<Package> ordered;
    foreach (Package p, catalog.packages) if (selected.contains(p.name)) ordered << p;
    return ordered;
}
QStringList dependencySummary(const Catalog &catalog, const Package &package) {
    QStringList lines;
    foreach (QString name, package.requires) {
        foreach (Package dependency, catalog.packages) if (dependency.name == name) {
            QString minimum = package.requiredVersions.value(name);
            lines << dependency.title + (minimum.isEmpty() ? " (catalog version " + dependency.version + ")" : " " + minimum + " or later");
        }
    }
    foreach (QString addon, package.requiredAddons) lines << addon + " (must already be configured on this phone)";
    return lines;
}

Entries prepareReuse(const Entries &incoming, const Entries &installed, QStringList *suspended) {
    Entries prepared = incoming;
    require(incoming.contains("init/start.sh") || !installed.contains("init/start.sh"), "A stale startup script requires PC recovery.");
    foreach (QString stage, QStringList() << "data" << "init") {
        QString recipe = stage + "/patch", links = stage + "/links";
        if (!installed.contains(recipe)) continue;
        require(incoming.contains(recipe) && incoming[recipe] == installed[recipe], "Changed/removed native recipe requires PC recovery.");
        require(installed.value(links).startsWith(incoming.value(links)), "Changed native mappings require PC recovery.");
        prepared.remove(recipe);
        if (installed.contains(links)) prepared[links] = installed[links];
        suspended->append(stage);
    }
    return prepared;
}

static bool privateKeyMaterial(const QByteArray &bytes) {
    int position = 0;
    while ((position = bytes.indexOf("-----BEGIN ", position)) >= 0) {
        // PEM labels fit within this bounded header. Work on bytes so binary
        // NULs elsewhere cannot hide a key or inflate the parser's memory use.
        QByteArray header = bytes.mid(position, 100);
        int ending = header.indexOf("-----", 11);
        if (ending >= 11 && header.left(ending + 5).endsWith("PRIVATE KEY-----")) return true;
        position += 11;
    }
    return false;
}

static Entries readOpenArchive(struct archive *a, QString *id, QMap<QString, int> *modes, bool initialBridge) {
    Entries entries; QSet<QString> seen; qint64 total = 0; struct archive_entry *entry; int status;
    try {
        while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
            QString name = QString::fromUtf8(archive_entry_pathname(entry));
            if (name.endsWith('/')) name.chop(1);
            require(!name.isEmpty() && QRegExp("[A-Za-z0-9_./+@-]+").exactMatch(name) && !name.startsWith('/') &&
                !name.split('/').contains("..") && !name.split('/').contains(".") && !name.contains("//") && !seen.contains(name), "Unsafe or duplicate ZIP path.");
            seen.insert(name);
            require(seen.size() <= 10000, "Too many ZIP entries.");
            require(name == "MANIFEST" || name == "MANIFEST.MF" || name == "pkg.bar" || name == "data" || name == "init" ||
                name == "THIRD_PARTY_LICENSES" || name == "LICENSE" || name == "GO-LICENSE" ||
                name.startsWith("data/") || name.startsWith("init/"), "Unsupported archive root entry.");
            require(archive_entry_filetype(entry) == AE_IFREG || archive_entry_filetype(entry) == AE_IFDIR, "ZIP links/devices are unsupported.");
            require(!archive_entry_symlink(entry) && !archive_entry_hardlink(entry), "ZIP links are unsupported.");
            if (archive_entry_filetype(entry) == AE_IFDIR) continue;
            qint64 size = archive_entry_size(entry); total += size;
            require(size >= 0 && size <= MaxArchive && total <= MaxArchive && seen.size() <= 10000, "Package expands beyond limits.");
            // Files are held only for this package, with the total bounded above.
            QByteArray bytes; char buffer[65536]; ssize_t count;
            while ((count = archive_read_data(a, buffer, sizeof(buffer))) > 0) {
                require(bytes.size() + count <= size, "Invalid ZIP length."); bytes.append(buffer, count);
            }
            require(count == 0 && bytes.size() == size, "Corrupt or truncated ZIP entry.");
            const bool bridgeKey = initialBridge && (name == "data/server.key" || name == "data/appworld-server.key");
            require(bridgeKey || (!QRegExp(".*\\.(key|p12|pfx)", Qt::CaseInsensitive).exactMatch(name) &&
                !name.contains("authorized_keys", Qt::CaseInsensitive) &&
                !privateKeyMaterial(bytes)), "Unexpected private identity in package.");
            entries.insert(name, bytes);
            if (modes) modes->insert(name, archive_entry_perm(entry) & 0777);
        }
        require(status == ARCHIVE_EOF, "Invalid package ZIP directory.");
        QByteArray manifest = entries.value(entries.contains("MANIFEST") ? "MANIFEST" : "MANIFEST.MF");
        QStringList ids;
        foreach (QByteArray row, manifest.split('\n')) if (row.startsWith("Package-Id:")) ids.append(QString::fromUtf8(row.mid(11)).trimmed());
        require(ids.size() == 1 && safeName(ids[0]), "Invalid native package manifest."); *id = ids[0];
    } catch (...) { archive_read_free(a); throw; }
    archive_read_free(a); return entries;
}
Entries readArchive(const QString &path, QString *id, QMap<QString, int> *modes) {
    struct archive *a = archive_read_new(); archive_read_support_format_zip(a);
    if (archive_read_open_filename(a, path.toLocal8Bit().constData(), 65536) != ARCHIVE_OK) {
        archive_read_free(a); throw Failure("Cannot open package ZIP.");
    }
    return readOpenArchive(a, id, modes, false);
}
Entries readBarMembers(const QByteArray &bar, const QStringList &names) {
    Entries members;
    if (bar.isEmpty() || names.isEmpty()) return members;
    struct archive *a = archive_read_new(); archive_read_support_format_zip(a);
    if (archive_read_open_memory(a, const_cast<char *>(bar.constData()), bar.size()) != ARCHIVE_OK) {
        archive_read_free(a); throw Failure("Cannot open the original application in this package.");
    }
    struct archive_entry *entry; int status;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        const QString name = QString::fromUtf8(archive_entry_pathname(entry));
        if (!names.contains(name) || archive_entry_filetype(entry) != AE_IFREG) continue;
        QByteArray body; char block[65536]; int size;
        while ((size = int(archive_read_data(a, block, sizeof(block)))) > 0 && body.size() <= MaxArchive) body.append(block, size);
        if (size != 0) { archive_read_free(a); throw Failure("Cannot read the original application file: " + name); }
        members.insert(name, body);
    }
    archive_read_free(a);
    require(status == ARCHIVE_EOF, "The original application in this package is damaged.");
    return members;
}
Entries readPrivateBridgeArchive(const QByteArray &bytes, QString *id, QMap<QString, int> *modes, bool initialInstall) {
    struct archive *a = archive_read_new(); archive_read_support_format_zip(a);
    if (archive_read_open_memory(a, const_cast<char *>(bytes.constData()), bytes.size()) != ARCHIVE_OK) {
        archive_read_free(a); throw Failure("Cannot open decrypted bridge package.");
    }
    return readOpenArchive(a, id, modes, initialInstall);
}
Entries readPrivateBridgeBAR(const QString &path) {
    struct archive *a = archive_read_new(); archive_read_support_format_zip(a);
    Entries assets;
    try {
        require(archive_read_open_filename(a, path.toLocal8Bit().constData(), 65536) == ARCHIVE_OK, "Cannot open private Neo-bridge BAR.");
        struct archive_entry *entry;
        int status, count = 0;
        while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
            require(++count <= 4096, "Too many private BAR entries.");
            const QString name = QString::fromUtf8(archive_entry_pathname(entry));
            const bool catalog = name == "native/assets/bridge/catalog.json";
            if (!catalog && name != "native/assets/bridge/neo-bridge.enc") continue;
            const qint64 size = archive_entry_size(entry);
            require(!assets.contains(name) && archive_entry_filetype(entry) == AE_IFREG &&
                !archive_entry_hardlink(entry) && !archive_entry_symlink(entry) &&
                size > 0 && size <= (catalog ? 1024 * 1024 : MaxArchive), "Invalid private BAR asset.");
            QByteArray bytes;
            char buffer[65536]; ssize_t read;
            while ((read = archive_read_data(a, buffer, sizeof(buffer))) > 0) {
                require(bytes.size() + read <= size, "Invalid private BAR asset size.");
                bytes.append(buffer, read);
            }
            require(read == 0 && bytes.size() == size, "Incomplete private BAR asset.");
            assets.insert(name, bytes);
        }
        require(status == ARCHIVE_EOF && assets.size() == 2, "Expected a signed private Neo-bridge BAR.");
    } catch (...) { archive_read_free(a); throw; }
    archive_read_free(a);
    return assets;
}
QString inspectApplicationBAR(const QString &path) {
    const QFileInfo file(path);
    require(file.isFile() && !file.isSymLink() && file.size() > 0 && file.size() <= MaxArchive, "Invalid application BAR size.");
    struct archive *a = archive_read_new();
    archive_read_support_format_zip(a);
    QMap<QByteArray, QByteArray> manifest;
    try {
        require(archive_read_open_filename(a, path.toLocal8Bit().constData(), 65536) == ARCHIVE_OK, "Cannot open application BAR.");
        struct archive_entry *entry;
        QSet<QString> paths;
        qint64 expanded = 0;
        int status;
        while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
            QString name = QString::fromUtf8(archive_entry_pathname(entry));
            if (name.endsWith('/')) name.chop(1);
            require(!name.isEmpty() && !name.startsWith('/') && !name.contains('\\') && !name.contains(':') &&
                QDir::cleanPath(name) == name && !name.split('/').contains("..") &&
                !paths.contains(name) && paths.size() < 10000, "Unsafe or duplicate BAR entry.");
            paths.insert(name);
            require((archive_entry_filetype(entry) == AE_IFREG || archive_entry_filetype(entry) == AE_IFDIR) &&
                !archive_entry_symlink(entry) && !archive_entry_hardlink(entry), "BAR links and special files are unsupported.");
            require(!name.startsWith("native/assets/addons/"), "BlackCurrant patch payload assets cannot be sideloaded as application BARs.");
            const qint64 size = archive_entry_size(entry);
            require(size >= 0 && size <= MaxArchive * 4 && expanded <= MaxArchive * 4 - size, "Application BAR expands beyond limits.");
            expanded += size;
            if (name != "META-INF/MANIFEST.MF") continue;

            require(archive_entry_filetype(entry) == AE_IFREG && size > 0 && size <= 65536, "Invalid BAR manifest.");
            QByteArray contents;
            char buffer[4096]; ssize_t count;
            while ((count = archive_read_data(a, buffer, sizeof(buffer))) > 0) {
                require(contents.size() + count <= size, "Invalid BAR manifest length.");
                contents.append(buffer, count);
            }
            require(count == 0 && contents.size() == size, "Cannot read BAR manifest.");
            QByteArray field;
            foreach (QByteArray line, contents.split('\n')) {
                if (line.endsWith('\r')) line.chop(1);
                if (line.isEmpty()) { field.clear(); continue; }
                if (line.startsWith(' ')) {
                    if (!field.isEmpty()) manifest[field].append(line.mid(1));
                    continue;
                }
                field.clear();
                int separator = line.indexOf(':');
                if (separator <= 0) continue;
                QByteArray key = line.left(separator).toLower();
                if (key == "archive-asset-name") break;
                require(key != "system-type" && !key.startsWith("patch-package-"), "Only application BARs are supported.");
                if (key != "package-type" && key != "package-name" && key != "package-id" &&
                    key != "package-version" && key != "application-name") continue;
                require(!manifest.contains(key), "Duplicate BAR manifest field.");
                field = key;
                manifest.insert(key, line.mid(separator + 1));
            }
        }
        require(status == ARCHIVE_EOF, "Cannot read BAR archive.");
        require(manifest.value("package-type").trimmed().toLower() == "application", "Only application BARs are supported.");
        require(!manifest.value("package-name").trimmed().startsWith("cloud.futurein.blackcurrant.patch."),
            "BlackCurrant patch BARs are not applications; install BlackCurrant packages from the catalog or the PC installer.");
        QString id = QString::fromUtf8(manifest.value("package-id").trimmed());
        QString title = QString::fromUtf8(manifest.value("application-name", manifest.value("package-name")).trimmed());
        QString version = QString::fromUtf8(manifest.value("package-version").trimmed());
        require(safeName(id) && !title.isEmpty() && title.size() <= 256 && !title.contains(QRegExp("[\\x00-\\x1F]")) &&
            QRegExp("[0-9]{1,9}(\\.[0-9]{1,9}){1,3}").exactMatch(version), "BAR manifest lacks a valid name, ID, or version.");
        archive_read_free(a);
        return title + " " + version + "\n" + id;
    } catch (...) {
        archive_read_free(a);
        throw;
    }
}
void writeArchive(const QString &path, const Entries &entries, const QMap<QString, int> &modes) {
    struct archive *a = archive_write_new(); archive_write_set_format_zip(a);
    require(archive_write_open_filename(a, path.toLocal8Bit().constData()) == ARCHIVE_OK, "Cannot prepare native package.");
    try {
        for (Entries::const_iterator it = entries.begin(); it != entries.end(); ++it) {
            struct archive_entry *entry = archive_entry_new(); QByteArray name = it.key().toUtf8();
            archive_entry_set_pathname(entry, name.constData()); archive_entry_set_filetype(entry, AE_IFREG);
            archive_entry_set_perm(entry, modes.value(it.key(), 0600)); archive_entry_set_size(entry, it.value().size());
            int result = archive_write_header(a, entry); archive_entry_free(entry);
            require(result == ARCHIVE_OK && archive_write_data(a, it.value().constData(), it.value().size()) == it.value().size(), "Cannot write prepared native ZIP.");
        }
        require(archive_write_close(a) == ARCHIVE_OK, "Cannot finish native package.");
    } catch (...) { archive_write_free(a); throw; }
    archive_write_free(a);
}
QString run(const QString &program, const QStringList &arguments, const QByteArray &input, int timeout, const QString &logPath) {
    QProcess process; process.setProcessChannelMode(QProcess::MergedChannels); process.start(program, arguments);
    require(process.waitForStarted(10000), "Cannot start " + program);
    if (!input.isEmpty()) require(process.write(input) == input.size(), "Cannot send installer request.");
    process.closeWriteChannel();
    if (!process.waitForFinished(timeout)) {
        // Do not kill a possibly active native install. The caller retains its journal/lock.
        throw Failure("Installation did not finish in time. Do not retry until its state has been checked.");
    }
    QString output = QString::fromUtf8(process.readAll());
    if (!logPath.isEmpty()) writeFile(logPath, output.toUtf8());
    require(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, "Command failed: " + program + "\n" + output.left(4000));
    return output;
}
}
