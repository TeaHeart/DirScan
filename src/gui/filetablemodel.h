#pragma once

#include <DirScanCore/scantypes.h>

#include <QAbstractTableModel>

/// 只负责"把数据摆成两列表格"，不知道 UI、也不知道文件系统。
class FileTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        PathColumn = 0,
        SizeColumn = 1,
        ColumnCount = 2
    };

    explicit FileTableModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

public slots:
    void appendEntries(const FileEntryList &entries);
    void clearAll();

private:
    FileEntryList m_entries;
};
