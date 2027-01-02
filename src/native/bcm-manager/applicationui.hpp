#ifndef BCM_APPLICATIONUI_HPP
#define BCM_APPLICATIONUI_HPP
#include "catalog.hpp"
#include <bb/cascades/ArrayDataModel>
#include "startupgate.hpp"
namespace bb { namespace cascades { class AbstractPane; } }

class ApplicationUI : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bb::cascades::DataModel* packageModel READ packageModel CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString log READ log NOTIFY changed)
    Q_PROPERTY(QString updatePlan READ updatePlan NOTIFY changed)
    Q_PROPERTY(QVariantList reviewRows READ reviewRows NOTIFY changed)
    Q_PROPERTY(bool previewOnly READ previewOnly NOTIFY changed)
    Q_PROPERTY(bool restoreRecovery READ restoreRecovery NOTIFY changed)
    Q_PROPERTY(bool applicationReview READ applicationReview NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(float progress READ progress NOTIFY changed)
    Q_PROPERTY(int packageCount READ packageCount NOTIFY changed)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString themePreference READ themePreference NOTIFY themePreferenceChanged)
    Q_PROPERTY(QString coverTitle READ coverTitle NOTIFY changed)
    Q_PROPERTY(QString coverDetail READ coverDetail NOTIFY changed)
    Q_PROPERTY(QString communityStatus READ communityStatus NOTIFY changed)
    Q_PROPERTY(bool communityBusy READ communityBusy NOTIFY changed)
    Q_PROPERTY(QVariantMap selectedCommunity READ selectedCommunity NOTIFY changed)
    Q_PROPERTY(bool communityReview READ communityReview NOTIFY changed)
    Q_PROPERTY(bool communityRemoving READ communityRemoving NOTIFY changed)
public:
    explicit ApplicationUI(QObject *parent = 0);
    QString status() const { return m_status; }
    bb::cascades::DataModel *packageModel() { return &m_model; }
    QString error() const { return m_error; }
    QString log() const { return m_log; }
    QString updatePlan() const { return m_updatePlan; }
    QVariantList reviewRows() const { return m_reviewRows; }
    bool previewOnly() const { return m_previewOnly; }
    bool restoreRecovery() const { return m_restoreRecovery; }
    bool applicationReview() const { return m_applicationReview; }
    bool busy() const { return m_busy; }
    int packageCount() const { return m_communityAddons.size(); }
    QString appVersion() const { return m_appVersion; }
    QString themePreference() const { return m_themePreference; }
    QString coverTitle() const;
    QString coverDetail() const;
    QString communityStatus() const { return m_communityStatus; }
    bool communityBusy() const { return m_communityBusy; }
    QVariantMap selectedCommunity() const { return m_selectedCommunity; }
    bool communityReview() const { return m_communityReview; }
    bool communityRemoving() const { return m_communityRemoving; }
    float progress() const { return m_progress; }
    Q_INVOKABLE void reviewApplicationBAR(const QString &path);
    Q_INVOKABLE void reviewPatchZIP(const QString &path);
    Q_INVOKABLE void reviewPrivateBridge(const QString &bar, const QString &unlockFile);
    Q_INVOKABLE void finishReview(bool approved);
    Q_INVOKABLE void setThemePreference(const QString &preference);
    Q_INVOKABLE void refreshCommunity();
    Q_INVOKABLE void selectCommunity(const QString &id);
    Q_INVOKABLE void installCommunity(const QString &id);
    Q_INVOKABLE void uninstallCommunity(const QString &id);
    Q_INVOKABLE void recoverCommunityRestore();
signals:
    void changed();
    void reviewReady();
    void applicationInstalled();
    void themePreferenceChanged();
private slots:
    void showMainScene();
    void rootOutput();
    void rootFinished(int code, QProcess::ExitStatus state);
    void rootError(QProcess::ProcessError error);
    void communityReceived();
    void communityFinished(int code, QProcess::ExitStatus state);
    void communityTimedOut();
    void communityDownloadReceived();
    void communityDownloadFinished(int code, QProcess::ExitStatus state);
private:
    void fail(const QString &message);
    void cleanupDownloads();
    void prepareStage();
    QStringList communityPlan(const QString &id, QList<bcm::RegistryAddon> *queue, bool *blocked,
                              QVariantList *rows = 0) const;
    bool updateAvailable(const bcm::RegistryAddon &addon) const;
    void downloadCommunityPackage();
    void reviewCommunityQueue();
    void applyCommunityPackage();
    void startRoot(const QString &mode, const QString &directory, const QStringList &arguments = QStringList());
    void startRootCommand(const QString &helper, const QString &command);
    void updateModel();
    void applyTheme();
    QProcess m_root;
    bb::cascades::ArrayDataModel m_model;
    QProcess m_communityFetch;
    QProcess m_communityDownload;
    QFile m_communityFile;
    qint64 m_communityReceivedBytes;
    bcm::RegistryAddon m_pendingCommunity;
    QTimer m_communityTimeout;
    QByteArray m_communityBody;
    QList<bcm::RegistryAddon> m_communityAddons;
    QList<bcm::RegistryAddon> m_communityQueue;
    int m_communityIndex;
    QMap<QString, QString> m_communityInstalled;
    QSet<QString> m_communityIncomplete, m_communityRepairable;
    QString m_communityAction;
    QSet<QString> m_communityChecked, m_communityStatusIds;
    QVariantMap m_selectedCommunity;
    QString m_communityStatus;
    bool m_communityBusy;
    bool m_communityReview;
    bool m_communityRemoving;
    bool m_previewOnly;
    bool m_restoreRecovery;
    QString m_status, m_error, m_log, m_downloadDirectory, m_rootMode, m_rootText;
    QString m_afterBootstrapMode, m_afterBootstrapDirectory;
    QStringList m_afterBootstrapArguments;
    QString m_updatePlan, m_planApproval, m_applicationDigest;
    QString m_restoreApproval;
    QVariantList m_reviewRows;
    bool m_busy, m_applicationReview;
    QString m_appVersion;
    QString m_themePreference;
    int m_defaultVisualStyle;
    float m_progress;
    StartupGate m_startup;
    bb::cascades::AbstractPane *m_mainScene;
};
#endif
