#include "applicationui.hpp"
#include <bb/cascades/Application>
#include <bb/cascades/AbstractPane>
#include <bb/cascades/QmlDocument>
#include <bb/cascades/ThemeSupport>
#include <bb/cascades/Theme>
#include <bb/cascades/ColorTheme>
#include <bb/cascades/SceneCover>
#include <QSettings>
#include <sys/statvfs.h>
#include <openssl/sha.h>
#include <bb/ApplicationInfo>
#include <bb/device/HardwareInfo>
using namespace bcm;
static const char CatalogURL[] = "https://bcm.blackcurrant.cloud/api/v1/catalog";
static const char RegistryURL[] = "https://t-rex-xp.github.io/bc-manager/registry.json";
static bool matchingRootWorker() {
    const QString app = QCoreApplication::applicationDirPath();
    const QString root = "/var/addons/bcm-manager/init";
    const QStringList names = QStringList() << "bcm-worker" << "config/package-verify.sh" << "config/release-key.pem";
    foreach (QString name, names) {
        const QString installed = root + "/" + name, bundled = app + "/" + name;
        if (!QFileInfo(installed).isFile() || !QFileInfo(bundled).isFile() ||
            fileHash(installed) != fileHash(bundled)) return false;
    }
    return QFileInfo(root + "/bcm-worker").isExecutable() &&
        QFileInfo(root + "/config/package-verify.sh").isExecutable();
}
static void recordRegistryStatus(const QString &status) {
    QFile file(QDir::homePath() + "/bcm-registry-status.txt");
    if (file.open(QIODevice::WriteOnly)) file.write(status.toUtf8());
}
static QString packageIcon(const Package &p) {
    QString fallback = "asset:///packages/" + p.name + ".png";
    if (!QFileInfo(QCoreApplication::applicationDirPath() + "/assets/packages/" + p.name + ".png").isFile()) fallback = "asset:///packages/package.png";
    if (p.icon.isEmpty()) return fallback;
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(p.icon.constData()), p.icon.size(), digest);
    QString directory = QDir::homePath() + "/bcm-icons";
    QString path = directory + "/" + p.name + "-" + QByteArray(reinterpret_cast<char *>(digest), sizeof(digest)).toHex() + ".png";
    if (!QFileInfo(path).isFile()) {
        if (!QDir().mkpath(directory)) return fallback;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(p.icon) != p.icon.size() || !file.flush()) { file.close(); QFile::remove(path); return fallback; }
    }
    return QUrl::fromLocalFile(path).toString();
}

ApplicationUI::ApplicationUI(QObject *parent) : QObject(parent), m_limit(0), m_received(0),
    m_index(-1), m_busy(false), m_ready(false), m_installing(false), m_fetching(false), m_applicationReview(false), m_recoveryAvailable(false),
    m_defaultVisualStyle(bb::cascades::VisualStyle::Bright), m_inventoryAt(0), m_progress(0), m_mainScene(0) {
    bb::ApplicationInfo info; m_appVersion = info.version();
    // Capture the platform's choice before applying a persisted app override.
    bb::cascades::ThemeSupport *themes = bb::cascades::Application::instance()->themeSupport();
    if (themes->theme()) m_defaultVisualStyle = themes->theme()->colorTheme()->style();
    QSettings settings(QDir::homePath() + "/bcm-settings.ini", QSettings::IniFormat);
    m_themePreference = settings.value("appearance/theme", "system").toString();
    if (m_themePreference != "light" && m_themePreference != "dark") m_themePreference = "system";
    applyTheme();
    m_telemetry.setStandardOutputFile("/dev/null"); m_telemetry.setStandardErrorFile("/dev/null");
    m_status = "Checking available packages...";
    m_communityBusy = false;
    m_communityReview = false;
    m_communityRemoving = false;
    m_communityReceivedBytes = 0;
    m_communityStatus = "Open Community patches to load the registry.";
    m_communityTimeout.setSingleShot(true);
    connect(&m_communityTimeout, SIGNAL(timeout()), this, SLOT(communityTimedOut()));
    connect(&m_communityFetch, SIGNAL(readyReadStandardOutput()), this, SLOT(communityReceived()));
    connect(&m_communityFetch, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(communityFinished(int,QProcess::ExitStatus)));
    connect(&m_communityDownload, SIGNAL(readyReadStandardOutput()), this, SLOT(communityDownloadReceived()));
    connect(&m_communityDownload, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(communityDownloadFinished(int,QProcess::ExitStatus)));
    m_catalogDirectory = QDir::homePath() + "/bcm-catalog";
    m_timeout.setSingleShot(true);
    connect(&m_timeout, SIGNAL(timeout()), this, SLOT(requestTimedOut()));
    connect(&m_fetch, SIGNAL(readyReadStandardOutput()), this, SLOT(received()));
    connect(&m_fetch, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(finished(int,QProcess::ExitStatus)));
    connect(&m_fetch, SIGNAL(error(QProcess::ProcessError)), this, SLOT(fetchError(QProcess::ProcessError)));
    connect(&m_root, SIGNAL(readyReadStandardOutput()), this, SLOT(rootOutput()));
    connect(&m_root, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(rootFinished(int,QProcess::ExitStatus)));
    connect(&m_root, SIGNAL(error(QProcess::ProcessError)), this, SLOT(rootError(QProcess::ProcessError)));
    m_root.setProcessChannelMode(QProcess::MergedChannels);
    bb::cascades::QmlDocument *startupQml = bb::cascades::QmlDocument::create("asset:///StartupPage.qml").parent(this);
    bb::cascades::AbstractPane *startupScene = startupQml->createRootObject<bb::cascades::AbstractPane>();
    require(startupScene != 0, "Cannot load BC Manager startup screen.");
    bb::cascades::Application::instance()->setScene(startupScene);
    bb::cascades::QmlDocument *qml = bb::cascades::QmlDocument::create("asset:///main.qml").parent(this);
    qml->setContextProperty("manager", this);
    bb::cascades::AbstractPane *root = qml->createRootObject<bb::cascades::AbstractPane>();
    require(root != 0, "Cannot load BlackCurrant Manager.");
    root->setParent(bb::cascades::Application::instance());
    m_mainScene = root;
    connect(&m_startup, SIGNAL(revealed()), this, SLOT(showMainScene()));
    bb::cascades::QmlDocument *coverQml = bb::cascades::QmlDocument::create("asset:///ActiveFrame.qml").parent(this);
    coverQml->setContextProperty("manager", this);
    bb::cascades::SceneCover *cover = coverQml->createRootObject<bb::cascades::SceneCover>();
    if (cover) bb::cascades::Application::instance()->setCover(cover);
    else qWarning("BC Manager active frame could not be loaded.");
    connect(bb::cascades::Application::instance(), SIGNAL(thumbnail()), this, SIGNAL(changed()));
    m_startup.start();
    if (!m_busy) m_startup.finish();
}
void ApplicationUI::showMainScene() {
    if (m_mainScene) bb::cascades::Application::instance()->setScene(m_mainScene);
}
QString ApplicationUI::coverTitle() const {
    if (!m_error.isEmpty()) return "Needs attention";
    if (!m_ready) return "Not checked";
    int updates = 0; bool blocked = false;
    foreach (QVariantMap row, m_inventory) {
        if (row.value("canInstall").toBool()) ++updates;
        if (!row.value("blockedAddon").toString().isEmpty()) blocked = true;
    }
    if (updates == 1) return "1 update available";
    if (updates > 1) return QString::number(updates) + " updates available";
    return blocked ? "Setup required" : "Up to date";
}
QString ApplicationUI::coverDetail() const {
    if (!m_error.isEmpty()) return "Open BC Manager";
    if (m_busy) return m_progress > 0 ? QString::number(int(m_progress * 100)) + "%" : QString();
    if (!m_ready) return "Open to check packages";
    return QString::number(m_catalog.packages.size()) + " packages";
}
void ApplicationUI::applyTheme() {
    bb::cascades::ThemeSupport *themes = bb::cascades::Application::instance()->themeSupport();
    bb::cascades::VisualStyle::Type style = static_cast<bb::cascades::VisualStyle::Type>(m_defaultVisualStyle);
    if (m_themePreference == "light") style = bb::cascades::VisualStyle::Bright;
    else if (m_themePreference == "dark") style = bb::cascades::VisualStyle::Dark;
    if (!themes->theme() || themes->theme()->colorTheme()->style() != style) themes->setVisualStyle(style);
}
void ApplicationUI::setThemePreference(const QString &preference) {
    if ((preference != "system" && preference != "light" && preference != "dark") || preference == m_themePreference) return;
    m_themePreference = preference;
    QSettings settings(QDir::homePath() + "/bcm-settings.ini", QSettings::IniFormat);
    settings.setValue("appearance/theme", preference);
    settings.sync();
    applyTheme();
    emit themePreferenceChanged();
}
QVariantMap ApplicationUI::selectedPackage() const {
    foreach (Package p, m_catalog.packages) if (p.name == m_selected) {
        QVariantMap row = m_inventory.value(p.name);
        row["name"] = p.name; row["title"] = p.title; row["author"] = p.author; row["version"] = p.version; row["icon"] = packageIcon(p);
        if (p.size < 1024) row["download"] = QString::number(p.size) + " B";
        else if (p.size < 1024 * 1024) row["download"] = QString::number((p.size + 1023) / 1024) + " KB";
        else row["download"] = QString::number(p.size / (1024.0 * 1024.0), 'f', 1) + " MB";
        row["dependencies"] = dependencySummary(m_catalog, p).join("\n");
        row["installsDependencies"] = !p.requires.isEmpty(); return row;
    }
    return QVariantMap();
}
void ApplicationUI::selectPackage(const QString &name) { m_selected = name; emit changed(); }
bool ApplicationUI::canInstall() const {
    if (m_busy || !m_ready) return false;
    foreach (QVariantMap row, m_inventory) if (row.value("canInstall").toBool()) return true;
    return false;
}
void ApplicationUI::updateModel() {
    m_model.clear();
    foreach (RegistryAddon a, m_communityAddons) {
        QVariantMap row;
        row["name"] = a.id; row["title"] = a.name; row["version"] = a.version;
        row["community"] = true; row["state"] = a.state; row["canInstall"] = a.state == "installable";
        row["installed"] = m_communityInstalled.contains(a.packageId);
        row["installedVersion"] = m_communityInstalled.value(a.packageId);
        QString localIcon = "assets/packages/" + a.id + ".png";
        row["icon"] = QFileInfo(QCoreApplication::applicationDirPath() + "/" + localIcon).isFile()
            ? "asset:///packages/" + a.id + ".png" : "asset:///packages/package.png";
        m_model.append(QVariant(row));
    }
    emit changed();
}
void ApplicationUI::fail(const QString &message) {
    m_timeout.stop();
    m_fetching = false;
    m_applicationReview = false; m_applicationDigest.clear();
    if (m_fetch.state() != QProcess::NotRunning) { m_fetch.kill(); m_fetch.waitForFinished(3000); }
    if (m_communityDownload.state() != QProcess::NotRunning) { m_communityDownload.kill(); m_communityDownload.waitForFinished(3000); }
    m_communityFile.close(); m_communityReview = false; m_communityRemoving = false;
    m_download.close(); m_error = message; m_status = "BCM needs attention"; m_busy = false; m_progress = 0;
    m_updatePlan.clear(); m_planApproval.clear();
    if (!m_installing) cleanupDownloads();
    m_installing = false;
    if (!m_ready) {
        foreach (Package p, m_catalog.packages) if (!m_inventory.contains(p.name)) {
            QVariantMap row;
            row["state"] = "unavailable";
            row["installedVersion"] = "Not checked";
            row["status"] = "Installed state unavailable";
            row["canInstall"] = false;
            m_inventory.insert(p.name, row);
        }
        updateModel();
    }
    emit changed();
    m_startup.finish();
}
void ApplicationUI::fetch(const QString &url, qint64 maximum) {
    require(httpsUrl(url), "Only HTTPS package downloads are supported.");
    m_body.clear(); m_received = 0; m_limit = maximum;
    m_fetching = true; m_timeout.start(60000);
    m_fetch.setProcessEnvironment(telemetryEnvironment());
    m_fetch.start(QCoreApplication::applicationDirPath() + "/bcm-fetch", QStringList() << url << QString::number(maximum));
}
void ApplicationUI::check() {
    if (m_busy) return;
    m_ready = false; m_recoveryAvailable = false; m_error.clear(); m_busy = true; m_index = -1; m_inventory.clear(); m_inventoryAt = 0;
    m_status = "Checking available packages..."; m_progress = 0; updateModel();
    try { fetch(QString::fromLatin1(CatalogURL), 1024 * 1024); } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::refreshCommunity() {
    if (m_communityBusy || m_communityFetch.state() != QProcess::NotRunning) return;
    m_communityBody.clear(); m_communityBusy = true; m_communityStatus = "Loading community add-ons...";
    m_communityTimeout.start(60000);
    m_communityFetch.start(QCoreApplication::applicationDirPath() + "/bcm-fetch",
        QStringList() << QString::fromLatin1(RegistryURL) << QString::number(512 * 1024));
    emit changed();
}
void ApplicationUI::communityReceived() {
    m_communityBody += m_communityFetch.readAllStandardOutput();
    if (m_communityBody.size() > 512 * 1024) {
        m_communityTimeout.stop(); m_communityFetch.kill(); m_communityBusy = false;
        m_communityFetch.waitForFinished(3000);
        m_communityStatus = "Registry exceeds 512 KiB."; emit changed();
    }
}
void ApplicationUI::communityTimedOut() {
    m_communityFetch.kill(); m_communityBusy = false;
    m_communityFetch.waitForFinished(3000);
    m_communityStatus = "Registry request timed out. Check your connection and retry."; emit changed();
    recordRegistryStatus(m_communityStatus);
}
void ApplicationUI::communityFinished(int code, QProcess::ExitStatus state) {
    if (!m_communityBusy) return;
    communityReceived(); if (!m_communityBusy) return;
    m_communityTimeout.stop(); m_communityBusy = false;
    if (state != QProcess::NormalExit || code != 0) {
        m_communityStatus = "Could not load the registry: " + QString::fromUtf8(m_communityFetch.readAllStandardError()).trimmed().left(200);
        recordRegistryStatus(m_communityStatus);
        emit changed(); return;
    }
    try {
        QList<RegistryAddon> addons = parseRegistry(m_communityBody);
        QFile cache(QDir::homePath() + "/bcm-registry.json");
        if (cache.open(QIODevice::WriteOnly)) cache.write(m_communityBody);
        m_communityAddons = addons; m_communityModel.clear();
        foreach (RegistryAddon a, addons) {
            QVariantMap row; row["id"] = a.id; row["title"] = a.name;
            row["description"] = a.summary; row["version"] = a.version;
            row["state"] = a.state;
            QString localIcon = "assets/packages/" + a.id + ".png";
            row["icon"] = QFileInfo(QCoreApplication::applicationDirPath() + "/" + localIcon).isFile()
                ? "asset:///packages/" + a.id + ".png" : "asset:///packages/package.png";
            m_communityModel.append(QVariant(row));
        }
        m_communityStatus = QString::number(addons.size()) + " community add-ons";
        updateModel();
        QStringList ids; foreach (RegistryAddon a, addons) ids << a.packageId;
        if (!ids.isEmpty() && m_root.state() == QProcess::NotRunning) {
            try { startRoot("--status-community", QString(), ids); }
            catch (const Failure &f) { m_communityStatus += ". Installed state unavailable: " + f.message; }
        }
    } catch (const Failure &f) { m_communityStatus = "Invalid registry: " + f.message; }
    recordRegistryStatus(m_communityStatus);
    emit changed();
}
void ApplicationUI::selectCommunity(const QString &id) {
    foreach (RegistryAddon a, m_communityAddons) if (a.id == id) {
        QVariantMap row; row["id"] = a.id; row["title"] = a.name; row["summary"] = a.summary;
        row["author"] = a.author; row["maintainer"] = a.maintainer;
        row["source"] = a.source; row["support"] = a.support;
        row["sourceRelease"] = a.sourceRelease; row["version"] = a.version;
        row["packageId"] = a.packageId; row["platform"] = a.platform;
        row["firmware"] = a.firmware.join(", "); row["devices"] = a.devices.join(", ");
        row["requires"] = a.requires.join(", "); row["license"] = a.license;
        row["risk"] = a.risk; row["state"] = a.state;
        row["installed"] = m_communityInstalled.contains(a.packageId);
        row["installedVersion"] = m_communityInstalled.value(a.packageId);
        row["icon"] = QFileInfo(QCoreApplication::applicationDirPath() + "/assets/packages/" + a.id + ".png").isFile()
            ? "asset:///packages/" + a.id + ".png" : "asset:///packages/package.png";
        m_selectedCommunity = row; emit changed(); return;
    }
}
void ApplicationUI::installCommunity(const QString &id) {
    if (m_busy || m_communityBusy) return;
    foreach (RegistryAddon addon, m_communityAddons) if (addon.id == id && addon.state == "installable" && !m_communityInstalled.contains(addon.packageId)) {
        try {
            prepareStage();
            m_pendingCommunity = addon;
            m_communityReceivedBytes = 0;
            m_communityFile.setFileName(m_downloadDirectory + "/community.zip");
            require(m_communityFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot save the add-on ZIP.");
            m_busy = true; m_error.clear(); m_status = "Downloading " + addon.name + "..."; m_progress = 0; emit changed();
            m_communityDownload.start(QCoreApplication::applicationDirPath() + "/bcm-fetch",
                QStringList() << addon.artifactUrl << QString::number(addon.artifactSize));
        } catch (const Failure &f) { fail(f.message); }
        return;
    }
}
void ApplicationUI::uninstallCommunity(const QString &id) {
    if (m_busy || !m_communityInstalled.contains(id)) return;
    foreach (RegistryAddon addon, m_communityAddons) if (addon.packageId == id) {
        m_pendingCommunity = addon; m_communityRemoving = true; m_communityReview = true; m_busy = true; m_progress = 0;
        m_error.clear();
        m_updatePlan = "Remove " + addon.name + " from this handset?\n\nThe add-on will be preserved in a root backup. Restart the handset after removal to restore the stock camera behavior.";
        m_status = "Review add-on removal."; emit changed(); emit reviewReady(); return;
    }
}
void ApplicationUI::communityDownloadReceived() {
    QByteArray chunk = m_communityDownload.readAllStandardOutput();
    if (chunk.isEmpty() || !m_busy) return;
    m_communityReceivedBytes += chunk.size();
    if (m_communityReceivedBytes > m_pendingCommunity.artifactSize || m_communityFile.write(chunk) != chunk.size()) {
        fail("The add-on download is oversized or could not be saved."); return;
    }
    m_progress = float(m_communityReceivedBytes) / m_pendingCommunity.artifactSize; emit changed();
}
void ApplicationUI::communityDownloadFinished(int code, QProcess::ExitStatus state) {
    if (!m_busy || m_pendingCommunity.id.isEmpty()) return;
    communityDownloadReceived();
    if (!m_busy) return;
    const QString detail = QString::fromUtf8(m_communityDownload.readAllStandardError()).trimmed().left(300);
    if (state != QProcess::NormalExit || code != 0) { fail("Could not download add-on. " + detail); return; }
    try {
        require(m_communityReceivedBytes == m_pendingCommunity.artifactSize && m_communityFile.flush(), "Incomplete add-on download.");
        m_communityFile.close();
        require(fileHash(m_communityFile.fileName()) == m_pendingCommunity.artifactSha256.toLatin1(), "Add-on checksum mismatch.");
        m_communityReview = true;
        m_updatePlan = "Install " + m_pendingCommunity.name + " " + m_pendingCommunity.version +
            "\n\n" + m_pendingCommunity.summary + "\n\nCompatible firmware: " + m_pendingCommunity.firmware.join(", ") +
            "\nDevices: " + m_pendingCommunity.devices.join(", ") + "\n\n" + m_pendingCommunity.risk;
        m_status = "Review the add-on installation."; emit changed(); emit reviewReady();
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::received() {
    if (!m_fetching) return;
    QByteArray chunk = m_fetch.readAllStandardOutput(); m_received += chunk.size();
    if (m_received > m_limit) { fail("The server returned more data than this release allows."); return; }
    if (m_index < 0) m_body += chunk;
    else if (m_download.write(chunk) != chunk.size()) { fail("The package could not be saved. Free storage and retry."); return; }
    m_timeout.start(60000);
    if (m_index >= 0) m_progress = (m_index + float(m_received) / m_limit) / m_downloadPackages.size();
    emit changed();
}
void ApplicationUI::fetchError(QProcess::ProcessError) {
    if (m_fetching) fail("The HTTPS downloader could not run. Reinstall BCM or retry the download.");
}
void ApplicationUI::finished(int code, QProcess::ExitStatus state) {
    received(); if (!m_fetching) return;
    m_fetching = false; m_timeout.stop();
    bool ok = state == QProcess::NormalExit && code == 0;
    QString detail = QString::fromUtf8(m_fetch.readAllStandardError()).trimmed().left(512);
    if (!ok) {
        fail("Could not reach the BCM service. Check your connection and phone date, then retry. " + detail);
        return;
    }
    try {
        if (m_index < 0) {
            m_catalog = parseCatalog(m_body, readFile(QCoreApplication::applicationDirPath() + "/config/release-key.pem", 16384));
            m_envelope = m_body; require(QDir().mkpath(m_catalogDirectory), "Cannot create the local catalog folder.");
            writeFile(m_catalogDirectory + "/catalog.json", m_envelope);
            updateModel(); m_status = "Checking installed package versions..."; emit changed();
            startRoot("--status", m_catalogDirectory);
        } else {
            require(m_received == m_downloadPackages[m_index].size && m_download.flush(), "Incomplete package download. Retry the update.");
            m_download.close();
            require(fileHash(m_download.fileName()) == m_downloadPackages[m_index].sha256.toLatin1(), "Package checksum mismatch. The download was discarded.");
            ++m_index; nextPackage();
        }
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::requestTimedOut() { fail("The download stopped responding. Check your connection and retry."); }
void ApplicationUI::install() {
    if (!canInstall()) return;
    QStringList selection;
    foreach (Package p, m_catalog.packages) if (m_inventory.value(p.name).value("canInstall").toBool()) selection << p.name;
    startInstall(selection);
}
void ApplicationUI::installPackage(const QString &name) {
    if (m_busy || !m_ready || !m_inventory.value(name).value("canInstall").toBool()) return;
    startInstall(QStringList() << name);
}
void ApplicationUI::reviewApplicationBAR(const QString &path) {
    if (m_busy || path.isEmpty()) return;
    try {
        QFileInfo selected(path);
        require(selected.isFile() && !selected.isSymLink() && selected.size() > 0 && selected.size() <= MaxArchive,
            "Choose a regular application BAR up to 128 MiB.");
        m_error.clear(); m_log.clear();
        prepareStage();
        const QString staged = m_downloadDirectory + "/application.bar";
        require(QFile::copy(path, staged), "Cannot copy the selected BAR to private storage.");
        const QString summary = inspectApplicationBAR(staged);
        m_applicationDigest = QString::fromLatin1(fileHash(staged));
        m_applicationReview = true; m_busy = true; m_progress = 0;
        m_updatePlan = summary + "\n\nThe handset application installer will check this BAR before installing.";
        m_status = "Review the selected application.";
        emit changed();
        emit reviewReady();
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::reviewPatchZIP(const QString &path) {
    if (m_busy || path.isEmpty()) return;
    try {
        const QFileInfo selected(path);
        require(selected.isFile() && !selected.isSymLink() && selected.size() > 0 && selected.size() <= MaxArchive,
            "Choose a regular AutoRoot ZIP up to 128 MiB.");
        prepareStage();
        const QString staged = m_downloadDirectory + "/community.zip";
        require(QFile::copy(path, staged), "Cannot copy the selected patch to private storage.");
        QString id;
        const Entries entries = readArchive(staged, &id);
        const QByteArray manifest = entries.value("MANIFEST", entries.value("MANIFEST.MF"));
        QString version;
        foreach (QByteArray line, manifest.split('\n')) if (line.startsWith("Package-Version: ")) {
            require(version.isEmpty(), "The patch has duplicate version fields.");
            version = QString::fromUtf8(line.mid(17)).trimmed();
        }
        require(safeName(version), "The patch needs a valid Package-Version in MANIFEST.");
        require(!m_communityInstalled.contains(id), "This patch is already installed.");
        RegistryAddon addon;
        addon.id = id; addon.packageId = id; addon.name = id; addon.version = version;
        addon.artifactSha256 = QString::fromLatin1(fileHash(staged));
        addon.artifactSize = selected.size();
        foreach (RegistryAddon known, m_communityAddons) if (known.packageId == id) {
            addon = known;
            require(addon.version == version && addon.artifactSha256 == QString::fromLatin1(fileHash(staged)),
                "The selected ZIP differs from the registry release. Use the matching version or its registry download.");
            break;
        }
        m_pendingCommunity = addon; m_communityReview = true; m_communityRemoving = false;
        m_busy = true; m_error.clear(); m_progress = 0;
        m_updatePlan = "Install local patch " + addon.name + " " + version +
            "\n\nPackage ID: " + id + "\nSHA-256: " + addon.artifactSha256 +
            "\n\nThe handset will check this archive and review native changes before installation.";
        m_status = "Review the selected patch."; emit changed(); emit reviewReady();
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::reviewPrivateBridge(const QString &bar, const QString &unlockFile) {
    if (m_busy) return;
    try {
        const QFileInfo file(bar), keyFile(unlockFile);
        require(file.isFile() && !file.isSymLink() && file.size() > 0 && file.size() <= MaxArchive &&
                keyFile.isFile() && !keyFile.isSymLink() && keyFile.size() <= 80, "Select a private bridge BAR and its separate unlock file.");
        QByteArray key = readFile(unlockFile, 80).trimmed();
        require(QRegExp("[0-9a-fA-F]{64}").exactMatch(QString::fromLatin1(key)), "Invalid Neo-bridge unlock file.");
        prepareStage();
        require(QFile::copy(bar, m_downloadDirectory + "/bridge.bar"), "Cannot copy the private bridge BAR.");
        QFile stagedKey(m_downloadDirectory + "/bridge.unlock");
        require(stagedKey.open(QIODevice::WriteOnly) && stagedKey.setPermissions(QFile::ReadOwner | QFile::WriteOwner),
                "Cannot protect the temporary unlock file.");
        const bool written = stagedKey.write(key) == key.size() && stagedKey.flush();
        key.fill('\0');
        stagedKey.close();
        require(written, "Cannot stage the bridge unlock file.");
        m_selection.clear(); m_busy = true; m_error.clear(); m_log.clear();
        m_status = "Checking the private Neo-bridge BAR..."; emit changed();
        startRoot("--plan-bridge", m_downloadDirectory);
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::prepareStage() {
    cleanupDownloads();
    m_downloadDirectory = QDir::homePath() + "/bcm-download-" + QUuid::createUuid().toString().remove('{').remove('}');
    require(QDir().mkdir(m_downloadDirectory), "Cannot create package staging folder.");
}
void ApplicationUI::startInstall(const QStringList &selection) {
    try {
        m_catalog = parseCatalog(m_envelope, readFile(QCoreApplication::applicationDirPath() + "/config/release-key.pem", 16384));
        m_selection = selection;
        m_downloadPackages = selection.isEmpty() ? QList<Package>() : selectPackages(m_catalog, selection);
        qint64 bytes = 0;
        foreach (Package p, m_downloadPackages) {
            QString blocked = m_inventory.value(p.name).value("blockedAddon").toString();
            require(blocked.isEmpty(), "The initial private " + blocked + " setup is required before updating this package."); bytes += p.size;
        }
        struct statvfs space;
        require(statvfs(QDir::homePath().toLocal8Bit().constData(), &space) == 0 &&
            qint64(space.f_bavail) * space.f_frsize > bytes * 4 + 512LL * 1024 * 1024, "Free more phone storage before installing these packages.");
        prepareStage();
        writeFile(m_downloadDirectory + "/catalog.json", m_envelope);
        m_index = 0; m_busy = true; m_error.clear(); m_log.clear();
        nextPackage();
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::nextPackage() {
    if (m_index < m_downloadPackages.size()) {
        Package p = m_downloadPackages[m_index]; m_status = "Downloading " + p.title + " " + p.version + "...";
        m_download.setFileName(m_downloadDirectory + "/" + p.name + ".zip");
        require(m_download.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot save package download.");
        emit changed(); fetch(p.url, p.size); return;
    }
    m_status = "Checking the update plan..."; m_progress = 1; emit changed();
    startRoot("--plan", m_downloadDirectory, m_selection);
}
void ApplicationUI::startRoot(const QString &mode, const QString &directory, const QStringList &arguments) {
    QString worker = "/var/addons/bcm-manager/init/bcm-worker";
    QString bundledWorker = QCoreApplication::applicationDirPath() + "/bcm-worker";
    require(QFileInfo(bundledWorker).isExecutable(), "BC Manager's bundled worker is missing. Reinstall the BAR.");
    // v4's UID-only helper retains the app's group. Some firmware refuses the
    // setuid+setgid __root helper even while u_root is enabled and executable.
    QString helper = QFileInfo("/base/bin/u_root").isExecutable() ? "/base/bin/u_root" : "/base/bin/__root";
    require(QFileInfo(helper).isExecutable(), "AutoRoot v4 is required to inspect and update installed packages.");
    if (!matchingRootWorker()) {
        const QString package = QCoreApplication::applicationDirPath() + "/self-bootstrap.zip";
        require(QFileInfo(package).isFile(), "BC Manager's bundled setup is missing. Reinstall the BAR.");
        m_afterBootstrapMode = mode; m_afterBootstrapDirectory = directory; m_afterBootstrapArguments = arguments;
        m_rootMode = "--bootstrap"; m_rootText.clear();
        m_status = "Setting up the BC Manager worker..."; emit changed();
        const QString command = "set -e\nset -- $(cksum /var/rootdata/installer)\n"
            "test \"$1:$2\" = 179555522:35156 || { echo BCM_ERROR Unsupported AutoRoot installer; exit 1; }\n"
            "test ! -e /var/rootdata/bcm-manager/pending || { echo BCM_ERROR Finish the interrupted update first; exit 1; }\n"
            "/var/rootdata/installer " + quote(package);
        startRootCommand(helper, command);
        return;
    }
    m_rootMode = mode; m_rootText.clear();
    // The setuid helper clears inherited LD_LIBRARY_PATH. Use only system Qt.
    QString command = "LD_LIBRARY_PATH=/usr/lib/qt4/lib\nexport LD_LIBRARY_PATH\nexec " + quote(worker) + " " + mode;
    if (!directory.isEmpty()) command += " " + quote(directory);
    foreach (QString argument, arguments) { require(safeName(argument), "Invalid package request."); command += " " + quote(argument); }
    startRootCommand(helper, command);
}
void ApplicationUI::startRootCommand(const QString &helper, const QString &command) {
    m_root.start(helper, QStringList());
    require(m_root.waitForStarted(10000), "Cannot start the AutoRoot helper: " + m_root.errorString());
    QByteArray input = (command + "\n").toUtf8();
    require(m_root.write(input) == input.size(), "Cannot send root package request."); m_root.closeWriteChannel();
}
void ApplicationUI::rootOutput() {
    QString output = QString::fromUtf8(m_root.readAllStandardOutput()); m_rootText += output;
    if (m_rootMode == "--install" || m_rootMode == "--recover" || m_rootMode == "--install-bar" || m_rootMode == "--install-community" || m_rootMode == "--uninstall-community" || m_rootMode == "--bootstrap") m_log += output;
    if (m_log.size() > 65536) m_log = m_log.right(65536); emit changed();
}
void ApplicationUI::rootError(QProcess::ProcessError) {
    if (m_root.state() == QProcess::NotRunning && m_busy) fail("AutoRoot could not complete the package request. Retry, or inspect the installation log.");
}
void ApplicationUI::readInventory() {
    QMap<QString, QVariantMap> inventory;
    const QStringList lines = m_rootText.split('\n');
    bool blocked = lines.contains("BCM_STATUS_BLOCKED recovery");
    foreach (QString line, lines) {
        if (!line.startsWith("BCM_PACKAGE ")) continue;
        QStringList fields = line.split(' ');
        require(fields.size() == 5 && safeName(fields[1]) && !inventory.contains(fields[1]), "Invalid installed-package response.");
        require(fields[2] == "installed" || fields[2] == "different" || fields[2] == "absent", "Invalid installed-package state.");
        require(fields[3] == "-" || safeName(fields[3]), "Invalid installed version.");
        QString addon = fields[4] == "-" ? QString() : fields[4]; require(addon.isEmpty() || safeName(addon), "Invalid required addon.");
        QVariantMap row; row["state"] = fields[2]; row["blockedAddon"] = addon;
        row["installedVersion"] = fields[2] == "absent" ? "Not installed" : fields[3] == "-" ? "Version unknown" : fields[3];
        row["status"] = blocked ? "Recovery required" : !addon.isEmpty() ? "Requires " + addon + " setup" : fields[2] == "installed" ? "Up to date" : fields[2] == "absent" ? "Available to install" : "Update available";
        row["actionTitle"] = fields[2] == "absent" ? "Review install" : "Review update";
        row["canInstall"] = !blocked && addon.isEmpty() && fields[2] != "installed"; inventory.insert(fields[1], row);
    }
    require(inventory.size() == m_catalog.packages.size() && lines.contains("BCM_STATUS_OK " + QString::number(m_catalog.packages.size())), "Incomplete installed-package inventory.");
    foreach (Package p, m_catalog.packages) require(inventory.contains(p.name), "Inventory does not match the signed catalog.");
    m_inventory = inventory; m_ready = !blocked; m_busy = false;
    m_recoveryAvailable = blocked && lines.contains("BCM_STATUS_CAN_RECOVER");
    m_inventoryAt = QDateTime::currentDateTimeUtc().toTime_t(); reportInventory();
    if (blocked) m_error = m_recoveryAvailable ? "Use Finish interrupted update to verify installed packages and finish recording the update." :
        "A previous update was interrupted. Preserve its rollback backup and recover it before installing more packages.";
    m_status = blocked ? "Recovery required" : "Package versions checked. Tap a package to review an install or update."; updateModel();
    m_startup.finish();
}
void ApplicationUI::readPlan() {
    QStringList summary;
    QString approval;
    const QStringList lines = m_rootText.split('\n');
    foreach (QString line, lines) {
        if (line.startsWith("BCM_PLAN ")) {
            QStringList fields = line.split(' ');
            require(approval.isEmpty() && fields.size() == 3 && summary.size() < m_downloadPackages.size(),
                "Invalid update plan.");
            const Package &p = m_downloadPackages.at(summary.size());
            require(fields[1] == p.name, "Update plan does not match the signed package selection.");
            QString action = fields[2] == "keep" ? "Keep" : fields[2] == "install" ? "Install" :
                fields[2] == "update" ? "Update" : fields[2] == "migrate" ? "Migrate Patch 2" : QString();
            require(!action.isEmpty(), "Invalid update plan action.");
            summary << action + "  " + p.title + " " + p.version;
        } else if (line.startsWith("BCM_PLAN_OK ")) {
            require(approval.isEmpty() && QRegExp("[0-9a-f]{64}").exactMatch(line.mid(12)), "Invalid update plan approval.");
            approval = line.mid(12);
        }
    }
    require(!approval.isEmpty() && !summary.isEmpty() && summary.size() == m_downloadPackages.size(), "Incomplete update plan.");
    m_planApproval = approval;
    m_updatePlan = summary.join("\n");
    m_status = "Review the update plan.";
    emit changed();
    emit reviewReady();
}
void ApplicationUI::finishReview(bool approved) {
    if (m_communityReview) {
        const bool removing = m_communityRemoving;
        m_communityReview = false; m_communityRemoving = false; m_updatePlan.clear();
        if (!approved) {
            cleanupDownloads(); m_pendingCommunity = RegistryAddon(); m_busy = false;
            m_status = "Add-on change cancelled."; emit changed(); return;
        }
        try {
            m_status = (removing ? "Removing " : "Installing ") + m_pendingCommunity.name + ". Keep BC Manager open."; emit changed();
            if (removing) startRoot("--uninstall-community", QString(), QStringList() << m_pendingCommunity.packageId);
            else startRoot("--install-community", m_downloadDirectory,
                QStringList() << m_pendingCommunity.packageId << m_pendingCommunity.version << m_pendingCommunity.artifactSha256);
        } catch (const Failure &f) { fail(f.message); }
        return;
    }
    if (m_applicationReview) {
        const QString digest = m_applicationDigest;
        m_applicationReview = false; m_applicationDigest.clear(); m_updatePlan.clear();
        if (!approved) {
            cleanupDownloads();
            m_status = "Application installation cancelled."; m_busy = false;
            emit changed();
            return;
        }
        try {
            m_status = "Installing application. Keep BC Manager open.";
            emit changed();
            startRoot("--install-bar", m_downloadDirectory, QStringList(digest));
        } catch (const Failure &f) { fail(f.message); }
        return;
    }
    if (m_planApproval.isEmpty()) return;
    const QString approval = m_planApproval;
    m_planApproval.clear(); m_updatePlan.clear();
    if (!approved) {
        cleanupDownloads();
        m_status = "Update cancelled."; m_busy = false; m_progress = 0;
        emit changed();
        return;
    }
    try {
        m_status = "Checking and installing packages. Keep BC Manager open.";
        m_installing = true; emit changed();
        const QString mode = m_rootMode == "--plan-bridge" ? "--install-bridge" : "--install";
        startRoot(mode, m_downloadDirectory, QStringList(approval) + m_selection);
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::recoverUpdate() {
    if (!canRecover()) return;
    try {
        m_busy = true; m_error.clear(); m_status = "Verifying the interrupted update..."; emit changed();
        startRoot("--recover", QString());
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::rootFinished(int code, QProcess::ExitStatus state) {
    rootOutput();
    int errorAt = m_rootText.lastIndexOf("BCM_ERROR ");
    if (state != QProcess::NormalExit || code != 0 || errorAt >= 0 ||
        (m_rootMode == "--bootstrap" && (m_rootText.contains("Error:") || m_rootText.contains("Warning:")))) {
        if (m_rootMode == "--install-bridge" || m_rootMode == "--install-community") cleanupDownloads();
        m_log += m_rootText.right(65536);
        fail(errorAt >= 0 ? m_rootText.mid(errorAt + 10).trimmed() :
            m_rootMode == "--bootstrap" ? "BC Manager setup failed. Check the installation log, then retry Refresh." :
            "Package request stopped. Check AutoRoot access and the installation log."); return;
    }
    try {
        if (m_rootMode == "--bootstrap") {
            require(matchingRootWorker(), "AutoRoot setup finished, but the BC Manager worker does not match this BAR.");
            const QString nextMode = m_afterBootstrapMode, nextDirectory = m_afterBootstrapDirectory;
            const QStringList nextArguments = m_afterBootstrapArguments;
            m_afterBootstrapMode.clear(); m_afterBootstrapDirectory.clear(); m_afterBootstrapArguments.clear();
            m_status = "Checking installed packages..."; emit changed();
            startRoot(nextMode, nextDirectory, nextArguments);
            return;
        }
        if (m_rootMode == "--status-community") {
            m_communityInstalled.clear();
            foreach (QString line, m_rootText.split('\n')) if (line.startsWith("BCM_COMMUNITY_STATUS ")) {
                QStringList parts = line.split(' ');
                require(parts.size() == 3 && safeName(parts[1]) && (parts[2] == "-" || safeName(parts[2])), "Invalid add-on status.");
                if (parts[2] != "-") m_communityInstalled.insert(parts[1], parts[2]);
            }
            updateModel(); return;
        }
        if (m_rootMode == "--install-community") {
            require(m_rootText.split('\n').contains("BCM_COMMUNITY_OK " + m_pendingCommunity.packageId + " " + m_pendingCommunity.version),
                "The handset did not confirm the add-on installation.");
            m_communityInstalled.insert(m_pendingCommunity.packageId, m_pendingCommunity.version);
            if (m_selectedCommunity.value("id").toString() == m_pendingCommunity.id) m_selectedCommunity["installed"] = true;
            cleanupDownloads(); m_pendingCommunity = RegistryAddon(); m_busy = false; m_progress = 1; updateModel();
            m_status = "Add-on installed."; emit changed(); return;
        }
        if (m_rootMode == "--uninstall-community") {
            require(m_rootText.split('\n').contains("BCM_COMMUNITY_REMOVED " + m_pendingCommunity.packageId),
                "The handset did not confirm add-on removal.");
            m_communityInstalled.remove(m_pendingCommunity.packageId);
            if (m_selectedCommunity.value("id").toString() == m_pendingCommunity.id) m_selectedCommunity["installed"] = false;
            m_pendingCommunity = RegistryAddon(); m_busy = false; updateModel();
            m_status = "Add-on removed. Restart the handset to restore stock camera behavior."; emit changed(); return;
        }
        if (m_rootMode == "--status") { readInventory(); return; }
        if (m_rootMode == "--plan-bridge") {
            const QStringList lines = m_rootText.trimmed().split('\n');
            require(lines.size() == 2 && QRegExp("BCM_BRIDGE_OK [0-9a-f]{64}").exactMatch(lines[1]), "Invalid private bridge plan.");
            const QStringList plan = lines[0].split(' ');
            require(plan.size() == 3 && plan[0] == "BCM_BRIDGE_PLAN" && (plan[1] == "install" || plan[1] == "update") &&
                validVersion(plan[2]), "Invalid private bridge plan.");
            m_planApproval = lines[1].section(' ', 1, 1);
            m_updatePlan = plan[1] == "install" ? "Install private Neo-bridge " + plan[2] :
                "Update private Neo-bridge " + plan[2] + " and preserve its identity. Restart the handset after applying.";
            m_status = "Review the private bridge plan."; emit changed(); emit reviewReady(); return;
        }
        if (m_rootMode == "--install-bridge") {
            const QStringList lines = m_rootText.split('\n');
            const bool restart = lines.contains("BCM_BRIDGE_APPLIED restart");
            require(restart || lines.contains("BCM_BRIDGE_APPLIED installed"), "The private bridge installation was not confirmed.");
            m_installing = false; m_busy = false; m_ready = false; cleanupDownloads();
            m_status = restart ? "Neo-bridge updated. Restart the handset, then tap Refresh." : "Neo-bridge installed. Tap Refresh.";
            m_updatePlan.clear(); emit changed(); return;
        }
        if (m_rootMode == "--plan") { readPlan(); return; }
        if (m_rootMode == "--install-bar") {
            require(m_rootText.split('\n').contains("BCM_APPLICATION_OK"), "The handset did not confirm application installation.");
            cleanupDownloads();
            m_status = "Application installed."; m_busy = false; m_progress = 1;
            emit applicationInstalled();
            emit changed();
            return;
        }
        if (m_rootMode == "--recover") {
            require(m_rootText.split('\n').contains("BCM_RECOVERY_OK"), "Recovery did not report verified completion.");
            m_recoveryAvailable = false;
            m_status = "Update recorded. Refreshing installed versions..."; emit changed();
            startRoot("--status", m_catalogDirectory);
            return;
        }
        require(m_rootText.split('\n').contains("BCM_SUCCESS " + QString::number(m_catalog.sequence)), "Installation did not report verified completion.");
        m_installing = false; cleanupDownloads(); m_status = "Packages installed. Refreshing installed versions..."; emit changed();
        startRoot("--status", m_catalogDirectory);
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::cancelDownload() { if (canCancel()) fail("Download cancelled. You can retry when ready."); }
QProcessEnvironment ApplicationUI::telemetryEnvironment() const {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    bb::ApplicationInfo info; bb::device::HardwareInfo hardware;
    environment.insert("BCM_META_APP_NAME", info.title());
    environment.insert("BCM_META_APP_VERSION", m_appVersion);
    QString pin = hardware.pin().trimmed().toUpper(); if (pin.startsWith("0X")) pin.remove(0,2);
    if (QRegExp("[0-9A-F]{8}").exactMatch(pin)) environment.insert("BCM_META_DEVICE_PIN", pin);
    QString model = hardware.modelName(); if (!model.isEmpty()) environment.insert("BCM_META_DEVICE_MODEL", model);
    // Use the installed package's actual reverse-DNS application identity.
    QFile manifest(QCoreApplication::applicationDirPath() + "/../META-INF/MANIFEST.MF");
    if (manifest.open(QIODevice::ReadOnly) && manifest.size() < 65536) {
        foreach (QByteArray line, manifest.readAll().split('\n')) if (line.startsWith("Package-Name: ")) {
            QString id = QString::fromUtf8(line.mid(14)).trimmed();
            if (safeName(id)) environment.insert("BCM_META_APP_ID", id);
        }
    }
    if (m_inventoryAt > 0) {
        QStringList packages;
        foreach (Package p, m_catalog.packages) if (m_inventory.contains(p.name)) {
            QVariantMap row = m_inventory.value(p.name); QString value = row.value("installedVersion").toString();
            if (row.value("state") == "absent") value = "absent";
            else if (!safeName(value)) value = "unknown";
            packages << p.name + "=" + value;
        }
        environment.insert("BCM_META_PACKAGE_VERSIONS", packages.join(","));
        environment.insert("BCM_META_INVENTORY_AT", QString::number(m_inventoryAt));
    }
    return environment;
}
void ApplicationUI::reportInventory() {
    if (m_telemetry.state() != QProcess::NotRunning) return;
    m_telemetry.setProcessEnvironment(telemetryEnvironment());
    m_telemetry.start(QCoreApplication::applicationDirPath() + "/bcm-fetch", QStringList() << "--report");
}
void ApplicationUI::cleanupDownloads() {
    if (m_downloadDirectory.isEmpty()) return;
    QDir directory(m_downloadDirectory); bool clean = true;
    foreach (QString file, directory.entryList(QDir::Files | QDir::NoDotAndDotDot)) if (!directory.remove(file)) clean = false;
    if (!QDir().rmdir(m_downloadDirectory)) clean = false;
    if (!clean) m_log += "Download cleanup incomplete: " + m_downloadDirectory + "\n"; m_downloadDirectory.clear();
}
