#pragma once
//
// Dialog for creating and editing a single node profile.

#include "Profile.h"
#include "ui/M3.h"

#include <functional>

class QLabel;
class QLineEdit;
class QVBoxLayout;
class QWidget;

class NodeEditorDialog : public M3::Dialog
{
    Q_OBJECT

public:
    explicit NodeEditorDialog(QWidget *parent = nullptr);

    void setProfile(const Profile &profile);
    Profile resultProfile() const { return m_result; }

    void setSaveHandler(std::function<QString(const Profile &)> handler);

private:
    void buildForm();
    void refreshVisibility();
    void loadProfile(const Profile &profile);
    Profile collect() const;
    bool save();

    QWidget *addRow(const QString &label, QWidget *field, const QString &objectName = QString());
    QLabel *addSection(const QString &title);

    Profile m_base;
    Profile m_result;
    std::function<QString(const Profile &)> m_saveHandler;

    QLineEdit *m_name = nullptr;
    M3::Dropdown *m_protocol = nullptr;
    QLineEdit *m_server = nullptr;
    M3::NumberField *m_port = nullptr;

    QLineEdit *m_user = nullptr;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_method = nullptr;      // shadowsocks method
    QLineEdit *m_encryption = nullptr;  // vmess scy
    M3::NumberField *m_alterId = nullptr;
    QLineEdit *m_flow = nullptr;

    M3::Dropdown *m_transport = nullptr;
    M3::Dropdown *m_security = nullptr;

    QLineEdit *m_path = nullptr;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_grpcService = nullptr;
    M3::Switch *m_grpcMulti = nullptr;
    M3::Dropdown *m_xhttpMode = nullptr;
    QLineEdit *m_xhttpExtra = nullptr;

    QLineEdit *m_sni = nullptr;
    QLineEdit *m_alpn = nullptr;
    QLineEdit *m_fingerprint = nullptr;
    QLineEdit *m_pbk = nullptr;
    QLineEdit *m_sid = nullptr;
    QLineEdit *m_spx = nullptr;
    QLineEdit *m_ech = nullptr;

    QLabel *m_error = nullptr;
    QLabel *m_sectionTransport = nullptr;
    QLabel *m_sectionSecurity = nullptr;
    QWidget *m_contentHost = nullptr;
    QVBoxLayout *m_contentLayout = nullptr;

    QWidget *m_rowUser = nullptr;
    QWidget *m_rowPassword = nullptr;
    QWidget *m_rowMethod = nullptr;
    QWidget *m_rowEncryption = nullptr;
    QWidget *m_rowAlterId = nullptr;
    QWidget *m_rowFlow = nullptr;
    QWidget *m_rowTransport = nullptr;
    QWidget *m_rowSecurity = nullptr;
    QWidget *m_rowPath = nullptr;
    QWidget *m_rowHost = nullptr;
    QWidget *m_rowGrpcService = nullptr;
    QWidget *m_rowGrpcMulti = nullptr;
    QWidget *m_rowXhttpMode = nullptr;
    QWidget *m_rowXhttpExtra = nullptr;
    QWidget *m_rowSni = nullptr;
    QWidget *m_rowAlpn = nullptr;
    QWidget *m_rowFingerprint = nullptr;
    QWidget *m_rowPbk = nullptr;
    QWidget *m_rowSid = nullptr;
    QWidget *m_rowSpx = nullptr;
    QWidget *m_rowEch = nullptr;
};
