#pragma once

#include <DirScanCore/dirscancore_global.h>
#include <DirScanCore/scantypes.h>

#include <QObject>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>

/// 多线程目录扫描器（一次性对象）。
///
/// 一个待扫描目录队列 + N 个扫描线程：
///   - 线程从队列取一个目录，用 QDirListing 逐条目遍历（非递归）；
///   - 遇到子目录就放回队列，交给空闲线程并行处理；
///   - 队列空且没有线程在干活 = 全部扫完。
///
/// 一次扫描 = 一个对象：扫描参数在构造时绑定，start() 只能调用一次，
/// 发完 finished 就可以删掉。要再扫一次就 new 一个新对象——队列、计数、
/// 停止标志这些状态没有"回到初始值"的逻辑，复用只会把上次的残留带进来。
///
/// 自身不碰任何 UI 对象，只产数据；结果仍然分批通过信号发出。
class DIRSCANCORE_EXPORT ScanWorker : public QObject
{
    Q_OBJECT

public:
    /// @param dir         要扫描的根目录（先用 validateDirectory() 校验过）
    /// @param threadCount 扫描线程数，<= 0 表示用 defaultThreadCount()
    explicit ScanWorker(const QString &dir, int threadCount = 0, QObject *parent = nullptr);
    ~ScanWorker() override;

    /// 校验路径是否是一个可读的文件夹（先只考虑 Windows）。
    /// @param error 失败时写入给用户看的错误描述
    static bool validateDirectory(const QString &dir, QString *error = nullptr);

    /// 可选的线程数上限（给界面上的下拉框用）。
    static int maxThreadCount();
    /// 默认线程数：CPU 核心数，夹在 [1, maxThreadCount()]。
    static int defaultThreadCount();

public slots:
    /// 阻塞执行：启动所有扫描线程并等待它们结束（因此要放在工作线程里调用）。
    /// 只能调用一次，第二次调用会直接返回（一次性对象，状态不重置）。
    void start();

    /// 线程安全，可随时从别的线程调用。
    void requestStop();

signals:
    /// 每收集到一批结果就发一次（并非每个文件一次，避免界面被信号淹没）
    void entriesFound(const FileEntryList &entries);
    void finished(qint64 filesScanned, bool stopped);

private:
    /// 扫描线程的主循环：反复"领目录 → 遍历 → 交还"，直到没有活可干或被要求停止。
    void workerLoop();

    const int m_threadCount;  ///< 构造函数里夹到 [1, maxThreadCount()] 的线程数

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<QString> m_dirQueue;  ///< 待扫描目录，所有扫描线程共享
    int m_busyWorkers = 0;           ///< 正在遍历目录的线程数

    bool m_started = false;          ///< start() 只许跑一次
    std::atomic_bool m_stop{false};
    std::atomic<qint64> m_scanned{0};
};
