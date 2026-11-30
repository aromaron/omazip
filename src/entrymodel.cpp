#include "entrymodel.h"

int EntryModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant EntryModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const Archive::Entry &entry = m_entries.at(index.row());
    switch (role) {
    case PathRole:
        return entry.path;
    case NameRole:
        return entry.path.section('/', -1);
    case SizeRole:
        return entry.size;
    case IsDirRole:
        return entry.isDir;
    case MarkedRole:
        return m_marked.at(index.row());
    case DepthRole:
        return int(entry.path.count('/'));
    default:
        return {};
    }
}

QHash<int, QByteArray> EntryModel::roleNames() const {
    return {{PathRole, "path"},   {NameRole, "name"},     {SizeRole, "size"},
            {IsDirRole, "isDir"}, {MarkedRole, "marked"}, {DepthRole, "depth"}};
}

void EntryModel::setEntries(const QList<Archive::Entry> &entries) {
    const int before = markedCount();
    beginResetModel();
    m_entries = entries;
    m_marked = QList<bool>(entries.size(), false);
    endResetModel();
    emit countChanged();
    if (before != 0)
        emit markedCountChanged();
}

QStringList EntryModel::markedPaths() const {
    QStringList folders, paths;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_marked.at(i))
            continue;
        const QString &path = m_entries.at(i).path;
        bool inside = false;
        for (const QString &folder : folders)
            inside = inside || path.startsWith(folder + '/');
        if (inside)
            continue;
        paths << path;
        if (m_entries.at(i).isDir)
            folders << path;
    }
    return paths;
}

void EntryModel::toggle(int row) {
    if (row < 0 || row >= m_entries.size())
        return;
    m_marked[row] = !m_marked.at(row);
    const QModelIndex at = index(row);
    emit dataChanged(at, at, {MarkedRole});
    emit markedCountChanged();
}

void EntryModel::setAllMarked(bool marked) {
    if (m_entries.isEmpty())
        return;
    m_marked.fill(marked);
    emit dataChanged(index(0), index(int(m_entries.size()) - 1), {MarkedRole});
    emit markedCountChanged();
}

QString EntryModel::pathAt(int row) const {
    return row >= 0 && row < m_entries.size() ? m_entries.at(row).path : QString();
}
