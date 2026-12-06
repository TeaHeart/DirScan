#include "scanworker.h"

#include <QDir>
#include <QDirListing>   // Qt 6.8 新增，惰性迭代，对大目录友好
#include <QElapsedTimer>
#include <QFileInfo>

namespace {
constexpr int    kFlushCount = 128;  // 攒够多少条就刷新到表格
constexpr qint64 kFlushMs    = 50;   // 或者距上次刷新超过多少毫秒
} // namespace

ScanWorker::ScanWorker(QObject *parent)
    : QObject(parent)
{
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

void ScanWorker::start(const QString &dir)
{
    m_stop.store(false, std::memory_order_relaxed);

    FileEntryList batch;
    batch.reserve(kFlushCount);

    QElapsedTimer flushTimer;
    flushTimer.start();

    qint64 scanned = 0;

    // 攒批刷新：界面看起来仍是"扫到一个显示一个"，但不会被几万次信号拖垮
    const auto flush = [this, &batch, &flushTimer]() {
        if (batch.isEmpty())
            return;
        emit entriesFound(batch);
        batch.clear();
        flushTimer.restart();
    };

    const auto shouldFlush = [this, &batch, &flushTimer]() {
        return m_stop.load(std::memory_order_relaxed)
               || batch.size() >= kFlushCount
               || flushTimer.elapsed() >= kFlushMs;
    };

    for (const auto &entry : QDirListing(dir, QDirListing::IteratorFlag::Recursive)) {
        if (m_stop.load(std::memory_order_relaxed))
            break;
        if (!entry.isFile())
            continue;

        batch.append(FileEntry{entry.filePath(), entry.size()});
        ++scanned;

        if (shouldFlush())
            flush();
    }

    flush();

    emit finished(scanned, m_stop.load(std::memory_order_relaxed));
}

void ScanWorker::requestStop()
{
    m_stop.store(true, std::memory_order_relaxed);
}
