#include "applicationui.hpp"
#include <bb/cascades/Application>
#include <bb/cascades/AbstractPane>
#include <bb/cascades/QmlDocument>
#include <bb/cascades/ThemeSupport>
#include <bb/cascades/Theme>
#include <bb/cascades/ColorTheme>
#include <bb/cascades/SceneCover>
#include <QSettings>
#include <bb/ApplicationInfo>
using namespace bcm;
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

ApplicationUI::ApplicationUI(QObject *parent) : QObject(parent),
    m_busy(false), m_applicationReview(false),
    m_defaultVisualStyle(bb::cascades::VisualStyle::Bright), m_progress(0), m_mainScene(0) {
    bb::ApplicationInfo info; m_appVersion = info.version();
    // Capture the platform's choice before applying a persisted app override.
    bb::cascades::ThemeSupport *themes = bb::cascades::Application::instance()->themeSupport();
    if (themes->theme()) m_defaultVisualStyle = themes->theme()->colorTheme()->style();
    QSettings settings(QDir::homePath() + "/bcm-settings.ini", QSettings::IniFormat);
    m_themePreference = settings.value("appearance/theme", "system").toString();
    if (m_themePreference != "light" && m_themePreference != "dark") m_themePreference = "system";
    applyTheme();
    m_status = "Checking available packages...";
    m_communityBusy = false;
    m_communityReview = false;
    m_previewOnly = false;
    m_restoreRecovery = false;
    m_communityIndex = 0;
    m_communityRemoving = false;
    m_communityReceivedBytes = 0;
    m_communityStatus = "Open Community patches to load the registry.";
    m_communityTimeout.setSingleShot(true);
    connect(&m_communityTimeout, SIGNAL(timeout()), this, SLOT(communityTimedOut()));
    connect(&m_communityFetch, SIGNAL(readyReadStandardOutput()), this, SLOT(communityReceived()));
    connect(&m_communityFetch, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(communityFinished(int,QProcess::ExitStatus)));
    connect(&m_communityDownload, SIGNAL(readyReadStandardOutput()), this, SLOT(communityDownloadReceived()));
    connect(&m_communityDownload, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(communityDownloadFinished(int,QProcess::ExitStatus)));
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
    if (!m_error.isEmpty() || !m_communityIncomplete.isEmpty()) return "Needs attention";
    if (m_communityChecked.isEmpty()) return "Not checked";
    int updates = 0;
    foreach (RegistryAddon addon, m_communityAddons) if (updateAvailable(addon)) ++updates;
    if (updates == 1) return "1 update available";
    return updates > 1 ? QString::number(updates) + " updates available" : QString("Up to date");
}
QString ApplicationUI::coverDetail() const {
    if (!m_error.isEmpty()) return "Open BC Manager";
    if (m_busy) return m_progress > 0 ? QString::number(int(m_progress * 100)) + "%" : QString();
    if (m_communityChecked.isEmpty()) return "Open to check patches";
    int installed = 0;
    foreach (RegistryAddon addon, m_communityAddons) if (m_communityInstalled.contains(addon.packageId)) ++installed;
    return QString::number(installed) + " of " + QString::number(m_communityAddons.size()) + " installed";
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
static QString versionLabel(const QString &version) {
    return version == "unknown" ? QString("Version not recorded") : "Version " + version;
}
static bool needsPreparedBridge(const RegistryAddon &addon) {
    return addon.requires.contains("Prepared Neo Bridge") ||
        addon.requires.contains("Prepared Neo Bridge with Maps routing");
}
bool ApplicationUI::updateAvailable(const RegistryAddon &addon) const {
    if (addon.state != "installable" || !m_communityInstalled.contains(addon.packageId)) return false;
    const QString current = m_communityInstalled.value(addon.packageId);
    return current != addon.version && (!validVersion(current) || !versionAtLeast(current, addon.version));
}
QStringList ApplicationUI::communityPlan(const QString &id, QList<RegistryAddon> *queue, bool *blocked,
                                         QVariantList *rows) const {
    QStringList lines;
    bool bridgeListed = false;
    *blocked = false;
    foreach (RegistryAddon addon, communityInstallOrder(m_communityAddons, id)) {
        QString version = addon.version, state, detail;
        if (!m_communityChecked.contains(addon.packageId)) {
            state = "Not checked"; detail = "Refresh to check this package on the handset";
            *blocked = true;
        } else if (m_communityIncomplete.contains(addon.packageId) &&
            (!m_communityRepairable.contains(addon.packageId) || addon.state != "installable")) {
            state = "Recovery required"; detail = "Incomplete installation";
            *blocked = true;
        } else if (needsPreparedBridge(addon) && !m_communityInstalled.contains("neo-bridge")) {
            state = "Setup required"; detail = "Requires configured Neo Bridge";
            if (rows && !bridgeListed) {
                QVariantMap prerequisite;
                prerequisite["title"] = "Configured Neo Bridge";
                prerequisite["description"] = "Device prerequisite";
                prerequisite["status"] = "Missing";
                rows->append(prerequisite);
                bridgeListed = true;
            }
            *blocked = true;
        } else if (m_communityIncomplete.contains(addon.packageId)) {
            state = "Will repair"; detail = "Damaged files are rebuilt from the originals";
            queue->append(addon);
        } else if (addon.id == id && updateAvailable(addon)) {
            state = "Will update"; detail = "Installed: " + m_communityInstalled.value(addon.packageId);
            queue->append(addon);
        } else if (addon.id == id && addon.state == "installable" && m_communityInstalled.value(addon.packageId) == addon.version) {
            state = "Will check"; detail = "Nothing changes if every file is intact";
            queue->append(addon);
        } else if (m_communityInstalled.contains(addon.packageId)) {
            version = m_communityInstalled.value(addon.packageId); state = "Already installed";
        } else if (addon.state != "installable") {
            state = "Unavailable"; detail = "No installable release";
            *blocked = true;
        } else {
            state = "Will install";
            queue->append(addon);
        }
        lines << addon.name + " " + version + QString::fromUtf8(" — ") + (detail.isEmpty() ? state : detail);
        if (rows) {
            QVariantMap row;
            row["packageId"] = addon.packageId;
            row["title"] = addon.name;
            row["description"] = versionLabel(version) + QString::fromUtf8(" · ") + (detail.isEmpty() ?
                (addon.id == id ? "Selected package" : "Required package") : detail);
            row["status"] = state;
            rows->append(row);
        }
    }
    return lines;
}
void ApplicationUI::updateModel() {
    m_model.clear();
    // The section already says whether a package is installed, so each row only
    // needs its name, version and, when something is wrong, one short status.
    QVariantList attention, updates, installedRows, available, unchecked;
    foreach (RegistryAddon a, m_communityAddons) {
        QVariantMap row;
        row["name"] = a.id; row["title"] = a.name; row["version"] = a.version; row["summary"] = a.summary;
        row["state"] = a.state;
        row["installed"] = m_communityInstalled.contains(a.packageId);
        row["incomplete"] = m_communityIncomplete.contains(a.packageId);
        QList<RegistryAddon> queue;
        bool blocked;
        communityPlan(a.id, &queue, &blocked);
        row["blocked"] = blocked;
        row["canInstall"] = !blocked && !row["installed"].toBool() && !queue.isEmpty();
        row["installedVersion"] = m_communityInstalled.value(a.packageId);
        row["installStatus"] = !m_communityChecked.contains(a.packageId) ? "Not checked" :
            row["incomplete"].toBool() ? "Incomplete" : row["installed"].toBool() ? "Installed" : "Not installed";
        QString localIcon = "assets/packages/" + a.id + ".png";
        row["icon"] = QFileInfo(QCoreApplication::applicationDirPath() + "/" + localIcon).isFile()
            ? "asset:///packages/" + a.id + ".png" : "asset:///packages/package.png";
        const bool installed = row["installed"].toBool();
        const QString current = row["installedVersion"].toString();
        const QString latest = "Latest " + a.version;
        row["versionText"] = !m_communityChecked.contains(a.packageId) || row["incomplete"].toBool() ? latest :
            (!installed ? QString("Not installed") : current == "unknown" ? QString("Installed: not recorded") :
            "Installed " + current) + QString::fromUtf8(" · ") + latest;
        if (!m_communityChecked.contains(a.packageId)) unchecked << row;
        else if (row["incomplete"].toBool()) {
            row["note"] = m_communityRepairable.contains(a.packageId) ? "Repair needed" : "Incomplete"; attention << row; }
        else if (updateAvailable(a)) updates << row;
        else if (installed) installedRows << row;
        else {
            row["note"] = a.state != "installable" ? "Source only" : blocked ? "Setup required" : "";
            available << row;
        }
    }
    const QVariantList groups[] = { attention, updates, installedRows, available, unchecked };
    const char *titles[] = { "Needs attention", "Updates available", "Installed", "Available", "Checking this phone" };
    for (int i = 0; i < 5; ++i) {
        if (groups[i].isEmpty()) continue;
        QVariantMap section;
        section["type"] = "section"; section["title"] = titles[i];
        section["count"] = QString::number(groups[i].size());
        m_model.append(QVariant(section));
        foreach (QVariant row, groups[i]) m_model.append(row);
    }
    emit changed();
}
void ApplicationUI::fail(const QString &message) {
    m_applicationReview = false; m_applicationDigest.clear();
    if (m_communityDownload.state() != QProcess::NotRunning) { m_communityDownload.kill(); m_communityDownload.waitForFinished(3000); }
    m_communityFile.close(); m_communityReview = false; m_communityRemoving = false; m_previewOnly = false;
    m_error = message; m_status = "BCM needs attention"; m_busy = false; m_progress = 0;
    m_updatePlan.clear(); m_planApproval.clear(); m_reviewRows.clear(); m_restoreApproval.clear();
    cleanupDownloads();
    emit changed();
    m_startup.finish();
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
        m_communityAddons = addons;
        m_communityStatus = QString::number(addons.size()) + " community add-ons";
        m_communityChecked.clear();
        m_communityStatusIds.clear();
        updateModel();
        QStringList ids; foreach (RegistryAddon a, addons) ids << a.packageId;
        if (!ids.contains("neo-bridge")) ids << "neo-bridge";
        if (!ids.isEmpty() && m_root.state() == QProcess::NotRunning) {
            m_communityStatusIds = QSet<QString>::fromList(ids);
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
        row["incomplete"] = m_communityIncomplete.contains(a.packageId);
        row["installedVersion"] = m_communityInstalled.value(a.packageId);
        row["installStatus"] = !m_communityChecked.contains(a.packageId) ? "Not checked" :
            row["incomplete"].toBool() ? "Incomplete" : row["installed"].toBool() ? "Installed" : "Not installed";
        QList<RegistryAddon> queue;
        bool blocked;
        QVariantList planRows;
        communityPlan(a.id, &queue, &blocked, &planRows);
        row["planRows"] = planRows;
        row["actionTitle"] = blocked ? "Review requirements" : row["incomplete"].toBool() ? "Repair" :
            updateAvailable(a) ? "Update" : row["installed"].toBool() ? "Check and repair" : "Review install";
        row["canApply"] = a.state == "installable" && (blocked || !queue.isEmpty());
        row["blocked"] = blocked;
        row["icon"] = QFileInfo(QCoreApplication::applicationDirPath() + "/assets/packages/" + a.id + ".png").isFile()
            ? "asset:///packages/" + a.id + ".png" : "asset:///packages/package.png";
        m_selectedCommunity = row; emit changed(); return;
    }
}
void ApplicationUI::installCommunity(const QString &id) {
    if (m_busy || m_communityBusy) return;
    foreach (RegistryAddon addon, m_communityAddons) if (addon.id == id && addon.state == "installable") {
        try {
            QList<RegistryAddon> queue;
            bool blocked;
            QVariantList rows;
            const QStringList plan = communityPlan(id, &queue, &blocked, &rows);
            if (blocked) {
                m_reviewRows = rows; m_previewOnly = true;
                m_updatePlan = "Installation is blocked. Review the requirements below.";
                m_log += "Preflight blocked " + addon.name + ":\n" + plan.join("\n") + "\n";
                emit changed(); emit reviewReady(); return;
            }
            require(!queue.isEmpty() && queue.last().id == id, "A newer version is already installed.");
            prepareStage();
            m_reviewRows = rows;
            m_communityQueue = queue; m_communityIndex = 0;
            m_busy = true; m_error.clear(); m_progress = 0;
            downloadCommunityPackage();
        } catch (const Failure &f) { fail(f.message); }
        return;
    }
}
void ApplicationUI::downloadCommunityPackage() {
    m_pendingCommunity = m_communityQueue.at(m_communityIndex);
    m_communityReceivedBytes = 0;
    const QString path = m_downloadDirectory + "/queued-" + m_pendingCommunity.id + ".zip";
    if (QFileInfo(path).isFile()) {
        require(fileHash(path) == m_pendingCommunity.artifactSha256.toLatin1(), "Local add-on checksum mismatch.");
        require(m_communityIndex + 1 == m_communityQueue.size(), "The local add-on must follow its dependencies.");
        reviewCommunityQueue();
        return;
    }
    m_communityFile.setFileName(path);
    require(m_communityFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot save the add-on ZIP.");
    m_status = "Downloading " + m_pendingCommunity.name + "..."; emit changed();
    m_communityDownload.start(QCoreApplication::applicationDirPath() + "/bcm-fetch",
        QStringList() << m_pendingCommunity.releaseUrl << QString::number(m_pendingCommunity.artifactSize));
}
void ApplicationUI::applyCommunityPackage() {
    if (!m_communityQueue.isEmpty()) {
        m_pendingCommunity = m_communityQueue.at(m_communityIndex);
        require(QFile::rename(m_downloadDirectory + "/queued-" + m_pendingCommunity.id + ".zip",
            m_downloadDirectory + "/community.zip"), "Cannot stage the next add-on.");
    }
    QStringList arguments;
    arguments << m_pendingCommunity.packageId << m_pendingCommunity.version << m_pendingCommunity.artifactSha256;
    if (needsPreparedBridge(m_pendingCommunity)) arguments << "neo-bridge";
    foreach (RegistryAddon addon, m_communityAddons) {
        if (m_pendingCommunity.packageDependencies.contains(addon.id)) arguments << addon.packageId;
    }
    m_communityAction = m_communityIncomplete.contains(m_pendingCommunity.packageId) ? "repaired" :
        !m_communityInstalled.contains(m_pendingCommunity.packageId) ? "installed" :
        updateAvailable(m_pendingCommunity) ? "updated" : "checked";
    m_status = QString(m_communityAction == "repaired" ? "Repairing " : m_communityAction == "updated" ? "Updating " :
        m_communityAction == "checked" ? "Checking " : "Installing ") + m_pendingCommunity.name + ". Keep BC Manager open."; emit changed();
    startRoot("--install-community", m_downloadDirectory, arguments);
}
void ApplicationUI::uninstallCommunity(const QString &id) {
    if (m_busy || m_root.state() != QProcess::NotRunning || !m_communityInstalled.contains(id)) return;
    foreach (RegistryAddon addon, m_communityAddons) if (addon.packageId == id) {
        try {
            QStringList dependents;
            foreach (RegistryAddon candidate, m_communityAddons) {
                if (!m_communityInstalled.contains(candidate.packageId) || candidate.id == addon.id) continue;
                foreach (RegistryAddon dependency, communityInstallOrder(m_communityAddons, candidate.id))
                    if (dependency.id == addon.id) dependents << candidate.name;
            }
            require(dependents.isEmpty(), "Installed packages still require " + addon.name + ": " + dependents.join(", "));
            m_pendingCommunity = addon; m_busy = true; m_error.clear(); m_progress = 0;
            m_status = "Checking the original files before removal."; emit changed();
            startRoot("--plan-remove-community", QString(), QStringList(id));
        } catch (const Failure &f) { fail(f.message); }
        return;
    }
}
void ApplicationUI::recoverCommunityRestore() {
    if (m_busy || !m_restoreRecovery) return;
    try {
        m_busy = true; m_error.clear(); m_status = "Recovering the interrupted restore."; emit changed();
        startRoot("--recover-community-restore", QString());
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::communityDownloadReceived() {
    QByteArray chunk = m_communityDownload.readAllStandardOutput();
    if (chunk.isEmpty() || !m_busy || m_communityQueue.isEmpty()) return;
    m_communityReceivedBytes += chunk.size();
    if (m_communityReceivedBytes > m_pendingCommunity.artifactSize || m_communityFile.write(chunk) != chunk.size()) {
        fail("The add-on download is oversized or could not be saved."); return;
    }
    m_progress = (m_communityIndex + float(m_communityReceivedBytes) / m_pendingCommunity.artifactSize) / m_communityQueue.size();
    emit changed();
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
        if (++m_communityIndex < m_communityQueue.size()) {
            downloadCommunityPackage();
            return;
        }
        reviewCommunityQueue();
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::reviewCommunityQueue() {
    m_communityIndex = 0;
    m_communityReview = true;
    int step = 0;
    foreach (RegistryAddon addon, m_communityQueue) {
        for (int i = 0; i < m_reviewRows.size(); ++i) {
            QVariantMap row = m_reviewRows.at(i).toMap();
            if (row.value("packageId").toString() != addon.packageId) continue;
            row["title"] = QString::number(++step) + ". " + addon.name;
            row["detail"] = addon.risk + "\nFirmware: " + addon.firmware.join(", ") + "\nDevices: " + addon.devices.join(", ");
            m_reviewRows.replace(i, row);
            break;
        }
    }
    require(step == m_communityQueue.size(), "The displayed plan does not match the install queue.");
    m_updatePlan = "Required packages are installed first. A failed package stops the remaining installs.";
    m_status = "Review the installation plan."; emit changed(); emit reviewReady();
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
            QList<RegistryAddon> queue;
            bool blocked;
            QVariantList rows;
            const QStringList plan = communityPlan(addon.id, &queue, &blocked, &rows);
            if (blocked) {
                cleanupDownloads();
                m_reviewRows = rows; m_previewOnly = true;
                m_updatePlan = "Installation is blocked. Review the requirements below.";
                m_log += "Preflight blocked " + addon.name + ":\n" + plan.join("\n") + "\n";
                emit changed(); emit reviewReady(); return;
            }
            require(!queue.isEmpty() && queue.last().id == addon.id, "The selected patch is already installed.");
            require(QFile::rename(staged, m_downloadDirectory + "/queued-" + addon.id + ".zip"), "Cannot stage the local add-on.");
            m_communityQueue = queue; m_communityIndex = 0;
            m_reviewRows = rows;
            m_busy = true; m_error.clear(); m_progress = 0;
            downloadCommunityPackage();
            return;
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
        m_busy = true; m_error.clear(); m_log.clear();
        m_status = "Checking the private Neo-bridge BAR..."; emit changed();
        startRoot("--plan-bridge", m_downloadDirectory);
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::prepareStage() {
    cleanupDownloads();
    m_downloadDirectory = QDir::homePath() + "/bcm-download-" + QUuid::createUuid().toString().remove('{').remove('}');
    require(QDir().mkdir(m_downloadDirectory), "Cannot create package staging folder.");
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
    if (m_rootMode == "--install-bar" || m_rootMode == "--install-community" || m_rootMode == "--uninstall-community" || m_rootMode == "--recover-community-restore" || m_rootMode == "--bootstrap") m_log += output;
    if (m_log.size() > 65536) m_log = m_log.right(65536); emit changed();
}
void ApplicationUI::rootError(QProcess::ProcessError) {
    if (m_root.state() == QProcess::NotRunning && m_busy) fail("AutoRoot could not complete the package request. Retry, or inspect the installation log.");
}
void ApplicationUI::finishReview(bool approved) {
    m_reviewRows.clear();
    if (m_previewOnly) {
        m_previewOnly = false;
        m_updatePlan.clear();
        emit changed();
        return;
    }
    if (m_communityReview) {
        const bool removing = m_communityRemoving;
        const QString restoreApproval = m_restoreApproval;
        m_restoreApproval.clear();
        m_communityReview = false; m_communityRemoving = false; m_updatePlan.clear();
        if (!approved) {
            cleanupDownloads(); m_pendingCommunity = RegistryAddon(); m_busy = false;
            m_status = "Add-on change cancelled."; emit changed(); return;
        }
        try {
            m_status = (removing ? "Removing " : "Installing ") + m_pendingCommunity.name + ". Keep BC Manager open."; emit changed();
            if (removing) startRoot("--uninstall-community", QString(), QStringList() << m_pendingCommunity.packageId << restoreApproval);
            else applyCommunityPackage();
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
        emit changed();
        startRoot("--install-bridge", m_downloadDirectory, QStringList(approval));
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::rootFinished(int code, QProcess::ExitStatus state) {
    rootOutput();
    int errorAt = m_rootText.lastIndexOf("BCM_ERROR ");
    if (state != QProcess::NormalExit || code != 0 || errorAt >= 0 ||
        (m_rootMode == "--bootstrap" && (m_rootText.contains("Error:") || m_rootText.contains("Warning:")))) {
        if (m_rootMode == "--plan-remove-community" && errorAt >= 0) {
            m_busy = false; m_previewOnly = true; m_reviewRows.clear();
            m_updatePlan = m_rootText.mid(errorAt + 10).trimmed();
            m_log += "Restore blocked: " + m_updatePlan + "\n";
            m_status = "Restore blocked."; emit changed(); emit reviewReady(); return;
        }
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
            m_restoreRecovery = m_rootText.split('\n').contains("BCM_COMMUNITY_RESTORE_PENDING");
            QMap<QString, QString> installed;
            QSet<QString> checked, incomplete, repairable;
            foreach (QString line, m_rootText.split('\n')) if (line.startsWith("BCM_COMMUNITY_STATUS ")) {
                QStringList parts = line.split(' ');
                require(parts.size() == 3 && safeName(parts[1]) && (parts[2] == "-" || parts[2] == "!" || parts[2] == "!r" || safeName(parts[2])), "Invalid add-on status.");
                require(m_communityStatusIds.contains(parts[1]) && !checked.contains(parts[1]), "Unexpected add-on status.");
                checked.insert(parts[1]);
                if (parts[2].startsWith('!')) incomplete.insert(parts[1]);
                if (parts[2] == "!r") repairable.insert(parts[1]);
                if (parts[2].startsWith('!')) continue;
                if (parts[2] != "-") installed.insert(parts[1], parts[2]);
            }
            require(checked == m_communityStatusIds, "The handset did not report every requested add-on status.");
            m_communityInstalled = installed;
            m_communityIncomplete = incomplete; m_communityRepairable = repairable;
            m_communityChecked = checked;
            if (m_selectedCommunity.contains("id")) selectCommunity(m_selectedCommunity.value("id").toString());
            updateModel(); return;
        }
        if (m_rootMode == "--plan-remove-community") {
            QString version, approval;
            QVariantList rows;
            foreach (QString line, m_rootText.split('\n')) {
                if (line.startsWith("BCM_RESTORE_VERSION ")) version = line.mid(20);
                else if (line.startsWith("BCM_RESTORE_PLAN ")) approval = line.mid(17);
                else if (line.startsWith("BCM_RESTORE_PATH ")) {
                    const QString path = line.mid(17);
                    require(QRegExp("/(base|apps|usr)(/[A-Za-z0-9_.+-]+)+").exactMatch(path) && QDir::cleanPath(path) == path,
                        "Invalid restore path in handset response.");
                    QVariantMap row;
                    row["title"] = "Restore original file";
                    row["detail"] = path;
                    row["status"] = "Recorded";
                    rows.append(row);
                }
            }
            if (rows.isEmpty()) {
                QVariantMap row;
                row["title"] = "No system files to restore"; row["detail"] = "This patch does not replace any.";
                row["status"] = "";
                rows.append(row);
            }
            const QString restart = m_rootText.contains("BCM_RESTORE_RESTART") ? " Restart the phone afterwards." : "";
            require(safeName(version) && QRegExp("[a-f0-9]{64}").exactMatch(approval), "Incomplete restore plan.");
            m_restoreApproval = approval; m_reviewRows = rows; m_communityReview = true; m_communityRemoving = true;
            m_updatePlan = "Remove " + m_pendingCommunity.name + " " + version +
                " and verify the original files below. The package is kept as a rollback backup." + restart;
            m_status = "Review restore plan."; emit changed(); emit reviewReady(); return;
        }
        if (m_rootMode == "--recover-community-restore") {
            require(m_rootText.split('\n').contains("BCM_COMMUNITY_RESTORE_RECOVERED"), "The handset did not confirm restore recovery.");
            m_restoreRecovery = false; m_busy = false; m_status = "Restore recovered."; emit changed();
            refreshCommunity(); return;
        }
        if (m_rootMode == "--install-community") {
            require(m_rootText.split('\n').contains("BCM_COMMUNITY_OK " + m_pendingCommunity.packageId + " " + m_pendingCommunity.version),
                "The handset did not confirm the add-on installation.");
            m_communityInstalled.insert(m_pendingCommunity.packageId, m_pendingCommunity.version);
            m_communityIncomplete.remove(m_pendingCommunity.packageId); m_communityRepairable.remove(m_pendingCommunity.packageId);
            const QString finished = m_rootText.contains("BCM_COMMUNITY_CURRENT ") ?
                m_pendingCommunity.name + " is intact. Nothing was changed." :
                m_pendingCommunity.name + " " + (m_communityAction == "checked" ? QString("repaired") : m_communityAction) + ".";
            if (m_selectedCommunity.contains("id")) selectCommunity(m_selectedCommunity.value("id").toString());
            if (!m_communityQueue.isEmpty() && ++m_communityIndex < m_communityQueue.size()) {
                require(QFile::remove(m_downloadDirectory + "/community.zip"), "Cannot clear the completed add-on from staging.");
                m_progress = float(m_communityIndex) / m_communityQueue.size();
                updateModel();
                applyCommunityPackage();
                return;
            }
            cleanupDownloads(); m_pendingCommunity = RegistryAddon(); m_busy = false; m_progress = 1; updateModel();
            m_status = finished; emit changed(); return;
        }
        if (m_rootMode == "--uninstall-community") {
            require(m_rootText.split('\n').contains("BCM_COMMUNITY_REMOVED " + m_pendingCommunity.packageId),
                "The handset did not confirm add-on removal.");
            m_communityInstalled.remove(m_pendingCommunity.packageId);
            if (m_selectedCommunity.contains("id")) selectCommunity(m_selectedCommunity.value("id").toString());
            m_pendingCommunity = RegistryAddon(); m_busy = false; updateModel();
            m_status = "Uninstalled. Original files verified."; emit changed(); return;
        }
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
            m_busy = false; cleanupDownloads();
            m_status = restart ? "Neo-bridge updated. Restart the handset, then tap Refresh." : "Neo-bridge installed. Tap Refresh.";
            m_updatePlan.clear(); emit changed(); return;
        }
        if (m_rootMode == "--install-bar") {
            require(m_rootText.split('\n').contains("BCM_APPLICATION_OK"), "The handset did not confirm application installation.");
            cleanupDownloads();
            m_status = "Application installed."; m_busy = false; m_progress = 1;
            emit applicationInstalled();
            emit changed();
            return;
        }
        throw Failure("Unexpected package request.");
    } catch (const Failure &f) { fail(f.message); }
}
void ApplicationUI::cleanupDownloads() {
    m_communityQueue.clear(); m_communityIndex = 0;
    if (m_downloadDirectory.isEmpty()) return;
    QDir directory(m_downloadDirectory); bool clean = true;
    foreach (QString file, directory.entryList(QDir::Files | QDir::NoDotAndDotDot)) if (!directory.remove(file)) clean = false;
    if (!QDir().rmdir(m_downloadDirectory)) clean = false;
    if (!clean) m_log += "Download cleanup incomplete: " + m_downloadDirectory + "\n"; m_downloadDirectory.clear();
}
