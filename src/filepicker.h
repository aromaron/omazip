#pragma once

#include <QObject>
#include <QUrl>

// Asks the user for an archive to open. The portal one is what the app uses;
// tests hand the backend a fake.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    virtual void openArchive() = 0;

signals:
    void openSelected(const QUrl &url);
    void failed(const QString &message);
};
