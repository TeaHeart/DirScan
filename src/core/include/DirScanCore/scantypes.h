#pragma once

#include <QString>
#include <QVector>
#include <QMetaType>

/// 扫描结果中的一条文件记录（只保留表格需要的字段）
struct FileEntry
{
    QString path;      ///< 文件全路径
    qint64 size = 0;   ///< 文件大小（字节）
};

using FileEntryList = QVector<FileEntry>;

Q_DECLARE_METATYPE(FileEntry)
Q_DECLARE_METATYPE(FileEntryList)

/// 扫描器的生命周期状态。由 ScanWorker 单向广播出去（stateChanged），界面只消费。
///
///   Ready ──start()──> Scanning ──扫完──> Completed
///     │                   │
///     │                   └──requestStop()──> Stopping ──线程退出──> Stopped
///     └──requestStop()──> Stopped
///
/// 一条路径，走到终态（Completed / Stopped）就不再变化；
/// 所以"结束原因"也由状态表达，不需要另外传一个 stopped 布尔量。
///
/// 那两条"停止"路径的差别就是"有没有东西可停"：
///   - 线程已经起了 → Scanning → Stopping：还得收尾，线程退出前可能还会吐出最后几批结果；
///   - 线程还没起（requestStop() 早于 start()）→ 直接 Stopping 的下一个状态 Stopped：
///     没有线程可等，中间那个 Stopping（含义是"线程在收尾"）是个假状态，不经过它；
///     之后再调 start() 也直接返回，不会再开工。
///
/// Stopping 之后只会落 Stopped，不会落 Completed：哪怕停止请求正好落在最后一批
/// 目录扫完的瞬间、这一轮其实已经扫完了，也照样按"已停止"报——"点过停止就报已停止"
/// 是唯一规则。要区分"真被打断"和"停止来晚了一步"，扫描器得额外跟踪有没有目录被
/// 放弃，收益不值这个复杂度。
enum class ScanState {
    Ready,      ///< 就绪：对象已构造，扫描还没开始
    Scanning,   ///< 扫描中：扫描线程正在跑
    Stopping,   ///< 停止中：已收到停止请求，线程在收尾（还会吐出最后几批结果）
    Completed,  ///< 终态：所有目录都扫完了
    Stopped     ///< 终态：因为停止请求提前结束
};

Q_DECLARE_METATYPE(ScanState)

/// 把上面这些类型注册进 Qt 的元类型系统。
///
/// 这是 ScanWorker 的契约的一部分：entriesFound / stateChanged 都是跨线程的 queued
/// 连接，参数类型没注册过的话连接会在运行期静默失效——信号发出去，槽不执行，没有
/// 任何报错、也没有断言。这种事不该由每个使用方各自去记（之前就是散在 GUI 的构造
/// 函数里，别的使用方只会踩坑），所以由内核提供一个入口。
///
/// 幂等，多线程同时调也安全；在开始用 ScanWorker 之前调一次即可。
inline void registerDirScanMetaTypes()
{
    qRegisterMetaType<FileEntry>("FileEntry");
    qRegisterMetaType<FileEntryList>("FileEntryList");
    qRegisterMetaType<ScanState>("ScanState");
}
