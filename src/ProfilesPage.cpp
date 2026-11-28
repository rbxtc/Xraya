#include "ProfilesPage.h"

#include "Profile.h"
#include "ProfileStore.h"
#include "Subscription.h"
#include "UriParser.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDate>
#include <QDateTime>
#include <QFont>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

namespace {

// ---------------------------------------------------------------------------
// 树里存什么：只存 id，绝不存 Profile 指针
// ---------------------------------------------------------------------------
//
// 为什么必须这样（这是本文件最容易写错的一处）：
//   ProfileStore 里节点存在 QVector<Profile> 中。删一个节点、刷新一次订阅
//   都会让 vector 重新分配并把元素搬走 —— 之前存进去的指针会指向已释放内存。
//   症状是"删完节点后随便点一下列表就崩溃"，且不一定每次复现（取决于容量）。
//   所以 UserRole 只放 id，取数据一律回 store 查（find）。
constexpr int kRoleKind = Qt::UserRole;          // "group" | "profile"
constexpr int kRoleId = Qt::UserRole + 1;        // subscriptionId / profileId

constexpr const char *kKindGroup = "group";
constexpr const char *kKindProfile = "profile";

// 按钮内图标尺寸：与 MainWindow 里 kButtonIconPixels 同值（16px 是深色 UI 通行值）。
constexpr int kIconPixels = 16;

// 图标染色（与 MainWindow 的 makeThemedIcon 同一套做法，但这里只需要单 DPR 场景）。
//
// 为什么不能直接 QIcon(":/icons/plus.svg")：本项目 SVG 用 stroke="currentColor"，
// Qt 的 SVG 渲染不解析 currentColor，绝大多数情况按黑色画 —— 深色底上等于隐形。
// 这里先把 SVG 渲染成 pixmap，再用 CompositionMode_SourceIn 把非透明像素
// 无条件染成目标色。副作用是同一个 SVG 能出多种颜色（常态灰 / 危险红 / 主按钮白）。
QIcon themedIcon(const QString &resourcePath, const QColor &color)
{
    const QIcon source(resourcePath);
    if (source.isNull())
        return source;   // 资源没挂上：返回空图标，不崩（与 MainWindow 同策略）

    QPixmap glyph = source.pixmap(QSize(kIconPixels, kIconPixels), QIcon::Normal, QIcon::Off);
    if (glyph.isNull())
        return source;
    glyph.setDevicePixelRatio(1.0);

    QPixmap canvas(glyph.size());
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        painter.drawPixmap(0, 0, glyph);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(canvas.rect(), color);
    }
    return QIcon(canvas);
}

// 统一的时间显示：今天只显示时分（"14:20"），更早显示月日（"11-26"）。
// 为什么不一律显示完整日期：订阅列表里最常见的是"刚刷新过"，
// 一串 2026-11-28 14:20:31 会把右列撑得很宽，而用户真正想看的只是"新不新"。
QString shortTime(const QDateTime &utc)
{
    if (!utc.isValid())
        return QString();
    const QDateTime local = utc.toLocalTime();
    if (local.date() == QDate::currentDate())
        return local.time().toString(QStringLiteral("HH:mm"));
    return local.toString(QStringLiteral("MM-dd"));
}

// 内核不支持的节点的前景色。取值与 app.qss 的 `QListWidget::item:disabled`
// （#4C5060）一致：换成树之后，禁用项的默认色来自 QPalette::Disabled::Text
// （#959BA5），只比正常文字暗一点，"灰显"这件事根本看不出来。
const QColor kDisabledText(0x4C, 0x50, 0x60);
const QColor kProfileText(0xC9, 0xCC, 0xD6);
const QColor kGroupText(0xED, 0xEE, 0xF2);
const QColor kMetaText(0x8A, 0x8F, 0x9E);

} // namespace

ProfilesPage::ProfilesPage(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

ProfilesPage::~ProfilesPage() = default;

void ProfilesPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(8);

    // ---- 顶部：页标题 + 导入按钮 ----
    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(12);
    auto *title = new QLabel(QStringLiteral("节点"), this);
    title->setObjectName(QStringLiteral("pageTitle"));
    topRow->addWidget(title);
    topRow->addStretch(1);

    auto *importButton = new QPushButton(QStringLiteral("导入订阅"), this);
    importButton->setObjectName(QStringLiteral("primaryButton"));
    importButton->setToolTip(QStringLiteral("粘贴机场订阅链接，或直接粘贴分享链接文本"));
    // 主按钮是渐变底，图标必须纯白（浅色图标在深色渐变上看不见了才需要改）
    importButton->setIcon(themedIcon(QStringLiteral(":/icons/refresh.svg"),
                                     QColor(QStringLiteral("#FFFFFF"))));
    importButton->setIconSize(QSize(kIconPixels, kIconPixels));
    // 导入是**窗口级**流程（要弹 QInputDialog、发 HTTP、写日志、更新订阅元信息），
    // 不属于这一页的职责，所以只发信号；页面本身对"怎么导入"一无所知。
    connect(importButton, &QPushButton::clicked, this, &ProfilesPage::importRequested);
    topRow->addWidget(importButton);
    layout->addLayout(topRow);

    // ---- 搜索行：输入框 + 右侧 N/M 命中计数 ----
    //
    // 为什么过滤放在 UI 层、不放进 ProfileStore：
    //   过滤是**纯展示**问题（"我现在想看哪些行"），store 的职责是数据语义
    //   （级联删除 / 孤儿清理 / 去重）。一旦让 store 记住"当前过滤串"，
    //   任何一处忘记清空过滤，用户就会看到"节点少了"这种数据丢失级误判。
    auto *searchRow = new QHBoxLayout;
    searchRow->setSpacing(8);

    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("profileSearch"));
    m_search->setPlaceholderText(QStringLiteral("搜索节点 / 服务器 / 订阅名…"));
    // 清空按钮：节点名普遍很长（"🇭🇰 HK-01 IPLC 01"），手删很烦。
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &) {
        // 实时过滤，不防抖：几千条以内的字符串匹配是微秒级，
        // 防抖只会让用户觉得"输入了但列表没反应"。
        rebuild();
    });
    searchRow->addWidget(m_search, 1);

    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName(QStringLiteral("profileCount"));
    // 固定最小宽度 + 右对齐：计数从 "9/9" 变成 "120/480" 时不会把搜索框挤窄，
    // 避免用户打字打到一半控件横向跳动。
    m_countLabel->setMinimumWidth(56);
    m_countLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_countLabel->setToolTip(QStringLiteral("命中数 / 节点总数"));
    // 控件级样式补色：resources/app.qss 不在本任务的写权限内，而 QLabel 没有
    // 兜底的通用规则，不加这一句会落到调色板默认色 —— 深色底上偏亮，
    // 比节点名还抢眼，正好把"辅助信息"的层次做反。
    // 色值取 app.qss 已有的 text-tertiary #8A8F9E（不新造色）。
    m_countLabel->setStyleSheet(QStringLiteral(
        "QLabel#profileCount { color: #8A8F9E; font-size: 12px;"
        " font-family: \"JetBrains Mono\", \"Fira Code\", \"DejaVu Sans Mono\", monospace; }"));
    searchRow->addWidget(m_countLabel);
    layout->addLayout(searchRow);

    // ---- 订阅流量/到期行（没有元信息时整行隐藏）----
    m_subscriptionInfoLabel = new QLabel(this);
    m_subscriptionInfoLabel->setObjectName(QStringLiteral("subscriptionInfo"));
    m_subscriptionInfoLabel->setStyleSheet(
        QStringLiteral("QLabel#subscriptionInfo { color: #8A8F9E; font-size: 11px; }"));
    m_subscriptionInfoLabel->setVisible(false);
    layout->addWidget(m_subscriptionInfoLabel);

    // ---- 分组树（两级：订阅 → 节点）----
    //
    // 为什么是 QTreeWidget 而不是"QListWidget + 自己画缩进"：
    //   折叠/展开、键盘上下移动跳过父项、多选、右键定位，这些行为 QTreeWidget
    //   都已经正确实现且有平台一致性；自己画一遍缩进只能得到"长得像树"的列表，
    //   实际交互（比如点父项就选中父项、搜索时父项该不该留下）全都要自己补。
    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("profileTree"));
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);      // 左侧展开箭头：一级项可折叠
    m_tree->setAlternatingRowColors(false); // 分组树靠层级表达结构，隔行色只会加噪音
    m_tree->setUniformRowHeights(true);     // 2000 条时显著更快，且本项目行高本就一致
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);  // 支持批量删除
    m_tree->setExpandsOnDoubleClick(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    // 第 0 列吃掉剩余宽度（名字可以很长），第 1 列按内容自适应（"Trojan · 443/tcp"）。
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(false);
    layout->addWidget(m_tree, 1);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &ProfilesPage::onSelectionChanged);
    connect(m_tree, &QWidget::customContextMenuRequested,
            this, &ProfilesPage::showItemContextMenu);

    // ---- 底部：新增 / 删除 ----
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setSpacing(8);

    auto *addButton = new QPushButton(QStringLiteral("新增"), this);
    addButton->setObjectName(QStringLiteral("addButton"));
    addButton->setToolTip(QStringLiteral("粘贴一条（或多条）分享链接，加入「手动添加」"));
    addButton->setIcon(themedIcon(QStringLiteral(":/icons/plus.svg"),
                                  QColor(QStringLiteral("#A2A6B2"))));
    addButton->setIconSize(QSize(kIconPixels, kIconPixels));
    connect(addButton, &QPushButton::clicked, this, &ProfilesPage::onAddClicked);

    auto *removeButton = new QPushButton(QStringLiteral("删除"), this);
    removeButton->setObjectName(QStringLiteral("dangerButton"));
    removeButton->setToolTip(QStringLiteral("删除选中的节点（可按住 Ctrl/Shift 多选）"));
    // 危险按钮的图标色与 QSS 里 #dangerButton 的文字色一致（danger #FF5D6C）
    removeButton->setIcon(themedIcon(QStringLiteral(":/icons/trash.svg"),
                                     QColor(QStringLiteral("#FF5D6C"))));
    removeButton->setIconSize(QSize(kIconPixels, kIconPixels));
    connect(removeButton, &QPushButton::clicked, this, &ProfilesPage::onRemoveClicked);

    buttonRow->addWidget(addButton);
    buttonRow->addWidget(removeButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);
}

void ProfilesPage::setStore(ProfileStore *store)
{
    if (m_store == store)
        return;

    // 切数据源时先把旧连接断开，避免旧 store 的 changed 打进来重建一个已经
    // 不属于它的树（本项目的 store 生命周期与窗口一致，但"能换"这件事要成立）。
    if (m_store)
        disconnect(m_store, nullptr, this, nullptr);
    m_store = store;

    if (m_store) {
        // 任何修改之后重建：行号/树项的映射只在 rebuild() 里建立，
        // 页面不另存一份节点副本（两份真相必然失同步）。
        connect(m_store, &ProfileStore::changed, this, &ProfilesPage::rebuild);
        connect(m_store, &ProfileStore::loaded, this, &ProfilesPage::rebuild);
    }
    rebuild();
}

void ProfilesPage::setConnectedProfileIdProvider(std::function<QString()> provider)
{
    // 只存"怎么问"，不存"答案"：连接目标随时会变，缓存一份就是第二份真相。
    m_connectedProfileIdProvider = std::move(provider);
}

QString ProfilesPage::connectedNameAmong(const QStringList &profileIds) const
{
    if (!m_connectedProfileIdProvider || !m_store)
        return QString();
    const QString activeId = m_connectedProfileIdProvider();
    if (activeId.isEmpty() || !profileIds.contains(activeId))
        return QString();
    // 名字可能在"选中之后、删除之前"被订阅刷新改掉，所以现查；
    // 查不到（已经被删了）也要返回一个非空串 —— 那个状态下照样必须先断开。
    if (const Profile *p = m_store->find(activeId))
        return p->name;
    return QStringLiteral("（已不存在的节点）");
}

QString ProfilesPage::connectedNameInSubscription(const QString &subscriptionId) const
{
    if (!m_store)
        return QString();
    QStringList ids;
    const QVector<Profile> profiles = m_store->profilesOf(subscriptionId);
    ids.reserve(profiles.size());
    for (const Profile &p : profiles)
        ids.append(p.id);
    return connectedNameAmong(ids);
}

void ProfilesPage::requestDisconnectForDelete(const QString &reason)
{
    emit disconnectRequested(reason);
}

void ProfilesPage::rebuild()
{
    if (!m_tree)
        return;
    buildTree();
}

QString ProfilesPage::needle() const
{
    return m_search ? m_search->text().trimmed() : QString();
}

bool ProfilesPage::profileMatches(const QString &name, const QString &server,
                                  const QString &needleText) const
{
    if (needleText.isEmpty())
        return true;
    // 大小写不敏感的子串匹配。
    //   为什么也要匹配 server：节点名常常是 "🇭🇰 01" 这种，用户真正想找的
    //   往往是 "hk.example.com"；只搜名字会让人以为"搜不到"。
    //   不做模糊/拼音/正则：那是"搜索"这个产品能力，需要单独设计；
    //   这里只保证 substring 语义可预测（用户输入什么就看到什么）。
    return name.contains(needleText, Qt::CaseInsensitive)
           || server.contains(needleText, Qt::CaseInsensitive);
}

void ProfilesPage::buildTree()
{
    if (!m_tree)
        return;

    // 记住"当前选中的是哪条节点"再清空：增删会让整棵树重排，
    // 按行号恢复会跳到别的节点上。存 id 才稳（见头文件约束①）。
    const QString previousId = m_selectedProfileId;

    // 记住哪些分组是**折叠**的：用户手动收起的组，重建后不该自己弹开。
    // （重建发生在每次增删/搜索，如果一律 setExpanded(true)，
    //   用户收起 100 个节点的组之后点一下删除，它就又全展开了。）
    QSet<QString> collapsed;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_tree->topLevelItem(i);
        if (!item->isExpanded())
            collapsed.insert(item->data(0, kRoleId).toString());
    }

    // 重建期间 clear() 会发 itemSelectionChanged（"没有选中"），
    // 那是程序行为不是用户意图，必须拦掉 —— 否则每次重建都会把选中记忆抹掉。
    m_rebuilding = true;
    m_tree->clear();

    const QString needleText = needle();

    if (!m_store) {
        m_rebuilding = false;
        updateCountLabel(0, 0);
        return;
    }

    // ---- 一次遍历，按归属分组 ----
    //
    // 为什么不直接对每个订阅调 profilesOf()：
    //   那是 O(订阅数 × 节点数)。50 个订阅 × 2000 节点 = 10 万次比较，
    //   而这里一次遍历就够。refreshing 一次订阅就会调 rebuild()，
    //   所以这个常数会被用户真实感知到。
    QVector<Subscription> subs = m_store->subscriptions();
    QHash<QString, QStringList> idsByGroup;
    QStringList groupOrder;
    QStringList unknownGroups;   // 节点还在，但订阅记录已经没了的归属 id
    // 一次遍历建两份索引：归属 → id 列表，以及 id → Profile 副本。
    //
    // 为什么要把 Profile 也拷出来（看起来"多存了一份数据"）：
    //   后面每一行都要读 name/server/protocol。若改成 `m_store->find(id)`，
    //   那是一次线性扫描 —— 嵌在"订阅 × 节点"的两层循环里就是 O(n²)。
    //   2000 个节点时 rebuild() 要被调用多次（增删各一次），用户能直接感觉到卡顿。
    //   这里的拷贝是**只读快照**，用完即弃；它不会成为第二份真相
    //   （真相仍在 store，且下一行代码就到 rebuild 的寿命尽头）。
    QHash<QString, Profile> byId;
    byId.reserve(m_store->count());
    for (const Profile &p : m_store->profiles()) {
        if (!idsByGroup.contains(p.subscriptionId))
            groupOrder.append(p.subscriptionId);
        idsByGroup[p.subscriptionId].append(p.id);
        byId.insert(p.id, p);
    }

    QSet<QString> knownSubIds;
    for (const Subscription &s : subs)
        knownSubIds.insert(s.id);

    int visibleCount = 0;

    // ---- ① 订阅分组（有 Subscription 记录的那些）----
    for (const Subscription &sub : subs) {
        const QStringList allIds = idsByGroup.value(sub.id);
        const bool groupNameHit = !needleText.isEmpty()
            && (sub.name.contains(needleText, Qt::CaseInsensitive)
                || QUrl(sub.url).host().contains(needleText, Qt::CaseInsensitive));

        QStringList visibleIds;
        visibleIds.reserve(allIds.size());
        for (const QString &id : allIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (groupNameHit || profileMatches(it->name, it->server, needleText))
                visibleIds.append(id);
        }

        // 空分组：
        //   · 没有过滤时**保留**（哪怕 0 个节点）—— 用户全删完节点后，
        //     还需要能在这个组上右键"删除订阅"把订阅记录一起清掉；
        //   · 过滤时隐藏（搜索的语义是"把命中的东西找出来"，空组没有意义）。
        if (!needleText.isEmpty() && visibleIds.isEmpty())
            continue;

        auto *group = new QTreeWidgetItem(m_tree);
        group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
        group->setData(0, kRoleId, sub.id);
        group->setText(0, sub.name.isEmpty() ? sub.displayUrl() : sub.name);
        // 一级项必须能看出**来源**：只显示"订阅1/订阅2" 等于没说。
        // 订阅名默认就是 host，但用户可能改过名，所以这里把 host 单独带上。
        group->setText(1, groupMetaText(sub, allIds.size(), visibleIds.size(), !needleText.isEmpty()));
        group->setToolTip(0, QStringLiteral("%1\n%2\n共 %3 个节点%4")
                                 .arg(group->text(0),
                                      sub.displayUrl())   // displayUrl 是**唯一**允许展示的形态（token 全隐）
                                 .arg(allIds.size())
                                 .arg(sub.lastRefreshError.isEmpty()
                                          ? QString()
                                          : QStringLiteral("\n上次刷新失败：%1").arg(sub.lastRefreshError)));
        group->setToolTip(1, group->toolTip(0));
        QFont bold = group->font(0);
        bold.setBold(true);
        group->setFont(0, bold);
        group->setForeground(0, kGroupText);
        group->setForeground(1, kMetaText);

        for (const QString &id : visibleIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            makeProfileItem(group, *it);
            ++visibleCount;
        }

        if (needleText.isEmpty())
            group->setExpanded(!collapsed.contains(sub.id));
        else
            group->setExpanded(true);   // 搜索时**自动展开所有有命中的组**
    }

    // ---- ② 「手动添加」分组（粘贴导入的节点）----
    //
    // "manual" 是一条**伪订阅**：ProfileStore 里没有对应的 Subscription 记录，
    // 但 purgeOrphans() 会明确放行它（见 ProfileStore.h）。所以这里必须单独
    // 造一个组，否则手工导入的节点会凭空消失 —— 那正是"节点导入成功但列表里没有"
    // 这类投诉的来源。
    const QString manualId = ProfileStore::manualSubscriptionId();
    const QStringList manualIds = idsByGroup.value(manualId);
    if (!manualIds.isEmpty()) {
        QStringList visibleIds;
        for (const QString &id : manualIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (profileMatches(it->name, it->server, needleText))
                visibleIds.append(id);
        }
        if (needleText.isEmpty() || !visibleIds.isEmpty()) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
            group->setData(0, kRoleId, manualId);
            group->setText(0, QStringLiteral("手动添加"));
            group->setText(1, needleText.isEmpty()
                                  ? QStringLiteral("%1 个节点").arg(manualIds.size())
                                  : QStringLiteral("%1/%2 个节点")
                                        .arg(visibleIds.size()).arg(manualIds.size()));
            group->setToolTip(0, QStringLiteral("手动添加：通过「新增」或粘贴导入的节点。\n"
                                                "它们没有订阅地址，无法整体刷新。"));
            group->setToolTip(1, group->toolTip(0));
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
            group->setForeground(0, kGroupText);
            group->setForeground(1, kMetaText);
            for (const QString &id : visibleIds) {
                const auto it = byId.constFind(id);
                if (it == byId.constEnd())
                    continue;
                makeProfileItem(group, *it);
                ++visibleCount;
            }
            group->setExpanded(needleText.isEmpty() ? !collapsed.contains(manualId) : true);
        }
    }

    // ---- ③ 孤儿分组（节点还在、订阅记录已不存在）----
    //
    // 正常路径下 purgeOrphans() 会在 load() 后清掉它们，但**内存里**仍可能出现
    // 一瞬间的不一致（比如删订阅的实现被改坏）。这里把它们显示出来而不是静默吞掉：
    // 宁可让用户看到一行"未归属"，也不能让节点凭空消失 —— 用户只会以为数据丢了。
    for (const QString &groupId : groupOrder) {
        if (groupId == manualId || knownSubIds.contains(groupId))
            continue;
        unknownGroups.append(groupId);
    }
    for (const QString &groupId : unknownGroups) {
        const QStringList ids = idsByGroup.value(groupId);
        QStringList visibleIds;
        for (const QString &id : ids) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (profileMatches(it->name, it->server, needleText))
                visibleIds.append(id);
        }
        if (needleText.isEmpty() || !visibleIds.isEmpty()) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
            group->setData(0, kRoleId, groupId);
            group->setText(0, QStringLiteral("未归属节点"));
            group->setText(1, QStringLiteral("%1 个节点").arg(visibleIds.size()));
            group->setToolTip(0, QStringLiteral("这些节点的订阅记录已不存在（孤儿）。\n"
                                                "可以右键删除本组，或重新导入对应订阅。"));
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
            group->setForeground(0, kGroupText);
            group->setForeground(1, kMetaText);
            for (const QString &id : visibleIds) {
                const auto it = byId.constFind(id);
                if (it == byId.constEnd())
                    continue;
                makeProfileItem(group, *it);
                ++visibleCount;
            }
            group->setExpanded(true);
        }
    }

    m_rebuilding = false;

    restoreSelection(previousId);
    updateCountLabel(visibleCount, m_store->count());
    updateSubscriptionInfoLabel();
}

QString ProfilesPage::groupMetaText(const Subscription &sub, int total, int matched, bool filtering)
{
    // 一级项的右列：域名 · 节点数 · 更新时间。
    //   · 域名是"不同的订阅地址不会自动分组"这个诉求的直接答案 ——
    //     用户看到 rbrx.dpdns.org 与 another.example.com 两组，立刻明白
    //     "这些节点来自两个不同的订阅地址"；只显示"订阅1/订阅2"等于没说。
    //   · 节点数在过滤时显示 "3/120"，让用户知道"这一组里还有多少没显示"。
    QStringList parts;
    const QString host = QUrl(sub.url).host();
    if (!host.isEmpty())
        parts << host;
    if (filtering)
        parts << QStringLiteral("%1/%2 个节点").arg(matched).arg(total);
    else
        parts << QStringLiteral("%1 个节点").arg(total);
    const QString when = shortTime(sub.lastRefreshAt);
    if (!when.isEmpty())
        parts << QStringLiteral("%1 更新").arg(when);
    return parts.join(QStringLiteral(" · "));
}

QTreeWidgetItem *ProfilesPage::makeProfileItem(QTreeWidgetItem *group, const Profile &p)
{
    auto *item = new QTreeWidgetItem(group);
    item->setData(0, kRoleKind, QString::fromLatin1(kKindProfile));
    item->setData(0, kRoleId, p.id);

    const bool supported = isKernelSupported(p.protocol);
    // 二级项：名字在左，协议 + 端口 + 传输在右。
    //   为什么把协议/端口放到第二列而不是拼进名字：
    //   节点名经常带 emoji 与机场前缀（"🇭🇰_香港_HKT官网"），拼上协议后
    //   一行里有效信息密度更低、且不同长度会参差。分列后左列只看"是哪台"，
    //   右列只看"怎么连"，扫视成本低得多。
    item->setText(0, supported ? p.name
                               : QStringLiteral("%1  （内核不支持）").arg(p.name));
    item->setText(1, QStringLiteral("%1 · %2/%3")
                         .arg(protocolDisplayName(p.protocol))
                         .arg(p.port)
                         .arg(transportName(p.transport)));

    QString tip = QStringLiteral("%1\n%2:%3\n传输：%4   安全：%5")
                      .arg(p.name, p.server)
                      .arg(p.port)
                      .arg(transportName(p.transport), securityName(p.security));
    if (!supported) {
        // 灰显但**必须显示**（SPEC A3-b）：静默丢弃会让用户以为导入失败。
        // 去掉 ItemIsEnabled 后该项不可选中、不可连接，但**仍然可以被右键**
        // （QTreeWidget::itemAt() 对禁用项照样返回它）—— 右键菜单里有"删除这个节点"，
        // 所以"不能用的节点删不掉"这个死角被堵上了。
        item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        item->setForeground(0, kDisabledText);
        item->setForeground(1, kDisabledText);
        tip += QStringLiteral("\n\n该协议内核不支持，只能显示不能连接。\n右键可删除这个节点。");
        if (!p.unsupportedReason.isEmpty())
            tip += QStringLiteral("\n原因：%1").arg(p.unsupportedReason);
    } else {
        item->setForeground(0, kProfileText);
        item->setForeground(1, kMetaText);
    }
    item->setToolTip(0, tip);
    item->setToolTip(1, tip);
    return item;
}

void ProfilesPage::restoreSelection(const QString &previousId)
{
    if (!m_tree)
        return;

    // 按 id 找回同一条节点（不按行号：重建会让行号整体平移）。
    QTreeWidgetItem *target = nullptr;
    for (int g = 0; g < m_tree->topLevelItemCount() && !target; ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (child->data(0, kRoleId).toString() == previousId) {
                target = child;
                break;
            }
        }
    }

    const QString needleText = needle();
    if (target) {
        m_rebuilding = true;              // 程序性选中，不当作"用户改选"
        m_tree->setCurrentItem(target);
        m_tree->scrollToItem(target);
        m_rebuilding = false;
        if (m_selectedProfileId != previousId) {
            m_selectedProfileId = previousId;
            emit profileSelectionChanged(m_selectedProfileId);
        }
        return;
    }

    // 原选中项不在树里了（被删掉 / 被过滤掉）：
    //   · 有过滤串时**不退回第一行** —— 用户在搜索框里打字，自动跳到别的节点
    //     会让顶部卡片和地图标记乱变，看起来像"搜索把我连的节点换了"。
    //     这时保留 m_selectedProfileId（用户的意图）并把屏幕上高亮清掉即可。
    //   · 无过滤串时退回第一条可选节点：首次启动/刚导入完，用户需要
    //     "一个已经就绪的当前节点"，否则点「连接」会得到"请先选择节点"。
    if (!needleText.isEmpty())
        return;

    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (!(child->flags() & Qt::ItemIsEnabled))
                continue;   // 内核不支持的节点不能当"当前节点"
            m_rebuilding = true;
            m_tree->setCurrentItem(child);
            m_rebuilding = false;
            const QString id = child->data(0, kRoleId).toString();
            if (m_selectedProfileId != id) {
                m_selectedProfileId = id;
                emit profileSelectionChanged(m_selectedProfileId);
            }
            return;
        }
    }
}

void ProfilesPage::onSelectionChanged()
{
    if (m_rebuilding || !m_tree)
        return;

    // 选中一级项（订阅）时**不改当前节点**：用户只是在整理分组，
    // 这时候把顶卡/地图标记切走会很唐突（而且订阅本身没有可连接的属性）。
    QString id;
    const QList<QTreeWidgetItem *> selected = m_tree->selectedItems();
    for (QTreeWidgetItem *item : selected) {
        if (isProfileItem(item)) {
            id = item->data(0, kRoleId).toString();
            break;
        }
    }
    if (id.isEmpty())
        return;   // 只选中了订阅 / 空选择 → 保留原来的当前节点

    if (m_selectedProfileId != id) {
        m_selectedProfileId = id;
        emit profileSelectionChanged(id);
    }
}

bool ProfilesPage::isProfileItem(const QTreeWidgetItem *item)
{
    return item && item->data(0, kRoleKind).toString() == QLatin1String(kKindProfile);
}

bool ProfilesPage::isGroupItem(const QTreeWidgetItem *item)
{
    return item && item->data(0, kRoleKind).toString() == QLatin1String(kKindGroup);
}

QStringList ProfilesPage::selectedProfileIds() const
{
    QStringList ids;
    if (!m_tree)
        return ids;
    for (QTreeWidgetItem *item : m_tree->selectedItems()) {
        if (isProfileItem(item))
            ids.append(item->data(0, kRoleId).toString());
    }
    return ids;
}

QString ProfilesPage::selectedSubscriptionId() const
{
    if (!m_tree)
        return QString();
    const QList<QTreeWidgetItem *> selected = m_tree->selectedItems();
    for (QTreeWidgetItem *item : selected) {
        if (isGroupItem(item))
            return item->data(0, kRoleId).toString();
    }
    return QString();
}

void ProfilesPage::selectProfile(const QString &profileId)
{
    m_selectedProfileId = profileId;
    if (!m_tree)
        return;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (child->data(0, kRoleId).toString() == profileId) {
                m_rebuilding = true;
                m_tree->setCurrentItem(child);
                m_tree->scrollToItem(child);
                m_rebuilding = false;
                return;
            }
        }
    }
}

void ProfilesPage::updateCountLabel(int visible, int total)
{
    if (!m_countLabel)
        return;
    // 形如 "3/48"。总和为 0 时显示空串：新建用户看到 "0/0" 只会困惑。
    // 命中 0 而总数非 0 时会自然显示 "0/48" —— 这是"搜索词没匹配上"最直接的
    // 信号，不需要额外加一个"没有匹配"的占位行（那会把树撑高、还要管清空）。
    m_countLabel->setText(total > 0 ? QStringLiteral("%1/%2").arg(visible).arg(total)
                                    : QString());
}

void ProfilesPage::updateSubscriptionInfoLabel()
{
    if (!m_subscriptionInfoLabel)
        return;

    // 数据来源只有一条：ProfileStore 里的 Subscription.userInfo。
    // 这里**不做任何推算/估算**：拿不到就整行隐藏，不编一个"已用 — / —"的空壳
    // —— 假数字比没有更糟，用户会据此判断"还剩多少流量可用"。
    QStringList lines;
    if (m_store) {
        for (const Subscription &sub : m_store->subscriptions()) {
            if (!sub.userInfo.hasUserInfo)
                continue;
            // summaryText() 是"已用 x / y · 到期 z"的统一口径（CONTRACT §4.9），
            // 不在 UI 里重写一遍格式化逻辑 —— 两处格式化必然漂移。
            lines.append(QStringLiteral("%1：%2").arg(sub.name, sub.userInfo.summaryText()));
        }
    }

    if (lines.isEmpty()) {
        m_subscriptionInfoLabel->setVisible(false);
        m_subscriptionInfoLabel->clear();
        return;
    }

    m_subscriptionInfoLabel->setText(lines.join(QStringLiteral("　|　")));
    m_subscriptionInfoLabel->setToolTip(lines.join(QLatin1Char('\n')));
    m_subscriptionInfoLabel->setVisible(true);
}

bool ProfilesPage::confirmDisconnectAndDelete(const QString &connectedName, int count)
{
    // SPEC B10 逐字要求的确认框：
    //   文案 `该节点正在连接，删除将断开连接。是否继续？`
    //   按钮 `[断开并删除]` / `[取消]`
    //
    // 为什么不用 QMessageBox::question(Yes|No)：SPEC 点名了按钮文字。
    // Yes/No 在中文界面下面板会显示"是/否"，用户读不出"这会断开我的连接"
    // 这个关键信息 —— 而这正是本缺陷最容易让用户误触的地方。
    // 所以自定义按钮，并把 YesButton 的文本改掉（保留 Yes 角色，
    // 这样默认按钮/回车语义仍然正常）。
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("删除正在连接的节点"));
    box.setText(QStringLiteral("该节点正在连接，删除将断开连接。是否继续？"));
    // 多选时补充规模信息：SPEC 的单数文案针对一个节点，
    // 一次删多个时用户更需要知道"要删几个"。
    if (count > 1) {
        box.setInformativeText(QStringLiteral("本次将删除 %1 个节点，其中「%2」正在连接。"
                                              "\n此操作不可撤销。")
                                   .arg(count)
                                   .arg(connectedName));
    } else {
        box.setInformativeText(QStringLiteral("节点「%1」\n此操作不可撤销。").arg(connectedName));
    }
    QPushButton *disconnectBtn = box.addButton(QStringLiteral("断开并删除"),
                                               QMessageBox::YesRole);
    QPushButton *cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancelBtn);   // 默认落在"取消"：这是破坏性操作
    box.exec();
    return box.clickedButton() == disconnectBtn;
}

void ProfilesPage::persist()
{
    // ⚠️ 这一步是"删除"这个功能里最容易漏、也最难被发现的一环。
    //   ProfileStore 采用"修改只动内存 + 显式 save()"（见其文件头取舍①）。
    //   只在内存里删、不 save()，本进程内看起来一切正常，**重启后节点全部回来** ——
    //   用户会认为"删除功能还是坏的"，而且比"点了没反应"更难归因。
    if (!m_store)
        return;
    if (!m_store->save())
        emit statusMessage(QStringLiteral("节点保存失败（详见日志）"), 5000);
}

void ProfilesPage::onRemoveClicked()
{
    if (!m_store)
        return;

    const QStringList ids = selectedProfileIds();
    if (ids.isEmpty()) {
        // 明确告诉用户"要选中才能删"，而不是让他猜按钮是不是坏的
        // （用户报的"无法删除"里，相当一部分就是这样：没有选中项，点了没反应）。
        QMessageBox::information(this, QStringLiteral("删除节点"),
                                 QStringLiteral("请先选择要删除的节点。\n\n"
                                                "小提示：按住 Ctrl 或 Shift 可以多选。"));
        return;
    }

    // 二次确认：删除是不可撤销的（本项目没有回收站），且会连带写盘。
    //
    // ⚠️ SPEC B10：如果删除范围内有**正在连接**的节点，必须先断开再删。
    //    不这么做的话：内核还在跑，而它的 Profile 已经从 store 里消失 ——
    //    ConnectionController 的 activeProfileId 指向一个查不到的 id，
    //    状态再也不会收敛回 Disconnected，界面永远显示"已连接"却没有节点可查。
    //    QA 用真内核端到端实测复现过这个状态（删完 pid 仍在跑）。
    const QString connectedName = connectedNameAmong(ids);
    if (!connectedName.isEmpty()) {
        const bool ok = confirmDisconnectAndDelete(connectedName, ids.size());
        if (!ok)
            return;
        // 先断开，再删。顺序不能反：先删的话上面那个"指向不存在的 id"
        // 的中间态就已经发生了，断开逻辑会拿不到节点信息。
        requestDisconnectForDelete(
            QStringLiteral("正在连接的节点「%1」被删除，已自动断开").arg(connectedName));
    } else {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("删除节点"),
            QStringLiteral("确定删除选中的 %1 个节点？\n\n此操作不可撤销。").arg(ids.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    const bool removed = m_store->removeProfiles(ids);
    if (!removed) {
        emit statusMessage(QStringLiteral("没有删除任何节点"), 3000);
        return;
    }
    persist();
    // removeProfiles 会 emit changed() → rebuild() 已经跑过一次；
    // 这里再显式 rebuild() 是为了"即便将来 store 不发信号，界面也必须刷新"
    // 这条保险（重建是幂等的，代价是一次遍历）。
    rebuild();
    emit logMessage(QStringLiteral("已删除 %1 个节点").arg(ids.size()));
    emit statusMessage(QStringLiteral("已删除 %1 个节点").arg(ids.size()), 5000);
}

void ProfilesPage::onAddClicked()
{
    if (!m_store)
        return;

    bool accepted = false;
    // 用多行输入框而不是单行：用户常常一次拿到好几条分享链接。
    // （任务要求"粘贴单条"，但多行是单行的超集，不接受多行的实现会逼用户
    //   一条条粘贴 —— 纯属自找麻烦。）
    const QString text = QInputDialog::getMultiLineText(
        this, QStringLiteral("新增节点"),
        QStringLiteral("粘贴分享链接（每行一条，支持 vmess:// vless:// trojan:// ss:// hy2://）："),
        QString(), &accepted);
    if (!accepted || text.trimmed().isEmpty())
        return;

    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList addedIds;
    QStringList failed;
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty())
            continue;
        // 逐行调 UriParser::parse()（无 IO / 无网络 / 永不抛异常）。
        // 手工新增只接受"一条分享链接"，不接受整份订阅正文 ——
        // 后者是「导入订阅」的职责，走那里才能把订阅地址/流量记下来。
        const UriParser::ParseOutcome outcome = UriParser::parse(line);
        if (!outcome.ok) {
            failed.append(QStringLiteral("[%1] %2")
                              .arg(outcome.error.code, outcome.error.detail));
            continue;
        }
        Profile p = outcome.profile;
        // 归属 = "manual"：手工节点的伪订阅，purgeOrphans() 会放行它。
        // 显式写出来而不是留空，理由见 ProfileStore.h（留空也会被 materialize
        // 兜成 manual，但"看得见的意图"比"依赖兜底"更容易读）。
        p.subscriptionId = ProfileStore::manualSubscriptionId();
        // ⚠️ 入参 p 的 id 是**空的**（解析层不生成 id），id 由 addProfile 内部
        // 的 materialize() 补齐。所以不能拿 p.id 当"新增成功"的凭据 ——
        // 那会得到一个空串。这里按 store 的去重键反查真正落库的那条。
        m_store->addProfile(p);
        const QString key = ProfileStore::dedupKey(p);
        for (const Profile &stored : m_store->profilesOf(p.subscriptionId)) {
            if (ProfileStore::dedupKey(stored) == key) {
                addedIds.append(stored.id);
                break;
            }
        }
    }

    if (addedIds.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("新增节点"),
                             QStringLiteral("没有解析出可用的节点。\n\n%1")
                                 .arg(failed.isEmpty() ? QStringLiteral("输入为空")
                                                       : failed.join(QLatin1Char('\n'))));
        return;
    }

    persist();
    rebuild();
    // 把最后一条设成当前节点：用户刚加完通常就想连它。
    selectProfile(addedIds.last());

    QString message = QStringLiteral("已新增 %1 个节点").arg(addedIds.size());
    if (!failed.isEmpty())
        message += QStringLiteral("，%1 行无法识别").arg(failed.size());
    emit logMessage(message);
    emit statusMessage(message, 5000);
}

void ProfilesPage::showItemContextMenu(const QPoint &pos)
{
    if (!m_tree || !m_store)
        return;

    QTreeWidgetItem *item = m_tree->itemAt(pos);
    if (!item)
        return;

    QMenu menu(this);
    if (isGroupItem(item)) {
        const QString groupId = item->data(0, kRoleId).toString();
        const bool isManual = (groupId == ProfileStore::manualSubscriptionId());
        const Subscription *sub = isManual ? nullptr : m_store->findSubscription(groupId);
        const int nodeCount = m_store->profilesOf(groupId).size();

        QAction *refreshAction = nullptr;
        if (sub != nullptr) {
            // 刷新 = 重新拉取该订阅地址，并用结果**整批替换**这一组的节点
            // （其他组的节点一个字节都不动，语义见 ProfileStore::replaceSubscription）。
            refreshAction = menu.addAction(QStringLiteral("刷新这个订阅"));
            refreshAction->setEnabled(!sub->url.isEmpty());
            if (sub->url.isEmpty())
                refreshAction->setToolTip(QStringLiteral("该订阅没有保存地址，无法刷新"));
        }
        if (!isManual && sub != nullptr) {
            menu.addAction(QStringLiteral("重命名订阅…"));
        }
        menu.addSeparator();
        QAction *removeAction = menu.addAction(
            isManual ? QStringLiteral("删除这一组的全部节点…")
                     : QStringLiteral("删除这个订阅…"));
        removeAction->setToolTip(
            QStringLiteral("会同时删除该分组下的 %1 个节点").arg(nodeCount));

        QAction *chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (!chosen)
            return;
        if (chosen == refreshAction)
            refreshSubscription(groupId);
        else if (chosen == removeAction)
            removeSubscriptionWithConfirm(groupId);
        else if (chosen->text().startsWith(QStringLiteral("重命名")))
            renameSubscription(groupId);
        return;
    }

    if (!isProfileItem(item))
        return;

    const QString profileId = item->data(0, kRoleId).toString();
    QAction *copyAction = menu.addAction(QStringLiteral("复制分享链接"));
    QAction *copyAddrAction = menu.addAction(QStringLiteral("复制节点地址（server:port）"));
    menu.addSeparator();
    QAction *removeAction = menu.addAction(QStringLiteral("删除这个节点"));

    QAction *chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
    if (!chosen)
        return;
    if (chosen == copyAction)
        copyShareUri(profileId);
    else if (chosen == copyAddrAction) {
        if (const Profile *p = m_store->find(profileId)) {
            QApplication::clipboard()->setText(QStringLiteral("%1:%2").arg(p->server).arg(p->port));
            emit statusMessage(QStringLiteral("已复制节点地址"), 3000);
        }
    } else if (chosen == removeAction) {
        removeSingleProfile(profileId);
    }
}

void ProfilesPage::copyShareUri(const QString &profileId)
{
    if (!m_store)
        return;
    const Profile *p = m_store->find(profileId);
    if (!p)
        return;

    // ⚠️ 关于 rawUri 的脱敏问题（这是本条功能能不能做的前提，必须先说清）：
    //   · Profile::rawUri 的契约是"**已脱敏**的原始分享链接"（见 Profile.h 该字段
    //     与本项目 Redact 的硬规则：凡进入磁盘/日志的 URI 必须先脱敏）。
    //   · 也就是说，即便它非空，里面的 uuid / 密码 / token 也已经是 "***"。
    //     **把脱敏后的链接复制给用户是欺骗**：他粘到别处根本连不上，
    //     而界面上又写着"已复制分享链接"。
    //   · 实测（grep 全仓）：解析层**没有**填 rawUri 的代码路径，所以现网数据里
    //     这个字段基本为空。既然拿不到可用的原文，就不该假装能复制。
    // 所以这里的策略是：能复制才复制，不能就**明确说明原因**并给出可用的替代项
    // （复制节点地址），绝不静默失败 —— 静默失败正是本次用户投诉的根源。
    const QString raw = p->rawUri.trimmed();
    const bool redacted = raw.contains(QStringLiteral("***"))
                          || raw.contains(QStringLiteral("****"));
    if (raw.isEmpty() || redacted) {
        QMessageBox::information(
            this, QStringLiteral("复制分享链接"),
            QStringLiteral("这个节点的分享链接无法复制。\n\n"
                           "原因：%1\n\n"
                           "你仍然可以右键选择「复制节点地址（server:port）」，"
                           "或重新导入该订阅以获得最新链接。")
                .arg(raw.isEmpty() ? QStringLiteral("导入时没有保留链接原文（解析器不保存原始 URI）")
                                   : QStringLiteral("保存的链接已脱敏（token/密码被替换为 ***）")));
        return;
    }

    QApplication::clipboard()->setText(raw);
    emit statusMessage(QStringLiteral("已复制分享链接"), 3000);
    emit logMessage(QStringLiteral("已复制节点「%1」的分享链接").arg(p->name));
}

void ProfilesPage::removeSingleProfile(const QString &profileId)
{
    if (!m_store)
        return;
    const Profile *p = m_store->find(profileId);
    if (!p)
        return;
    const QString name = p->name;

    // 与批量删除同一条 B10 规则：正在连接的那个要先断开。
    const QString connectedName = connectedNameAmong({profileId});
    if (!connectedName.isEmpty()) {
        const bool ok = confirmDisconnectAndDelete(connectedName, 1);
        if (!ok)
            return;
        requestDisconnectForDelete(
            QStringLiteral("正在连接的节点「%1」被删除，已自动断开").arg(name));
    } else {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("删除节点"),
            QStringLiteral("确定删除节点「%1」？\n\n此操作不可撤销。").arg(name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    if (!m_store->removeProfile(profileId))
        return;
    persist();
    rebuild();
    emit logMessage(QStringLiteral("已删除节点「%1」").arg(name));
    emit statusMessage(QStringLiteral("已删除 1 个节点"), 5000);
}

void ProfilesPage::refreshSubscription(const QString &subscriptionId)
{
    if (!m_store)
        return;
    if (subscriptionId == ProfileStore::manualSubscriptionId()) {
        // 手工节点没有可再拉取的地址：说清楚，不要发一个空 URL 出去。
        QMessageBox::information(this, QStringLiteral("刷新订阅"),
                                 QStringLiteral("「手动添加」里的节点没有订阅地址，无法刷新。"));
        return;
    }
    const Subscription *sub = m_store->findSubscription(subscriptionId);
    if (!sub || sub->url.trimmed().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("刷新订阅"),
                                 QStringLiteral("这个订阅没有保存地址，无法刷新。"));
        return;
    }
    // 真正的 HTTP 拉取在 MainWindow（它持有 QNetworkAccessManager 与导入链路）。
    // 页面只表达意图，不自己发网络请求 —— 否则"导入"会出现两条实现，
    // 一条走流量条/日志/去重，另一条不走。
    emit refreshSubscriptionRequested(subscriptionId);
}

void ProfilesPage::removeSubscriptionWithConfirm(const QString &subscriptionId)
{
    if (!m_store)
        return;

    const bool isManual = (subscriptionId == ProfileStore::manualSubscriptionId());
    const Subscription *sub = isManual ? nullptr : m_store->findSubscription(subscriptionId);
    const QString name = isManual ? QStringLiteral("手动添加")
                                  : (sub ? sub->name : QStringLiteral("未归属节点"));
    const int nodeCount = m_store->profilesOf(subscriptionId).size();

    // 二次确认必须把**连带影响**写清楚：用户点"删除订阅"时以为只删一条记录，
    // 结果 N 个节点一起消失 —— 这类"范围超出预期"的删除是最容易引发投诉的操作。
    QString detail;
    if (isManual)
        detail = QStringLiteral("将删除「%1」里的全部 %2 个节点（这些节点没有订阅地址，"
                                "删除后无法通过刷新找回）。").arg(name).arg(nodeCount);
    else
        detail = QStringLiteral("将删除订阅「%1」%2，"
                                "并同时删除它名下的 %3 个节点。\n\n"
                                "此操作不可撤销（之后可以重新导入该订阅地址找回节点）。")
                     .arg(name,
                          sub ? QStringLiteral("（%1）").arg(sub->displayUrl()) : QString(),
                          QString::number(nodeCount));

    // B10：整组删除同样要处理"组里有节点正在连接"。
    const QString connectedName = connectedNameInSubscription(subscriptionId);
    if (!connectedName.isEmpty())
        detail += QStringLiteral("\n\n⚠️「%1」正在连接，删除将断开连接。").arg(connectedName);

    const auto answer = QMessageBox::question(
        this, QStringLiteral("删除订阅"),
        QStringLiteral("确定删除吗？\n\n%1").arg(detail),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    if (!connectedName.isEmpty())
        requestDisconnectForDelete(
            QStringLiteral("订阅「%1」被删除，其中正在连接的节点「%2」已自动断开")
                .arg(name, connectedName));

    // removeSubscription 是**级联**删除（订阅记录 + 名下全部节点），
    // 不要在这里再补一次 removeProfiles —— 双重删除会多发一次 changed()，
    // 也会在 store 内部计数上留下不一致的可能。
    const bool removed = m_store->removeSubscription(subscriptionId);
    if (!removed) {
        emit statusMessage(QStringLiteral("没有删除任何内容"), 3000);
        return;
    }
    persist();
    rebuild();
    emit logMessage(QStringLiteral("已删除订阅「%1」及其 %2 个节点").arg(name).arg(nodeCount));
    emit statusMessage(isManual ? QStringLiteral("已清空手动添加的节点")
                                : QStringLiteral("已删除订阅「%1」").arg(name),
                       5000);
}

void ProfilesPage::renameSubscription(const QString &subscriptionId)
{
    if (!m_store)
        return;
    const Subscription *found = m_store->findSubscription(subscriptionId);
    if (!found)
        return;
    // 先拷一份：findSubscription 返回的是 store 内部 QVector 元素的指针，
    // 后面 upsertSubscription() 会改这个 vector（指针立刻失效）。
    Subscription sub = *found;

    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("重命名订阅"), QStringLiteral("订阅名称（最多 %1 个字符）：")
                                                .arg(kMaxSubscriptionNameLength),
        QLineEdit::Normal, sub.name, &accepted);
    if (!accepted)
        return;
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("重命名订阅"),
                             QStringLiteral("名称不能为空。"));
        return;
    }
    if (trimmed == sub.name)
        return;

    sub.name = trimmed;
    if (sub.name.size() > kMaxSubscriptionNameLength)
        sub.name.truncate(kMaxSubscriptionNameLength);   // 与 Schema maxLength: 40 对齐

    // sub.id 非空 → upsertSubscription 走"按 id 更新"分支，只改这条记录；
    // 不会因为有同名/同 URL 的另一条订阅而串台。
    if (!m_store->upsertSubscription(sub)) {
        emit statusMessage(QStringLiteral("重命名失败（订阅数上限？）"), 5000);
        return;
    }
    persist();
    rebuild();
    emit logMessage(QStringLiteral("订阅已重命名：%1").arg(sub.name));
}
