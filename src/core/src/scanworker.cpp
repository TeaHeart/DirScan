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
    m_stop.store(true, std::memory_order_relaxed);
    m_cv.notify_all();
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

void ScanWorker::start()
{
    // 一次性对象：队列、计数、停止标志都在构造时就位，这里不做重置。
    // 误调第二次（比如事件循环重入）不能真的再起一批线程，直接返回更安全。
    Q_ASSERT_X(!m_started, "ScanWorker::start", "ScanWorker 是一次性对象，不能重复 start()");
    if (m_started)
        return;
    m_started = true;

    std::vector<std::thread> threads;
    threads.reserve(m_threadCount);
    for (int i = 0; i < m_threadCount; ++i)
        threads.emplace_back([this] { workerLoop(); });
    for (auto &thread : threads)
        thread.join();

    emit finished(m_scanned.load(std::memory_order_relaxed),
                  m_stop.load(std::memory_order_relaxed));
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
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] {
                return m_stop.load(std::memory_order_relaxed)
                       || !m_dirQueue.empty()
                       || m_busyWorkers == 0;
            });

            if (m_stop.load(std::memory_order_relaxed))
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
        // 失败原因，并把错误累计后经 finished 一并上报给界面。
        // 详见 docs/dev/01-scan-error-handling.md。
        std::deque<QString> subDirs;
        for (const auto &entry : QDirListing(dir)) {
            if (m_stop.load(std::memory_order_relaxed))
                break;

            if (entry.isDir()) {
                subDirs.push_back(entry.filePath());
                continue;
            }
            if (!entry.isFile())
                continue;

            batch.append(FileEntry{entry.filePath(), static_cast<qint64>(entry.size())});
            m_scanned.fetch_add(1, std::memory_order_relaxed);

            if (batch.size() >= kFlushCount || flushTimer.elapsed() >= kFlushMs)
                flush();
        }

        // ---- 交还工作额度，顺便把子目录交给别人 ----
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_busyWorkers;
            for (auto &sub : subDirs)
                m_dirQueue.push_back(std::move(sub));
        }
        m_cv.notify_all();  // 可能是"有新目录了"，也可能是"我干完了，看看是不是该收尾"
    }

    flush();  // 停止时把已经扫到、还没发出去的那批也发出去
}

void ScanWorker::requestStop()
{
    m_stop.store(true, std::memory_order_relaxed);
    m_cv.notify_all();  // 唤醒还阻塞在队列上的线程
}
