#pragma once

#include "scantypes.h"

#include <QObject>
#include <QString>

#include <atomic>

/// 在工作线程中遍历目录，把结果分批通过信号发出去。
/// 自身不碰任何 UI 对象，只产数据。
class ScanWorker : public QObject
{
    Q_OBJECT

public:
    explicit ScanWorker(QObject *parent = nullptr);

    /// 校验路径是否是一个可读的文件夹（跨平台）。
    /// @param error 失败时写入给用户看的错误描述
    static bool validateDirectory(const QString &dir, QString *error = nullptr);

public slots:
    void start(const QString &dir);
    void requestStop();

signals:
    /// 每收集到一批结果就发一次（并非每个文件一次，避免界面被信号淹没）
    void entriesFound(const FileEntryList &entries);
    void finished(qint64 filesScanned, bool stopped);

private:
    std::atomic_bool m_stop{false};
};
