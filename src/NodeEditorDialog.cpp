#include "NodeEditorDialog.h"

#include "ConfigBuilder.h"
#include "ProfileStore.h"
#include "Settings.h"
#include "Theme.h"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QVector>

#include <utility>

namespace {

constexpr int kLabelWidth = 130;

int protocolIndex(Protocol protocol)
{
    switch (protocol) {
    case Protocol::Vmess: return 0;
    case Protocol::Vless: return 1;
    case Protocol::Trojan: return 2;
    case Protocol::Shadowsocks: return 3;
    case Protocol::Hysteria2: return 4;
    case Protocol::Socks: return 5;
    case Protocol::Http: return 6;
    default: break;
    }
    return 0;
}

Protocol protocolFromIndex(int index)
{
    switch (index) {
    case 1: return Protocol::Vless;
    case 2: return Protocol::Trojan;
    case 3: return Protocol::Shadowsocks;
    case 4: return Protocol::Hysteria2;
    case 5: return Protocol::Socks;
    case 6: return Protocol::Http;
    default: return Protocol::Vmess;
    }
}

int transportIndex(Transport transport)
{
    switch (transport) {
    case Transport::Tcp: return 0;
    case Transport::Ws: return 1;
    case Transport::Grpc: return 2;
    case Transport::Xhttp: return 3;
    case Transport::HttpUpgrade: return 4;
    case Transport::Hysteria: return 5;
    }
    return 0;
}

Transport transportFromIndex(int index)
{
    switch (index) {
    case 1: return Transport::Ws;
    case 2: return Transport::Grpc;
    case 3: return Transport::Xhttp;
    case 4: return Transport::HttpUpgrade;
    case 5: return Transport::Hysteria;
    default: return Transport::Tcp;
    }
}

int securityIndex(Security security)
{
    switch (security) {
    case Security::None: return 0;
    case Security::Tls: return 1;
    case Security::Reality: return 2;
    }
    return 0;
}

Security securityFromIndex(int index)
{
    switch (index) {
    case 1: return Security::Tls;
    case 2: return Security::Reality;
    default: return Security::None;
    }
}

QStringList splitAlpn(const QString &text)
{
    QStringList out;
    for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString value = part.trimmed();
        if (!value.isEmpty())
            out << value;
    }
    return out;
}

} // namespace

namespace NodeEditorMapping {

// Path/host mapping for the node editor. XHTTP fields take precedence when
// the profile uses the XHTTP transport, then fall back to shared ws fields.
void loadTransportPathHost(const Profile &profile, QString *path, QString *host)
{
    if (path == nullptr || host == nullptr) {
        return;
    }
    switch (profile.transport) {
    case Transport::Xhttp:
        *path = profile.xhttpPath.isEmpty() ? profile.wsPath : profile.xhttpPath;
        *host = profile.xhttpHost.isEmpty() ? profile.wsHost : profile.xhttpHost;
        break;
    case Transport::HttpUpgrade:
        *path = profile.httpupgradePath.isEmpty() ? profile.wsPath
                                                  : profile.httpupgradePath;
        *host = profile.httpupgradeHost.isEmpty() ? profile.wsHost
                                                  : profile.httpupgradeHost;
        break;
    default:
        *path = profile.wsPath;
        *host = profile.wsHost;
        break;
    }
}

// When saving an XHTTP node, xhttpPath/xhttpHost are authoritative. Keep the
// shared ws fields synchronized so stale values cannot resurface through
// Profile::effectivePath()/effectiveHost() when a field is cleared.
void saveTransportPathHost(Profile *profile, const QString &path, const QString &host)
{
    if (profile == nullptr) {
        return;
    }
    switch (profile->transport) {
    case Transport::Xhttp:
        profile->xhttpPath = path;
        profile->xhttpHost = host;
        profile->wsPath = path;
        profile->wsHost = host;
        break;
    case Transport::HttpUpgrade:
        profile->httpupgradePath = path;
        profile->httpupgradeHost = host;
        profile->wsPath = path;
        profile->wsHost = host;
        break;
    default:
        profile->wsPath = path;
        profile->wsHost = host;
        break;
    }
}

} // namespace NodeEditorMapping

NodeEditorDialog::NodeEditorDialog(QWidget *parent)
    : M3::Dialog(parent)
{
    setTitle(QStringLiteral("编辑节点"));
    setMessage(QStringLiteral("修改会保存在本地；分享链接原文会失效，可用「分享二维码」重新导出。"));
    setMaximumWidth(720);
    setMinimumWidth(680);
    buildForm();

    {
        auto *previewRow = new QWidget(this);
        auto *previewLayout = new QHBoxLayout(previewRow);
        previewLayout->setContentsMargins(0, 0, 0, 0);
        previewLayout->setSpacing(8);
        auto *previewButton = new M3::PillButton(QStringLiteral("预览生成配置"), previewRow);
        previewButton->setObjectName(QStringLiteral("nodePreviewConfig"));
        previewButton->setButtonSize(M3::ButtonSize::Small);
        previewButton->setVariant(M3::ButtonVariant::Outlined);
        previewButton->setLeadingIcon(QStringLiteral(":/icons/terminal.svg"), 14);
        connect(previewButton, &QPushButton::clicked, this, [this] {
            BuildOptions options;
            const BuildResult built = ConfigBuilder::build(collect(), options);
            auto *dialog = new M3::Dialog(this);
            dialog->setTitle(QStringLiteral("生成的 Xray Outbound 配置"));
            dialog->setKind(M3::Dialog::Kind::Info);
            dialog->setMessage(built.ok
                                   ? QStringLiteral("以下 JSON 将写入内核配置（凭据已按原值显示，仅供本地核对）。")
                                   : QStringLiteral("配置无法生成：%1\n%2")
                                         .arg(built.errorCode, built.errorDetail));
            auto *view = new QPlainTextEdit(dialog);
            view->setObjectName(QStringLiteral("nodePreviewText"));
            view->setReadOnly(true);
            view->setMinimumHeight(280);
            QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            mono.setPixelSize(12);
            view->setFont(mono);
            view->setPlainText(
                built.ok ? QString::fromUtf8(QJsonDocument(built.config).toJson(
                               QJsonDocument::Indented))
                         : QString());
            dialog->addContent(view);
            dialog->addValidatedAction(QStringLiteral("复制"), false, false,
                                       [view] {
                                           QGuiApplication::clipboard()->setText(
                                               view->toPlainText());
                                           return false;
                                       });
            dialog->addAction(QStringLiteral("关闭"), true, false,
                              [dialog] { dialog->accept(); });
            dialog->open();
            connect(dialog, &QDialog::finished, dialog, &QObject::deleteLater);
        });
        previewLayout->addWidget(previewButton);
        previewLayout->addStretch(1);
        addContent(previewRow);
    }

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setVisible(false);
    m_error->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                               .arg(Theme::palette().danger.name()));
    addContent(m_error);

    addValidatedAction(QStringLiteral("保存"), true, false, [this] { return save(); });
    addCancelAction();
}

QWidget *NodeEditorDialog::addRow(const QString &label, QWidget *field,
                                  const QString &objectName)
{
    auto *row = new QWidget(m_contentHost);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 2, 0, 2);
    layout->setSpacing(10);
    auto *text = new QLabel(label, row);
    text->setObjectName(QStringLiteral("nodeEditorLabel"));
    text->setFixedWidth(kLabelWidth);
    text->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                            .arg(Theme::palette().onSurfaceVariant.name()));
    layout->addWidget(text);
    if (qobject_cast<M3::NumberField *>(field) || qobject_cast<M3::Switch *>(field))
        layout->addWidget(field, 0, Qt::AlignLeft | Qt::AlignVCenter);
    else
        layout->addWidget(field, 1);
    if (!objectName.isEmpty())
        row->setObjectName(objectName);
    m_contentLayout->addWidget(row);
    return row;
}

QLabel *NodeEditorDialog::addSection(const QString &title)
{
    auto *section = new QLabel(title, m_contentHost);
    section->setObjectName(QStringLiteral("nodeEditorSection"));
    m_contentLayout->addWidget(section);
    return section;
}

void NodeEditorDialog::buildForm()
{
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("nodeEditorScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumHeight(500);
    scroll->setMaximumHeight(540);
    scroll->setStyleSheet(
        QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));

    m_contentHost = new QWidget;
    m_contentHost->setMinimumWidth(560);
    m_contentLayout = new QVBoxLayout(m_contentHost);
    m_contentLayout->setContentsMargins(2, 2, 8, 2);
    m_contentLayout->setSpacing(8);

    addSection(QStringLiteral("基础连接"));

    m_name = new QLineEdit(m_contentHost);
    m_name->setObjectName(QStringLiteral("nodeNameField"));
    m_name->setPlaceholderText(QStringLiteral("节点名称（最多 64 字符）"));
    m_contentLayout->addWidget(addRow(QStringLiteral("名称"), m_name));

    m_protocol = new M3::Dropdown(m_contentHost);
    m_protocol->setObjectName(QStringLiteral("nodeProtocolDropdown"));
    m_protocol->addItem(QStringLiteral("VMess"));
    m_protocol->addItem(QStringLiteral("VLESS"));
    m_protocol->addItem(QStringLiteral("Trojan"));
    m_protocol->addItem(QStringLiteral("Shadowsocks"));
    m_protocol->addItem(QStringLiteral("Hysteria2"));
    m_protocol->addItem(QStringLiteral("SOCKS"));
    m_protocol->addItem(QStringLiteral("HTTP"));
    m_contentLayout->addWidget(addRow(QStringLiteral("协议"), m_protocol));

    {
        auto *row = new QWidget(m_contentHost);
        row->setObjectName(QStringLiteral("nodeServerPortRow"));
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 2, 0, 2);
        layout->setSpacing(10);

        auto *serverLabel = new QLabel(QStringLiteral("服务器"), row);
        serverLabel->setObjectName(QStringLiteral("nodeEditorLabel"));
        serverLabel->setFixedWidth(kLabelWidth);
        serverLabel->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                       .arg(Theme::palette().onSurfaceVariant.name()));
        layout->addWidget(serverLabel);

        m_server = new QLineEdit(row);
        m_server->setObjectName(QStringLiteral("nodeServerField"));
        m_server->setPlaceholderText(QStringLiteral("example.com 或 1.2.3.4"));
        layout->addWidget(m_server, 1);

        auto *portLabel = new QLabel(QStringLiteral("端口"), row);
        portLabel->setObjectName(QStringLiteral("nodeEditorLabel"));
        portLabel->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                     .arg(Theme::palette().onSurfaceVariant.name()));
        layout->addWidget(portLabel);

        m_port = new M3::NumberField(row);
        m_port->setObjectName(QStringLiteral("nodePortField"));
        m_port->setRange(1, 65535);
        layout->addWidget(m_port, 0, Qt::AlignVCenter);

        m_contentLayout->addWidget(row);
    }

    m_user = new QLineEdit(m_contentHost);
    m_user->setObjectName(QStringLiteral("nodeUserField"));
    m_rowUser = addRow(QStringLiteral("UUID / 用户名"), m_user);

    m_password = new QLineEdit(m_contentHost);
    m_password->setObjectName(QStringLiteral("nodePasswordField"));
    m_password->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_rowPassword = addRow(QStringLiteral("密码"), m_password);

    m_method = new QLineEdit(m_contentHost);
    m_method->setObjectName(QStringLiteral("nodeMethodField"));
    m_method->setPlaceholderText(QStringLiteral("aes-128-gcm / chacha20-poly1305 …"));
    m_rowMethod = addRow(QStringLiteral("加密方式"), m_method);

    m_encryption = new QLineEdit(m_contentHost);
    m_encryption->setObjectName(QStringLiteral("nodeEncryptionField"));
    m_encryption->setPlaceholderText(QStringLiteral("auto / aes-128-gcm …"));
    m_rowEncryption = addRow(QStringLiteral("VMess 加密"), m_encryption);

    m_alterId = new M3::NumberField(m_contentHost);
    m_alterId->setObjectName(QStringLiteral("nodeAlterIdField"));
    m_alterId->setRange(0, 65535);
    m_rowAlterId = addRow(QStringLiteral("AlterId"), m_alterId);

    m_flow = new QLineEdit(m_contentHost);
    m_flow->setObjectName(QStringLiteral("nodeFlowField"));
    m_flow->setPlaceholderText(QStringLiteral("xtls-rprx-vision（可留空）"));
    m_rowFlow = addRow(QStringLiteral("Flow"), m_flow);

    m_sectionTransport = addSection(QStringLiteral("传输层"));

    m_transport = new M3::Dropdown(m_contentHost);
    m_transport->setObjectName(QStringLiteral("nodeTransportDropdown"));
    m_transport->addItem(QStringLiteral("TCP"));
    m_transport->addItem(QStringLiteral("WebSocket"));
    m_transport->addItem(QStringLiteral("gRPC"));
    m_transport->addItem(QStringLiteral("XHTTP"));
    m_transport->addItem(QStringLiteral("HTTPUpgrade"));
    m_transport->addItem(QStringLiteral("Hysteria"));
    m_rowTransport = addRow(QStringLiteral("传输"), m_transport);

    m_sectionSecurity = addSection(QStringLiteral("TLS / REALITY 安全"));

    m_security = new M3::Dropdown(m_contentHost);
    m_security->setObjectName(QStringLiteral("nodeSecurityDropdown"));
    m_security->addItem(QStringLiteral("无"));
    m_security->addItem(QStringLiteral("TLS"));
    m_security->addItem(QStringLiteral("REALITY"));
    m_rowSecurity = addRow(QStringLiteral("安全"), m_security);

    m_path = new QLineEdit(m_contentHost);
    m_path->setObjectName(QStringLiteral("nodePathField"));
    m_path->setPlaceholderText(QStringLiteral("/"));
    m_rowPath = addRow(QStringLiteral("Path"), m_path);

    m_host = new QLineEdit(m_contentHost);
    m_host->setObjectName(QStringLiteral("nodeHostField"));
    m_host->setPlaceholderText(QStringLiteral("伪装 Host（可留空）"));
    m_rowHost = addRow(QStringLiteral("Host"), m_host);

    m_grpcService = new QLineEdit(m_contentHost);
    m_grpcService->setObjectName(QStringLiteral("nodeGrpcServiceField"));
    m_rowGrpcService = addRow(QStringLiteral("gRPC 服务名"), m_grpcService);

    m_grpcMulti = new M3::Switch(m_contentHost);
    m_grpcMulti->setObjectName(QStringLiteral("nodeGrpcMultiSwitch"));
    m_rowGrpcMulti = addRow(QStringLiteral("gRPC multiMode"), m_grpcMulti);

    m_xhttpMode = new M3::Dropdown(m_contentHost);
    m_xhttpMode->setObjectName(QStringLiteral("nodeXhttpModeDropdown"));
    m_xhttpMode->addItem(QStringLiteral("auto"));
    m_xhttpMode->addItem(QStringLiteral("packet-up"));
    m_xhttpMode->addItem(QStringLiteral("stream-up"));
    m_xhttpMode->addItem(QStringLiteral("stream-one"));
    m_rowXhttpMode = addRow(QStringLiteral("XHTTP 模式"), m_xhttpMode);

    m_xhttpExtra = new QLineEdit(m_contentHost);
    m_xhttpExtra->setObjectName(QStringLiteral("nodeXhttpExtraField"));
    m_xhttpExtra->setPlaceholderText(QStringLiteral("extra JSON（可留空）"));
    m_rowXhttpExtra = addRow(QStringLiteral("XHTTP extra"), m_xhttpExtra);

    m_sni = new QLineEdit(m_contentHost);
    m_sni->setObjectName(QStringLiteral("nodeSniField"));
    m_rowSni = addRow(QStringLiteral("SNI"), m_sni);

    m_alpn = new QLineEdit(m_contentHost);
    m_alpn->setObjectName(QStringLiteral("nodeAlpnField"));
    m_alpn->setPlaceholderText(QStringLiteral("h2,http/1.1（逗号分隔）"));
    m_rowAlpn = addRow(QStringLiteral("ALPN"), m_alpn);

    m_fingerprint = new QLineEdit(m_contentHost);
    m_fingerprint->setObjectName(QStringLiteral("nodeFingerprintField"));
    m_fingerprint->setPlaceholderText(QStringLiteral("chrome / firefox / safari / random"));
    m_rowFingerprint = addRow(QStringLiteral("指纹"), m_fingerprint);

    m_pbk = new QLineEdit(m_contentHost);
    m_pbk->setObjectName(QStringLiteral("nodePbkField"));
    m_pbk->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_rowPbk = addRow(QStringLiteral("REALITY 公钥"), m_pbk);

    m_sid = new QLineEdit(m_contentHost);
    m_sid->setObjectName(QStringLiteral("nodeSidField"));
    m_rowSid = addRow(QStringLiteral("REALITY shortId"), m_sid);

    m_spx = new QLineEdit(m_contentHost);
    m_spx->setObjectName(QStringLiteral("nodeSpxField"));
    m_spx->setPlaceholderText(QStringLiteral("/"));
    m_rowSpx = addRow(QStringLiteral("REALITY spiderX"), m_spx);

    m_ech = new QLineEdit(m_contentHost);
    m_ech->setObjectName(QStringLiteral("nodeEchField"));
    m_ech->setPlaceholderText(QStringLiteral("域名 + DoH URL（可留空）"));
    m_rowEch = addRow(QStringLiteral("ECH"), m_ech);

    m_contentLayout->addStretch(1);
    scroll->setWidget(m_contentHost);
    addContent(scroll);

    connect(m_protocol, &M3::Dropdown::currentIndexChanged, this, [this](int) {
        refreshVisibility();
    });
    connect(m_transport, &M3::Dropdown::currentIndexChanged, this, [this](int) {
        refreshVisibility();
    });
    connect(m_security, &M3::Dropdown::currentIndexChanged, this, [this](int) {
        refreshVisibility();
    });

    refreshVisibility();
}

void NodeEditorDialog::setSaveHandler(std::function<QString(const Profile &)> handler)
{
    m_saveHandler = std::move(handler);
}

void NodeEditorDialog::setProfile(const Profile &profile)
{
    m_base = profile;
    setTitle(profile.id.isEmpty() ? QStringLiteral("新增节点")
                                  : QStringLiteral("编辑节点「%1」").arg(profile.name));
    loadProfile(profile);
}

void NodeEditorDialog::loadProfile(const Profile &profile)
{
    m_name->setText(profile.name);
    m_protocol->setCurrentIndex(protocolIndex(profile.protocol));
    m_server->setText(profile.server);
    m_port->setValue(profile.port > 0 ? profile.port : 443);

    m_user->setText(profile.credentialId);
    m_password->setText(profile.credentialPw);
    m_method->setText(profile.ssMethod);
    m_encryption->setText(profile.encryption);
    m_alterId->setValue(qBound(0, profile.alterId, 65535));
    m_flow->setText(profile.flow);

    m_transport->setCurrentIndex(transportIndex(profile.transport));
    m_security->setCurrentIndex(securityIndex(profile.security));

    QString path;
    QString host;
    NodeEditorMapping::loadTransportPathHost(profile, &path, &host);
    m_path->setText(path);
    m_host->setText(host);
    m_grpcService->setText(profile.grpcServiceName);
    m_grpcMulti->setChecked(profile.grpcMultiMode);
    const int xhttpIndex = profile.xhttpMode == QStringLiteral("packet-up")
                               ? 1
                               : (profile.xhttpMode == QStringLiteral("stream-up")
                                      ? 2
                                      : (profile.xhttpMode == QStringLiteral("stream-one") ? 3 : 0));
    m_xhttpMode->setCurrentIndex(xhttpIndex);
    m_xhttpExtra->setText(profile.xhttpExtra.isEmpty()
                              ? QString()
                              : QString::fromUtf8(
                                    QJsonDocument(profile.xhttpExtra).toJson(QJsonDocument::Compact)));

    m_sni->setText(profile.sni);
    m_alpn->setText(profile.alpn.join(QStringLiteral(",")));
    m_fingerprint->setText(profile.fingerprint);
    m_pbk->setText(profile.publicKey);
    m_sid->setText(profile.shortId);
    m_spx->setText(profile.spiderX);
    m_ech->setText(profile.echConfigList);

    refreshVisibility();
}

void NodeEditorDialog::refreshVisibility()
{
    const Protocol protocol = protocolFromIndex(m_protocol->currentIndex());
    const Transport transport = transportFromIndex(m_transport->currentIndex());
    const Security security = securityFromIndex(m_security->currentIndex());

    const bool isVmess = protocol == Protocol::Vmess;
    const bool isVless = protocol == Protocol::Vless;
    const bool isTrojan = protocol == Protocol::Trojan;
    const bool isSs = protocol == Protocol::Shadowsocks;
    const bool isHy2 = protocol == Protocol::Hysteria2;
    const bool isSocks = protocol == Protocol::Socks;
    const bool isHttp = protocol == Protocol::Http;
    const bool noStream = isSocks || isHttp;

    if (isHy2 && transport != Transport::Hysteria)
        m_transport->setCurrentIndex(transportIndex(Transport::Hysteria));

    m_rowUser->setVisible(isVmess || isVless || isSocks || isHttp);
    m_rowPassword->setVisible(isTrojan || isSs || isHy2 || isSocks || isHttp);
    m_rowMethod->setVisible(isSs);
    m_rowEncryption->setVisible(isVmess);
    m_rowAlterId->setVisible(isVmess);
    m_rowFlow->setVisible(isVless);
    m_rowTransport->setVisible(!noStream && !isSs);
    m_rowSecurity->setVisible(!noStream && !isSs);

    const bool streamVisible = !noStream && !isSs && !isHy2;
    m_rowPath->setVisible(streamVisible
                          && (transport == Transport::Ws || transport == Transport::Xhttp
                              || transport == Transport::HttpUpgrade));
    m_rowHost->setVisible(streamVisible
                          && (transport == Transport::Ws || transport == Transport::Xhttp
                              || transport == Transport::HttpUpgrade));
    m_rowGrpcService->setVisible(streamVisible && transport == Transport::Grpc);
    m_rowGrpcMulti->setVisible(streamVisible && transport == Transport::Grpc);
    m_rowXhttpMode->setVisible(streamVisible && transport == Transport::Xhttp);
    m_rowXhttpExtra->setVisible(streamVisible && transport == Transport::Xhttp);

    const bool tlsVisible = !noStream && !isSs && (security == Security::Tls
                                                   || security == Security::Reality);
    const bool realityVisible = tlsVisible && security == Security::Reality;
    m_rowSni->setVisible(tlsVisible);
    m_rowAlpn->setVisible(tlsVisible);
    m_rowFingerprint->setVisible(tlsVisible);
    m_rowPbk->setVisible(realityVisible);
    m_rowSid->setVisible(realityVisible);
    m_rowSpx->setVisible(realityVisible);
    m_rowEch->setVisible(tlsVisible && security == Security::Tls);

    if (m_sectionTransport) {
        const QVector<QWidget *> transportRows = {
            m_rowTransport, m_rowPath, m_rowHost, m_rowGrpcService,
            m_rowGrpcMulti, m_rowXhttpMode, m_rowXhttpExtra,
        };
        bool any = false;
        for (QWidget *row : transportRows)
            any = any || (row && !row->isHidden());
        m_sectionTransport->setVisible(any);
    }
    if (m_sectionSecurity) {
        const QVector<QWidget *> securityRows = {
            m_rowSecurity, m_rowSni, m_rowAlpn, m_rowFingerprint,
            m_rowPbk, m_rowSid, m_rowSpx, m_rowEch,
        };
        bool any = false;
        for (QWidget *row : securityRows)
            any = any || (row && !row->isHidden());
        m_sectionSecurity->setVisible(any);
    }

    adjustSize();
}

Profile NodeEditorDialog::collect() const
{
    Profile profile = m_base;
    profile.name = m_name->text().trimmed();
    profile.protocol = protocolFromIndex(m_protocol->currentIndex());
    profile.server = m_server->text().trimmed();
    profile.port = m_port->value();

    profile.credentialId.clear();
    profile.credentialPw.clear();
    switch (profile.protocol) {
    case Protocol::Vmess:
    case Protocol::Vless:
        profile.credentialId = m_user->text().trimmed();
        break;
    case Protocol::Trojan:
    case Protocol::Hysteria2:
    case Protocol::Shadowsocks:
        profile.credentialPw = m_password->text();
        break;
    case Protocol::Socks:
    case Protocol::Http:
        profile.credentialId = m_user->text().trimmed();
        profile.credentialPw = m_password->text();
        break;
    default:
        break;
    }

    profile.ssMethod = m_method->text().trimmed();
    profile.encryption = m_encryption->text().trimmed();
    profile.alterId = m_alterId->value();
    profile.flow = m_flow->text().trimmed();

    profile.transport = transportFromIndex(m_transport->currentIndex());
    profile.security = securityFromIndex(m_security->currentIndex());

    const QString path = m_path->text().trimmed();
    const QString host = m_host->text().trimmed();
    NodeEditorMapping::saveTransportPathHost(&profile, path, host);
    profile.grpcServiceName = m_grpcService->text().trimmed();
    profile.grpcMultiMode = m_grpcMulti->isChecked();
    static const char *kXhttpModes[] = {"auto", "packet-up", "stream-up", "stream-one"};
    const int xhttpIndex = qBound(0, m_xhttpMode->currentIndex(), 3);
    profile.xhttpMode = QString::fromLatin1(kXhttpModes[xhttpIndex]);
    const QString extraText = m_xhttpExtra->text().trimmed();
    profile.xhttpExtra = QJsonObject();
    if (!extraText.isEmpty()) {
        const QJsonDocument extra = QJsonDocument::fromJson(extraText.toUtf8());
        if (extra.isObject())
            profile.xhttpExtra = extra.object();
    }

    profile.sni = m_sni->text().trimmed();
    profile.alpn = splitAlpn(m_alpn->text());
    profile.fingerprint = m_fingerprint->text().trimmed();
    profile.publicKey = m_pbk->text().trimmed();
    profile.shortId = m_sid->text().trimmed();
    profile.spiderX = m_spx->text().trimmed();
    profile.echConfigList = m_ech->text().trimmed();

    profile.rawUri.clear();
    profile.supported = isKernelSupported(profile.protocol);
    profile.unsupportedReason.clear();
    if (profile.id.isEmpty())
        profile.subscriptionId = ProfileStore::manualSubscriptionId();
    return profile;
}

bool NodeEditorDialog::save()
{
    const Profile profile = collect();
    QString error;
    if (profile.name.trimmed().isEmpty()) {
        error = QStringLiteral("节点名称不能为空。");
    } else if (profile.server.trimmed().isEmpty()) {
        error = QStringLiteral("服务器地址不能为空。");
    } else if (!Settings::isValidPort(profile.port)) {
        error = QStringLiteral("端口必须在 1..65535 之间。");
    } else if ((profile.protocol == Protocol::Vmess || profile.protocol == Protocol::Vless)
               && profile.credentialId.isEmpty()) {
        error = QStringLiteral("该协议需要 UUID。");
    } else if ((profile.protocol == Protocol::Trojan || profile.protocol == Protocol::Hysteria2)
               && profile.credentialPw.isEmpty()) {
        error = QStringLiteral("该协议需要密码。");
    } else if (profile.protocol == Protocol::Shadowsocks
               && (profile.ssMethod.isEmpty() || profile.credentialPw.isEmpty())) {
        error = QStringLiteral("Shadowsocks 需要加密方式与密码。");
    } else if (!m_xhttpExtra->text().trimmed().isEmpty()
               && profile.xhttpExtra.isEmpty()) {
        error = QStringLiteral("XHTTP extra 必须是合法的 JSON 对象。");
    } else if (m_saveHandler) {
        error = m_saveHandler(profile);
    }

    if (!error.isEmpty()) {
        m_error->setText(error);
        m_error->setVisible(true);
        adjustSize();
        return false;
    }
    m_result = profile;
    return true;
}
