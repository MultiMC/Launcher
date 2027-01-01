#pragma once
#include <QRunnable>
#include <QDebug>
#include <QImage>
#include <QObject>
#include "Mod.h"
#include "ModDetails.h"

class LocalModParseTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    struct Result {
        QString id;
        std::shared_ptr<ModDetails> details;
        QImage icon;
    };
    using ResultPtr = std::shared_ptr<Result>;
    ResultPtr result() const {
        return m_result;
    }

    LocalModParseTask(int token, Mod::ModType type, const QFileInfo & modFile, bool loadIcon = false);
    void run();

signals:
    void finished(int token);

private:
    void processAsZip();
    void processAsFolder();
    void processAsLitemod();

private:
    int m_token;
    Mod::ModType m_type;
    QFileInfo m_modFile;
    bool m_loadIcon;
    ResultPtr m_result;
};
