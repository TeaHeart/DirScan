#include <DirScanCore/scanworker.h>

#include <QDir>
#include <QDirListing>   // Qt 6.8 新增，惰性迭代，对大文件夹友好
#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr int    kFlushCount = 128;  // 攒够多少条就刷新到表格
constexpr qint64 kFlushMs    = 50;   // 或者距上次刷新超过多少毫秒
constexpr int    kMaxThreads = 16;   // 线程数上限，目录再多也别开太多去抢锁

// ---- 状态迁移表：行 = 当前状态，列 = 目标状态，只有打勾的格子能迁移 ----
//
// 写成表而不是一串 if，是因为"哪些组合合法"就是这个状态机的全部内容：表一眼能看
// 出全貌，也不会像原来那三条 if 那样只挡了"进入 Scanning"，其余组合（Stopping →
// Ready、Ready → Completed 之类）实际放行、靠调用点自律。
//
// 没打勾的格子全部静默忽略，不报错也不发信号——这是正常路径：重复
// requestStop()、终态之后又来一脚、析构兜底时对象早就停了，都落在这些格子里。
//
// 行序必须跟 ScanState 的声明顺序一致（下面的 static_assert 钉着）。
constexpr int  kStateCount = 5;
constexpr bool kAllowed[kStateCount][kStateCount] = {
    //   from \ to   Ready  Scanning  Stopping  Completed  Stopped
    /* Ready     */ {false, true,     true,     false,     false},
    /* Scanning  */ {false, false,    true,     true,      false},
    /* Stopping  */ {false, false,    false,    false,     true },
    /* Completed */ {false, false,    false,    false,     false},
    /* Stopped   */ {false, false,    false,    false,     false},
};

// 表的行列只要跟枚举错开一位，运行期就变成"该迁移的被挡掉"，所以把首尾钉死。
static_assert(static_cast<int>(ScanState::Ready) == 0, "迁移表的行序必须跟 ScanState 一致");
static_assert(static_cast<int>(ScanState::Stopped) == kStateCount - 1,
              "迁移表的行序必须跟 ScanState 一致：加了新状态就得同步加行列");

bool transitionAllowed(ScanState from, ScanState to)
{
    const int f = static_cast<int>(from);
    const int t = static_cast<int>(to);
    if (f < 0 || f >= kStateCount || t < 0 || t >= kStateCount)
        return false;  // 枚举里塞了没登记的值：一律当不允许，不在这里崩
    return kAllowed[f][t];
}
} // namespace

int ScanWorker::maxThreadCount()
{
    return kMaxThreads;
}

int ScanWorker::defaultThreadCount()
{
    // 目录遍历主要是 IO 等待，线程数取 CPU 核心数即可
    return std::clamp(QThread::idealThreadCount(), 1, kMaxThreads);
}

ScanWorker::ScanWorker(const QString &dir, int threadCount, QObject *parent)
    : QObject(parent)
    , m_threadCount(threadCount > 0 ? std::clamp(threadCount, 1, kMaxThreads)
                                    : defaultThreadCount())
{
    // 一次扫描的初始状态在这里一次性摆好，start() 里不再有任何"重置"。
    m_dirQueue.push_back(dir);
}

ScanWorker::~ScanWorker()
{
    // 一次性对象：正常路径下 start() 已经把线程全部 join 过，析构时不该还有活线程。
    // 这里只是兜底，避免万一有人在扫描中途删掉对象，线程还挂在条件变量上等队列。
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        // 走同一个迁移入口，但刻意不发 stateChanged：对象正在析构，没人该再收信号。
        advanceToLocked(ScanState::Stopping, /*notify=*/false);
    }
    m_queueCv.notify_all();
}

bool ScanWorker::stopRequestedLocked() const
{
    return m_state == ScanState::Stopping || m_state == ScanState::Stopped;
}

bool ScanWorker::validateDirectory(const QString &dir, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    const QString path = dir.trimmed();
    if (path.isEmpty())
        return fail(tr("请先选择要扫描的文件夹。"));

    const QFileInfo info(path);
    if (!info.exists())
        return fail(tr("路径不存在：%1").arg(QDir::toNativeSeparators(path)));
    if (!info.isDir())
        return fail(tr("这不是一个文件夹：%1").arg(QDir::toNativeSeparators(path)));
    if (!info.isReadable())
        return fail(tr("没有读取权限：%1").arg(QDir::toNativeSeparators(path)));

    return true;
}

void ScanWorker::advanceToLocked(ScanState to, bool notify)
{
    // 调用方已经把 m_queueMutex 拿住了——而且必须是扫描线程等待谓词用的那把锁：
    //   1) 谁先改状态，谁的信号就先发出去（否则界面会收到倒退的状态）；
    //   2) 迁移与谓词读的 m_state 同锁，notify_all() 才不可能落进"判完谓词、
    //      还没挂上 cv"的窗口里丢掉。
    // 锁内只有一次普通读写，因此 m_state 不需要 atomic，也没有什么内存序可讲。
    //
    // 能不能迁移只查 kAllowed 那张表：同一状态不重复迁移（对角线）、终态不再变化
    // （最后两行全空）、只有 Ready 能进 Scanning（Scanning 列只有第一行打勾）
    // 都在表里，不再是三条各管一段的 if。
    if (!transitionAllowed(m_state, to))
        return;

    m_state = to;

    if (notify)
        emit stateChanged(to);
}

void ScanWorker::start()
{
    // 一次性对象：目录队列、状态都在构造时就位，这里不做重置。
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);

        // 状态越过 Ready 就意味着 start() 已经跑过了：误调第二次（比如事件循环
        // 重入）不能真的再起一批线程，直接返回更安全。
        // Stopping 例外——那是"停止早于 start()"，线程还是得起（起来就会立刻退出），
        // 否则状态会永远卡在 Stopping 上。
        if (m_state != ScanState::Ready && m_state != ScanState::Stopping) {
            Q_ASSERT_X(false, "ScanWorker::start", "ScanWorker 是一次性对象，不能重复 start()");
            return;
        }

        // 正常路径 Ready → Scanning；如果界面抢在这之前点了停止，状态已经是
        // Stopping，advanceToLocked() 会拒绝倒回 Scanning。
        advanceToLocked(ScanState::Scanning);
    }

    std::vector<std::thread> threads;
    threads.reserve(m_threadCount);
    for (int i = 0; i < m_threadCount; ++i)
        threads.emplace_back([this] { workerLoop(); });
    for (auto &thread : threads)
        thread.join();

    // 收尾：线程都回来了，这一轮结束了。终态就是对外唯一的"结束"通知：此时所有
    // entriesFound 都已经发出去了（每个线程退出前都会 flush 一次），界面按批次
    // 累计出来的条数就是总数。
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);

        // 状态还停在 Stopping 说明停止请求确实生效了，否则就是把目录扫完了。
        // Stopping 一律落 Stopped：停下来时哪怕这一轮其实已经扫完了，也照样按
        // "已停止"报（规则见 ScanState 的说明）。读状态和迁移在同一个锁作用域里，
        // 所以 requestStop() 不可能插进两者之间——过去分成"锁外读、锁内迁"两步时，
        // 那个窗口会把 Stopping 改写成 Completed，用户点了停止却看到"扫描完成"。
        advanceToLocked(m_state == ScanState::Stopping ? ScanState::Stopped : ScanState::Completed);
    }
}

void ScanWorker::workerLoop()
{
    // 每个线程自己攒批、自己发信号。emit 跨线程到 GUI 线程，Qt 会自动走 queued 连接。
    FileEntryList batch;
    batch.reserve(kFlushCount);

    QElapsedTimer flushTimer;
    flushTimer.start();

    const auto flush = [this, &batch, &flushTimer]() {
        if (batch.isEmpty())
            return;
        emit entriesFound(batch);
        batch.clear();
        flushTimer.restart();
    };

    for (;;) {
        // ---- 领一个目录 ----
        QString dir;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this] {
                return stopRequestedLocked()
                       || !m_dirQueue.empty()
                       || m_busyWorkers == 0;
            });

            if (stopRequestedLocked())
                break;
            if (m_dirQueue.empty())
                break;  // 队列空 + 没有线程在干活 = 全部扫完

            dir = m_dirQueue.front();
            m_dirQueue.pop_front();
            ++m_busyWorkers;
        }

        // ---- 遍历这一个目录（非递归，子目录投回队列）----
        //
        // 这里没有 try/catch：QDirListing（Qt 6.8）不抛异常，迭代失败只是让
        // const_iterator 立即 atEnd()，所以 catch(...) 是永远不会执行的死代码。
        //
        // 后果是注意不到的：目录打不开（拒绝访问、路径过长、坏链接等）时迭代 0 次，
        // 与一个真正的空目录表现完全一致，失败被静默吞掉，最终依旧报"扫描完成"。
        //
        // TODO(扫描错误): 改成带 std::error_code 的枚举（std::filesystem）来拿到
        // 失败原因，并把错误累计后上报给界面（终态信号要带上统计量，或者单开一个
        // 收尾信号）。详见 docs/dev/01-scan-error-handling.md。
        std::deque<QString> subDirs;
        for (const auto &entry : QDirListing(dir)) {
            // 逐条查停止，每条目拿一次 m_queueMutex。看着像是在 16 个线程之间
            // 制造抢锁热点，实测不是：200 万文件 / 16 线程时整个进程也就 5 万条目
            // 每秒（条目成本被 NTFS 元数据读压在百微秒级），锁只被摸到这个量级，
            // 而单锁争用要百万次/秒才显形。试过"每 1 / 1024 / 4096 / 16384 个条目
            // 查一次"四种写法各跑两轮，耗时全落在 36~40s 的 run-to-run 噪声里，
            // 分辨不出差别。所以这里按"停止延迟最小"选：下一个条目就生效。
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                if (stopRequestedLocked())
                    break;
            }

            // ---- 符号链接一律跳过（不跟随）----
            //
            // QDirListing 默认不带 ResolveSymlinks，而 isDir() / isFile() 是按目标
            // 类型报的：指向目录的链接会被判成目录、投回队列，再被当成普通目录列出
            // 一遍。自引用的链接（ln -s . 自己、或指向祖先目录）于是让目录队列无限
            // 增长——内存涨、扫描永不结束、界面永远停在"正在扫描"。
            //
            // 代价是链接后面的真实文件扫不到。对"看看这个文件夹里有什么"这个用途，
            // 宁可漏掉也不要死循环；要跟就得自己维护 visited（canonical 路径）或
            // 加深度上限。
            //
            // 注意这不完备：Windows 的 junction 不一定被 Qt 报成符号链接（isSymLink()
            // 可能为 false），那种环这一行挡不住。
            if (entry.isSymLink())
                continue;

            if (entry.isDir()) {
                subDirs.push_back(entry.filePath());
                continue;
            }
            if (!entry.isFile())
                continue;

            batch.append(FileEntry{entry.filePath(), static_cast<qint64>(entry.size())});

            if (batch.size() >= kFlushCount || flushTimer.elapsed() >= kFlushMs)
                flush();
        }

        // ---- 交还工作额度，顺便把子目录交给别人 ----
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            --m_busyWorkers;
            for (auto &sub : subDirs)
                m_dirQueue.push_back(std::move(sub));
        }
        m_queueCv.notify_all();  // 可能是"有新目录了"，也可能是"我干完了，看看是不是该收尾"
    }

    flush();  // 停止时把已经扫到、还没发出去的那批也发出去
}

void ScanWorker::requestStop()
{
    {
        // 状态就是停止标志：写下去的那一刻，workerLoop 里加锁读到 Stopping 的线程
        // 就知道该收尾了。Ready 也可能命中：界面抢在 start() 真正跑起来之前就点了停止。
        std::lock_guard<std::mutex> lock(m_queueMutex);
        advanceToLocked(ScanState::Stopping);
    }

    // 唤醒放在锁外：状态是在 m_queueMutex 里写下去的，等待线程要么还没开始等
    // （会重新判谓词），要么已经挂在 cv 上，所以这里不会丢唤醒。
    m_queueCv.notify_all();  // 唤醒还阻塞在队列上的线程
}
