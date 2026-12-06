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
