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
///                        │
///                        └──requestStop()──> Stopping ──线程退出──> Stopped
///
/// 一个对象只走一条路径，走到终态（Completed / Stopped）就不再变化；
/// 所以"结束原因"也由状态表达，不需要另外传一个 stopped 布尔量。
///
/// 一处例外，来自"停止"早于 start()：
///   - requestStop() 早于 start() 真正跑起来 → Ready 直接进 Stopping，
///     线程起来后立刻退出，落 Stopped。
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
