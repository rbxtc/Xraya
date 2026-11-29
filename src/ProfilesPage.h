#pragma once
//
// ProfilesPage.h —— 「节点」页（订阅分组树 + 搜索 + 增删 + 订阅级操作）
//
// ============================================================================
// 为什么从 MainWindow 里拆出来（而不是继续写在 buildProfilesPage() 里）
//
// 用户报的两个问题都在这一页上：
//   ① "无法删除节点" —— 删除/新增按钮建出来了却**从没 connect**，点了没反应；
//   ② "不同的订阅地址不会自动分组" —— 列表是 QListWidget 扁平铺，看不出归属。
//
// 修完这两件事，这一页就变成了一个有自己状态的组件：
//   订阅分组树、选中记忆（按 profileId 而不是行号）、过滤串、右键菜单、
//   增删动作、订阅刷新请求。这些状态如果继续挂在 2300 行的 MainWindow 上，
//   任何一个"重建列表"的调用点都会顺手把别的页的状态搞乱 ——
//   上一轮"过滤时动了数据源"的事故就是这么来的。
//
// 所以拆成独立类，边界很明确：
//   · 本类只认 ProfileStore（数据）+ 自己的控件（展示），
//   · 一切"要窗口级能力"的动作（弹导入框、发 HTTP 刷新订阅、写日志、状态栏）
//     都通过**信号**交给 MainWindow —— 本类不直接碰 QNetwork / QMessageBox 之外的窗口设施。
//
// ============================================================================
// 两条硬约束（改代码前先读）
//
// ① **树里只存 id，不存 Profile 指针**。
//    ProfileStore 内部是 QVector<Profile>，任何增删都会重新分配/搬移元素，
//    指针立刻失效（见 ProfileStore.h 文件头"指针稳定性"）。把指针塞进
//    QTreeWidgetItem::setData 后，下一次删除节点就会踩到已释放内存。
//    所以 UserRole 一律存 profileId，取数据永远回 store 查。
//
// ② **删除必须落盘**。
//    用户报的"无法删除"里最阴的一种是"界面上删了、重启又回来"：
//    ProfileStore 是"修改只动内存 + 显式 save()"（见其文件头取舍①）。
//    只调 removeProfiles() 不调 save()，本进程内看着正常，重启全回来。
//    本类所有写操作（增 / 删节点 / 删订阅 / 重命名）末尾都紧跟一次 save()。
//

#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QPoint;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

class ProfileStore;
struct Profile;
struct Subscription;

class ProfilesPage : public QWidget
{
    Q_OBJECT

public:
    explicit ProfilesPage(QWidget *parent = nullptr);
    ~ProfilesPage() override;

    // 注入数据源。为什么不是构造参数：
    //   MainWindow 的构造顺序是 buildUi() → 再建 ProfileStore（buildUi 里
    //   多个页面互相依赖，把 store 提前会牵扯一串初始化顺序）。
    //   所以这里允许"先建页面、后给 store"，给 store 的那一刻立刻重建一次树。
    void setStore(ProfileStore *store);

    // 注入"当前正在连接的节点 id"（空串 = 没有连接）。
    //
    // 为什么需要它（SPEC B10）：删除**正在连接**的节点时，必须先断开再删，
    // 否则内核还在跑、而它的 Profile 已经不在 store 里了 —— 状态机再也
    // 收敛不回来，用户看到的是"界面显示已连接，但没有节点可查"。
    //
    // 参数是一个**回调**而不是 id 快照：连接目标会在两次点击之间变化，
    // 页面不该缓存一份会过期的副本（那就成了第二份真相）。
    void setConnectedProfileIdProvider(std::function<QString()> provider);

    // 全量重建（= 按当前过滤串重算可见分组与可见节点）。
    // 调用时机：store 变了 / 过滤串变了 / 增删之后。
    //
    // 为什么统一成一个入口：上一版"过滤"和"重建"是两条路径
    // （applyProfileFilter 与 rebuildProfileList），两条路径各写一遍遍历，
    // 就必然出现"搜索中刷新订阅后过滤失效"这类偏差。现在只有这一条。
    void rebuild();

    // 当前选中节点的 id；空串 = 没有选中（或选中项已被删除 / 被过滤掉）。
    // ⚠️ 过滤时它**故意保留**：用户的"选择"是意图，"现在看得见什么"是展示，
    // 两者不能互相清零（否则搜个关键字就把正在连接的节点忘了）。
    QString selectedProfileId() const { return m_selectedProfileId; }

    // 由外部指定选中（例如刚导入完把第一条设成当前节点）。
    void selectProfile(const QString &profileId);

    // 主题 / 强调色变化后重刷：预染色图标 + 分组树的前景色。
    void applyTheme();

private:
    // —— 构树 ——
    void buildUi();
    void buildTree();
    // 造一个"节点"二级项。内核不支持的协议**照样建**，只是去掉 ItemIsEnabled
    // 并压暗前景色（用户要求"不能静默丢"，同时也不能让人以为它能连）。
    QTreeWidgetItem *makeProfileItem(QTreeWidgetItem *group, const Profile &p);
    // 一级项（订阅分组）的文本：标题 + "域名 · N 节点 · 更新时间"。
    // 抽成函数是因为它被两处使用：首次构树、以及"过滤命中数"变化后的重写。
    static QString groupMetaText(const Subscription &sub, int total, int matched, bool filtering);

    // —— 过滤 / 计数 ——
    QString needle() const;                 // 当前过滤串（trim 后）
    bool profileMatches(const QString &name, const QString &server, const QString &needle) const;
    void updateCountLabel(int visible, int total);
    void updateSubscriptionInfoLabel();
    // 空状态：没有节点 / 搜索无结果时，用整块空状态替换空列表，
    // 否则用户看到的是一整片黑色（分不清"加载失败"还是"本来就没有"）。
    void updateEmptyState();

    // —— 选择 ——
    void onSelectionChanged();
    void restoreSelection(const QString &previousId);
    QStringList selectedProfileIds() const;      // 多选：所有选中的二级项
    QString selectedSubscriptionId() const;      // 单选：选中的一级项（订阅 id）
    static bool isProfileItem(const QTreeWidgetItem *item);
    static bool isGroupItem(const QTreeWidgetItem *item);

    // —— 动作 ——
    void onAddClicked();        // 新增：粘贴单条分享链接
    void onRemoveClicked();     // 删除：批量删选中的节点
    void showItemContextMenu(const QPoint &pos);
    void refreshSubscription(const QString &subscriptionId);
    void removeSubscriptionWithConfirm(const QString &subscriptionId);
    void renameSubscription(const QString &subscriptionId);
    void copyShareUri(const QString &profileId);
    void removeSingleProfile(const QString &profileId);

    // 写盘后统一收尾：save() 失败时 saveFailed 信号会由 MainWindow 转进日志，
    // 这里只保证"内存改了但盘没写"这种情况一定被吞掉一次提示。
    void persist();

    // 删除前问一句"这些 id 里有正在连接的吗"。
    // 返回非空串 = 那条正在连接的节点名（用于专用确认框）；
    // 返回空串 = 没在连接（走通用确认框）。
    //
    // 为什么返回名字而不是 bool：B10 的确认框文案要求点名"哪个节点正在连接"，
    // 只说"有节点正在连接"用户还得自己回去找。
    QString connectedNameAmong(const QStringList &profileIds) const;
    // 同上，用于"整组删除"：这组里有没有正在连接的那个。
    QString connectedNameInSubscription(const QString &subscriptionId) const;
    // 真的去断开（由 MainWindow 的 ConnectionController 执行）。
    void requestDisconnectForDelete(const QString &reason);
    // SPEC B10 的确认框：文案与按钮文字都是 SPEC 逐字规定的，
    // 所以单独抽一个函数（两处删除路径共用，避免文案漂移）。
    // 返回 true = 用户点了「断开并删除」。
    bool confirmDisconnectAndDelete(const QString &connectedName, int count);

    ProfileStore *m_store = nullptr;

    // 当前连接中的节点 id 提供者（见 setConnectedProfileIdProvider）。
    std::function<QString()> m_connectedProfileIdProvider;

    QTreeWidget *m_tree = nullptr;
    QStackedWidget *m_stage = nullptr;      // 0 = 分组树，1 = 空状态
    QLabel *m_emptyTitle = nullptr;
    QLabel *m_emptyHint = nullptr;
    QLabel *m_emptyIcon = nullptr;
    QPushButton *m_emptyAction = nullptr;   // 只在"一个节点都没有"时显示
    QLineEdit *m_search = nullptr;
    QLabel *m_countLabel = nullptr;
    QLabel *m_subscriptionInfoLabel = nullptr;
    // 按钮图标是预染色位图：切主题 / 换强调色后要重建（见 applyTheme）。
    QPushButton *m_importButton = nullptr;
    QPushButton *m_addButton = nullptr;
    QPushButton *m_removeButton = nullptr;

    // 选中记忆（按 id，不按行号）。理由见头文件顶部约束①与 selectedProfileId()。
    QString m_selectedProfileId;

    // 防重入：重建过程中会 clear() 树，clear 会触发 selectionChanged，
    // 那一刻的"没有选中"是程序行为、不是用户意图 —— 不拦住它会把
    // m_selectedProfileId 抹掉，表现为"刷新一下订阅，选中的节点就丢了"。
    bool m_rebuilding = false;

signals:
    // 选中节点变化（空串 = 无选中）。主窗口据此更新抽屉摘要 / 顶卡 / 地图标记。
    void profileSelectionChanged(const QString &profileId);
    // 用户点了「导入订阅…」（本类不负责弹框，导入是窗口级流程）
    void importRequested();
    // 用户要求刷新某个订阅（真正发 HTTP 的是 MainWindow 的 startSubscriptionFetch）
    void refreshSubscriptionRequested(const QString &subscriptionId);
    // 删除流程要求先断开当前连接（SPEC B10）。
    // 为什么走信号而不是直接调 ConnectionController：本页不持有控制器，
    // 也不该持有 —— "谁在执行连接"是窗口级的事实（见文件头边界说明）。
    void disconnectRequested(const QString &reason);
    // 面向用户的日志 / 状态栏文案
    void logMessage(const QString &text);
    void statusMessage(const QString &text, int timeoutMs);
};
