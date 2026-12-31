#pragma once
//
// Routing rules page with rule editing, ordering and Geo resource status.

#include "ui/M3.h"

#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QScrollArea;
class QVBoxLayout;
struct RoutingRule;

class RoutingPage : public M3::Page
{
    Q_OBJECT

public:
    explicit RoutingPage(QWidget *parent = nullptr);

    void reload();
    void applyTheme();

    int routingMode() const;
    void setRoutingMode(int mode);

public slots:
    void setGeoUpdateProgress(int percent);
    void setGeoUpdateFinished(bool ok, const QString &message);

signals:
    void applyRequested(int mode, bool adBlockEnabled, int dnsStrategy);
    void geoUpdateRequested();
    void logMessage(const QString &text);

private:
    void buildUi();
    QWidget *buildModeCard();
    QWidget *buildGeoCard();
    QWidget *buildRulesCard();
    void rebuildRules();
    void refreshGeoStatus();
    void addRuleFromForm();
    void showRuleError(const QString &text);

    M3::SegmentedControl *m_mode = nullptr;
    M3::Switch *m_adBlock = nullptr;
    M3::Dropdown *m_dnsStrategy = nullptr;
    QLabel *m_modeDescription = nullptr;
    QLabel *m_applyHint = nullptr;

    QLabel *m_geoIpStatus = nullptr;
    QLabel *m_geoSiteStatus = nullptr;
    M3::PillButton *m_geoUpdateButton = nullptr;
    M3::Dropdown *m_geoMirror = nullptr;
    M3::LinearProgress *m_geoProgress = nullptr;
    QLabel *m_geoMessage = nullptr;

    QWidget *m_ruleList = nullptr;
    QVBoxLayout *m_ruleLayout = nullptr;
    M3::Dropdown *m_kind = nullptr;
    QLineEdit *m_value = nullptr;
    M3::Dropdown *m_target = nullptr;
    M3::PillButton *m_addButton = nullptr;
    QString m_editingRuleId;
    QLabel *m_ruleError = nullptr;
    QLabel *m_ruleCount = nullptr;
    int m_filterTarget = -1;

    QVector<M3::Chip *> m_filterChips;
    QVector<M3::PillButton *> m_iconButtons;
};
