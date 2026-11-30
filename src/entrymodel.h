#pragma once

#include <QAbstractListModel>
#include <QList>

#include "archive.h"

// The archive's entries as the window lists them, each with a mark the user
// toggles to pick what to extract.
class EntryModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int markedCount READ markedCount NOTIFY markedCountChanged)

public:
    enum Role { PathRole = Qt::UserRole + 1, NameRole, SizeRole, IsDirRole, MarkedRole, DepthRole };

    explicit EntryModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setEntries(const QList<Archive::Entry> &entries);
    const QList<Archive::Entry> &entries() const { return m_entries; }
    int markedCount() const { return int(m_marked.count(true)); }
    // The marked entries' paths, leaving out any inside a marked folder,
    // since extracting the folder brings them along.
    QStringList markedPaths() const;

    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void setAllMarked(bool marked);
    Q_INVOKABLE QString pathAt(int row) const;

signals:
    void countChanged();
    void markedCountChanged();

private:
    QList<Archive::Entry> m_entries;
    QList<bool> m_marked;
};
