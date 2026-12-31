#ifndef BCM_APPLICATIONUI_HPP
#define BCM_APPLICATIONUI_HPP
#include "catalog.hpp"
#include <bb/cascades/ArrayDataModel>
#include "startupgate.hpp"
namespace bb { namespace cascades { class AbstractPane; } }

class ApplicationUI : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString version READ version NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(bb::cascades::DataModel* packageModel READ packageModel CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString log READ log NOTIFY changed)
    Q_PROPERTY(QString updatePlan READ updatePlan NOTIFY changed)
    Q_PROPERTY(bool applicationReview READ applicationReview NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canInstall READ canInstall NOTIFY changed)
    Q_PROPERTY(bool canRecover READ canRecover NOTIFY changed)
    Q_PROPERTY(float progress READ progress NOTIFY changed)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY changed)
    Q_PROPERTY(QVariantMap selectedPackage READ selectedPackage NOTIFY changed)
    Q_PROPERTY(int packageCount READ packageCount NOTIFY changed)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString themePreference READ themePreference NOTIFY themePreferenceChanged)
    Q_PROPERTY(QString coverTitle READ coverTitle NOTIFY changed)
    Q_PROPERTY(QString coverDetail READ coverDetail NOTIFY changed)
    Q_PROPERTY(bb::cascades::DataModel* communityModel READ communityModel CONSTANT)
    Q_PROPERTY(QString communityStatus READ communityStatus NOTIFY changed)
    Q_PROPERTY(bool communityBusy READ communityBusy NOTIFY changed)
    Q_PROPERTY(QVariantMap selectedCommunity READ selectedCommunity NOTIFY changed)
    Q_PROPERTY(bool communityReview READ communityReview NOTIFY changed)
    Q_PROPERTY(bool communityRemoving READ communityRemoving NOTIFY changed)
public:
    explicit ApplicationUI(QObject *parent = 0);
    QString status() const { return m_status; }
    QString version() const { return m_catalog.version; }
    QString notes() const { return m_catalog.notes; }
    bb::cascades::DataModel *packageModel() { return &m_model; }
    QString error() const { return m_error; }
    QString log() const { return m_log; }
    QString updatePlan() const { return m_updatePlan; }
    bool applicationReview() const { return m_applicationReview; }
    bool busy() const { return m_busy; }
    bool canInstall() const;
    bool canRecover() const { return m_recoveryAvailable && !m_busy; }
    bool canCancel() const { return m_busy && m_fetching; }
    QVariantMap selectedPackage() const;
    int packageCount() const { return m_communityAddons.size(); }
    QString appVersion() const { return m_appVersion; }
    QString themePreference() const { return m_themePreference; }
    QString coverTitle() const;
    QString coverDetail() const;
    bb::cascades::DataModel *communityModel() { return &m_communityModel; }
    QString communityStatus() const { return m_communityStatus; }
    bool communityBusy() const { return m_communityBusy; }
    QVariantMap selectedCommunity() const { return m_selectedCommunity; }
    bool communityReview() const { return m_communityReview; }
    bool communityRemoving() const { return m_communityRemoving; }
    float progress() const { return m_progress; }
    Q_INVOKABLE void check();
    Q_INVOKABLE void install();
    Q_INVOKABLE void installPackage(const QString &name);
    Q_INVOKABLE void reviewApplicationBAR(const QString &path);
    Q_INVOKABLE void reviewPatchZIP(const QString &path);
    Q_INVOKABLE void reviewPrivateBridge(const QString &bar, const QString &unlockFile);
    Q_INVOKABLE void finishReview(bool approved);
    Q_INVOKABLE void recoverUpdate();
    Q_INVOKABLE void selectPackage(const QString &name);
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void setThemePreference(const QString &preference);
    Q_INVOKABLE void refreshCommunity();
    Q_INVOKABLE void selectCommunity(const QString &id);
    Q_INVOKABLE void installCommunity(const QString &id);
    Q_INVOKABLE void uninstallCommunity(const QString &id);
signals:
    void changed();
    void reviewReady();
    void applicationInstalled();
    void themePreferenceChanged();
private slots:
    void showMainScene();
    void received();
    void finished(int code, QProcess::ExitStatus state);
    void fetchError(QProcess::ProcessError error);
    void requestTimedOut();
    void rootOutput();
    void rootFinished(int code, QProcess::ExitStatus state);
    void rootError(QProcess::ProcessError error);
    void communityReceived();
    void communityFinished(int code, QProcess::ExitStatus state);
    void communityTimedOut();
    void communityDownloadReceived();
    void communityDownloadFinished(int code, QProcess::ExitStatus state);
private:
    void fetch(const QString &url, qint64 maximum);
    void nextPackage();
    void fail(const QString &message);
    void cleanupDownloads();
    void startInstall(const QStringList &selection);
    void prepareStage();
    void startRoot(const QString &mode, const QString &directory, const QStringList &arguments = QStringList());
    void startRootCommand(const QString &helper, const QString &command);
    void readInventory();
    void readPlan();
    void updateModel();
    QProcessEnvironment telemetryEnvironment() const;
    void reportInventory();
    void applyTheme();
    QProcess m_fetch;
    QProcess m_telemetry;
    QTimer m_timeout;
    QProcess m_root;
    bb::cascades::ArrayDataModel m_model;
    bb::cascades::ArrayDataModel m_communityModel;
    QProcess m_communityFetch;
    QProcess m_communityDownload;
    QFile m_communityFile;
    qint64 m_communityReceivedBytes;
    bcm::RegistryAddon m_pendingCommunity;
    QTimer m_communityTimeout;
    QByteArray m_communityBody;
    QList<bcm::RegistryAddon> m_communityAddons;
    QMap<QString, QString> m_communityInstalled;
    QVariantMap m_selectedCommunity;
    QString m_communityStatus;
    bool m_communityBusy;
    bool m_communityReview;
    bool m_communityRemoving;
    QMap<QString, QVariantMap> m_inventory;
    bcm::Catalog m_catalog;
    QList<bcm::Package> m_downloadPackages;
    QStringList m_selection;
    QByteArray m_envelope, m_body;
    QFile m_download;
    QString m_status, m_error, m_log, m_downloadDirectory, m_catalogDirectory, m_rootMode, m_rootText, m_selected;
    QString m_afterBootstrapMode, m_afterBootstrapDirectory;
    QStringList m_afterBootstrapArguments;
    QString m_updatePlan, m_planApproval, m_applicationDigest;
    qint64 m_limit, m_received;
    int m_index;
    bool m_busy, m_ready, m_installing, m_fetching, m_applicationReview, m_recoveryAvailable;
    QString m_appVersion;
    QString m_themePreference;
    int m_defaultVisualStyle;
    qint64 m_inventoryAt;
    float m_progress;
    StartupGate m_startup;
    bb::cascades::AbstractPane *m_mainScene;
};
#endif
