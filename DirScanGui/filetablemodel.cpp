#include "filetablemodel.h"

#include <QDir>
#include <QLocale>

FileTableModel::FileTableModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

int FileTableModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

int FileTableModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant FileTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};

    const FileEntry &entry = m_entries.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
        if (index.column() == PathColumn)
            return QDir::toNativeSeparators(entry.path);
        if (index.column() == SizeColumn)
            return QLocale().formattedDataSize(entry.size);
        break;

    case Qt::TextAlignmentRole:
        if (index.column() == SizeColumn)
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        break;

    case Qt::ToolTipRole:
        if (index.column() == PathColumn)
            return QDir::toNativeSeparators(entry.path);
        break;

    case SortRole:
        if (index.column() == SizeColumn)
            return QVariant::fromValue(entry.size);
        return entry.path;

    default:
        break;
    }

    return {};
}

QVariant FileTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole)
        return {};

    if (orientation == Qt::Vertical)
        return section + 1;

    switch (section) {
    case PathColumn:
        return tr("文件路径");
    case SizeColumn:
        return tr("大小");
    default:
        break;
    }
    return {};
}

void FileTableModel::appendEntries(const FileEntryList &entries)
{
    if (entries.isEmpty())
        return;

    const int first = static_cast<int>(m_entries.size());
    const int last = first + static_cast<int>(entries.size()) - 1;

    beginInsertRows(QModelIndex(), first, last);
    m_entries.append(entries);
    endInsertRows();
}

void FileTableModel::clearAll()
{
    if (m_entries.isEmpty())
        return;

    beginResetModel();
    m_entries.clear();
    m_entries.shrink_to_fit();
    endResetModel();
}
