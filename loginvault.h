#pragma once
#include <QString>

struct SavedLogin {
    QString user;
    QString token;
};

class LoginVault {
public:
    explicit LoginVault(const QString& directory = {});
    SavedLogin load(const QString& endpoint) const;
    bool save(const QString& endpoint, const SavedLogin& login) const;
    void clear(const QString& endpoint, const QString& expectedToken = {}) const;
    QString filePath(const QString& endpoint) const;
private:
    QString directory;
};
