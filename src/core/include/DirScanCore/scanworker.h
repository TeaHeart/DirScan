#pragma once

#include <DirScanCore/dirscancore_global.h>
#include <DirScanCore/scantypes.h>

#include <QObject>
#include <QString>

#include <condition_variable>
#include <deque>
#include <mutex>

/// 多线程目录扫描器（一次性对象）。
///
/// 一个待扫描目录队列 + N 个扫描线程：
///   - 线程从队列取一个目录，用 QDirListing 逐条目遍历（非递归）；
///   - 遇到子目录就放回队列，交给空闲线程并行处理；
///   - 符号链接和 junction 一律跳过、不跟随（避免链接环让队列无限增长，理由见
///     workerLoop()）；隐藏项照常列出来（"隐藏"是文件属性，不是过滤条件）；
///   - 队列空且没有线程在干活 = 全部扫完。
///
/// 一次扫描 = 一个对象：扫描参数在构造时绑定，start() 只能调用一次，
/// 走到终态（Completed / Stopped）就可以删掉。要再扫一次就 new 一个新对象——
/// 目录队列、状态机这些没有"回到初始值"的逻辑，复用只会把上次的残留带进来。
///
/// "只在终态之后删"是硬要求，析构里没有任何兜底：扫描中途删对象时，线程还在读
/// this 上的 m_queueMutex、还在 flush() 里 emit，析构就算 notify_all() 也只会把
/// "卡在条件变量上"变成"立刻踩到已销毁的 mutex"，救不了命，还更容易把 UAF 藏起来。
/// 正常路径由 start() 的 join 保证——它回来时线程已经全部结束。
///
/// 生命周期状态见 ScanState：每次迁移都通过 stateChanged 单向下发，
/// 界面据此决定按钮文字/可用性、输入控件禁用、计时器启停和收尾文案。
/// 终态就是唯一的"结束信号"，不再另发一个 finished——免得两套信号还得对齐。
/// 也不要跨线程去问对象"你现在什么状态"（对象可能已经析构），只认信号。
///
/// 自身不碰任何 UI 对象，只产数据；结果仍然分批通过信号发出。
class DIRSCANCORE_EXPORT ScanWorker : public QObject
{
    Q_OBJECT

public:
    /// @param dir         要扫描的根目录（先用 validateDirectory() 校验过）
    /// @param threadCount 扫描线程数，<= 0 表示用 defaultThreadCount()（CPU 核心数）
    explicit ScanWorker(const QString &dir, int threadCount = 0, QObject *parent = nullptr);

    /// 校验路径是否是一个可读的文件夹（先只考虑 Windows）。
    /// @param error 失败时写入给用户看的错误描述
    static bool validateDirectory(const QString &dir, QString *error = nullptr);

    /// 默认线程数，同时也是界面下拉框的上限：CPU 核心数（探测不到时按 1）。
    /// 目录遍历主要是 IO 等待，线程数超过核心数没有意义，所以不再单独提供
    /// maxThreadCount()——"有多少可选"和"默认选哪个"是同一个数。
    static int defaultThreadCount();

public slots:
    /// 阻塞执行：启动所有扫描线程并等待它们结束（因此要放在工作线程里调用）。
    /// 只能调用一次。状态已经不是 Ready 时直接返回：其中"停止请求早于 start()"
    /// 是合法路径（终态在 requestStop() 里已经发过，这里不起线程），其余都是
    /// 重复 start() 的误用，返回同样安全（一次性对象，状态不重置）。
    void start();

    /// 请求停止。线程安全，可随时从别的线程调用。
    ///
    /// 状态还是 Ready 时（线程从没起过）直接落终态 Stopped，中间不经过 Stopping——
    /// 那个状态的含义是"线程在收尾"，没线程时它只是个假状态。
    /// Ready 这条路径上终态信号是在调用方线程里同步发出的（界面里 requestStop()
    /// 那条连接是直连），所以槽里不能直接 delete 本对象，要用 deleteLater。
    void requestStop();

signals:
    /// 状态发生迁移（Ready → Scanning → Stopping → Completed/Stopped；
    /// 或"停止早于 start()"时直接 Ready → Stopped）。
    /// 连接方式由 Qt 自动处理：本对象在工作线程，界面在 GUI 线程，走 queued。
    /// 例外是 Ready → Stopped 这条——它在 requestStop() 的调用方线程里发出，
    /// 从界面调用时是直连，所以槽里不能直接 delete 本对象。
    /// 终态同时也是"扫完了"的通知：结果条数以之前 entriesFound 累计的为准
    /// （它们一定都在终态之前发出，见 start() 里的注释）。
    void stateChanged(ScanState state);

    /// 每收集到一批结果就发一次（并非每个文件一次，避免界面被信号淹没）
    void entriesFound(const FileEntryList &entries);

private:
    /// 扫描线程的主循环：反复"领目录 → 遍历 → 交还"，直到没有活可干或被要求停止。
    void workerLoop();

    /// 是否已经有人请求停止（Stopping / Stopped 都算）。
    /// 这就是过去那个独立的 m_stop 布尔量：状态本身就是停止标志，
    /// 不再维护第二份，免得两者不一致。
    ///
    /// **要求调用方已持有 m_queueMutex**（所以带 Locked）：状态是普通枚举，读写一律
    /// 在锁里。这个后缀不是装饰——在已经持锁的地方（cv 谓词）再锁一次就是自锁死
    /// （std::mutex 非递归），所以锁外的调用点（遍历循环）自己开作用域加锁，
    /// 而不是让这个函数内部再包一层。
    bool stopRequestedLocked() const;

    /// 状态迁移的唯一入口。合不合法查 scanworker.cpp 里的 kAllowed 表
    /// （行 = 当前状态，列 = 目标状态，只有打勾的格子能迁）：
    ///   - 同一状态不重复迁移（对角线全空，不重复发信号）；
    ///   - 终态（Completed / Stopped）不再变化（最后两行全空）；
    ///   - 只有 Ready 能进 Scanning（Scanning 那一列只有 Ready 行打勾），
    ///     start() 因此可以只靠返回值判断"该不该开工"；
    ///   - 只有 Scanning 能进 Stopping（Stopping 那一列只有 Scanning 行打勾），
    ///     于是 Stopping 恒等于"线程已经起了、正在收尾"；
    ///   - Ready 直接进 Stopped：停止早于 start()，没有线程可停，也没有"收尾"阶段。
    ///   - "停止"和"扫完"撞在一起时不会把状态卡住：start() 收尾要落哪个终态
    ///     是先读状态再迁移的，规则本身不需要额外开口子。
    /// 表里没打勾的调用一律静默忽略——重复 requestStop()、终态之后再来一脚，
    /// 都是正常路径，不该断言也不该发信号。
    ///
    /// **要求调用方已持有 m_queueMutex**（同 stopRequestedLocked()，所以带 Locked）。
    /// 迁移和广播必须在同一段临界区里完成，两个原因（细节见 m_queueMutex 声明处）：
    ///   - 信号顺序要跟状态顺序一致，否则界面会收到倒退的状态
    ///     （Stopping 之后又收到 Scanning；Stopped 之后又收到 Stopping，卡在"停止中"）；
    ///   - 扫描线程的 cv 等待谓词读 m_state，写入不同锁会丢唤醒。
    ///
    /// 迁移成功就地广播 stateChanged，调用方不用（也不该）再自己 emit；
    /// 返回是否真的迁移了（被表挡掉返回 false 且不发信号），调用点据此区分
    /// "迁过去了"和"本来就该静默忽略"。不想管返回值时直接忽略即可。
    /// 锁由调用方加是有意的：几个调用点各自持有锁时还想做别的事（判一次性、
    /// 定终态），包一层反而会把"读状态"和"迁移"拆成两次拿锁。
    bool advanceToLocked(ScanState to);

    const int m_threadCount;  ///< 扫描线程数，构造时定死；传 <= 0 时取 defaultThreadCount()

    /// 一把锁管两件事：目录队列 / m_busyWorkers（与 m_queueCv 配对），
    /// 以及"改状态 + 发 stateChanged"。
    ///
    /// 状态也归它管不是因为省一把锁，而是必须：扫描线程的 m_queueCv 等待谓词读
    /// m_state，写 m_state 要是不同锁，requestStop() 的 notify_all() 就可能
    /// 落进"谓词判完、还没挂上 cv"的窗口里丢掉，线程睡死、start() 卡在 join()。
    /// 顺带也就把信号顺序钉住了：谁先改状态，谁的信号先发出去。
    /// 代价是 emit 在持锁状态下发出，直连的槽（界面线程里 requestStop() 那条）
    /// 是同步执行的，里面不能再回调 worker 的加锁方法，否则自锁。
    std::mutex m_queueMutex;
    /// 目录队列变空/有新目录/请求停止时唤醒扫描线程，配合 m_queueMutex 使用。
    std::condition_variable m_queueCv;
    std::deque<QString> m_dirQueue;  ///< 待扫描目录，所有扫描线程共享
    int m_busyWorkers = 0;           ///< 正在遍历目录的线程数

    /// 生命周期状态。三重身份：界面的通知源、扫描线程的停止标志、
    /// start() 的一次性判据（不是 Ready 就意味着 start() 该直接返回）。
    /// 注意 "Stopped 且没起过线程" 也是一次性判据的一部分：停止早于 start() 时
    /// 状态直接落到 Stopped，start() 照样不能再开工。
    ///
    /// 普通枚举，不是 atomic：所有读写都在 m_queueMutex 里，连遍历循环里那处
    /// 逐条查停止也是自己开作用域加锁查的（见 workerLoop），没有任何锁外读，
    /// 也就不需要原子量和内存序。
    ScanState m_state = ScanState::Ready;
};
