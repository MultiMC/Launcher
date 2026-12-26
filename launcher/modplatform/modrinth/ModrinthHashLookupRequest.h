/*
 * Copyright 2023 arthomnix
 *
 * This source is subject to the Microsoft Public License (MS-PL).
 * Please see the COPYING.md file for more information.
 */

#pragma once

#include <QFileInfo>
#include <QJsonObject>
#include "net/NetAction.h"

namespace Modrinth
{

struct HashLookupData
{
    QFileInfo fileInfo;
    QString hash;
};

struct HashLookupResponseData
{
    QFileInfo fileInfo;
    bool found;
    QJsonObject fileJson;
    QString sha512;
    QString projectId;
    QString versionId;
    QString versionNumber;
};

class HashLookupRequest : public NetAction
{
public:
    using Ptr = shared_qobject_ptr<HashLookupRequest>;

    using Results = std::shared_ptr<QList<HashLookupResponseData>>;
    static QList<HashLookupResponseData> parse(const QList<HashLookupData> &files, const QJsonObject &versions);
    bool canAbort() override { return true; }
    bool abort() override;
    explicit HashLookupRequest(QList<HashLookupData> hashes, Results output);
    static Ptr make(QList<HashLookupData> hashes, Results output) {
        return Ptr(new HashLookupRequest(hashes, output));
    }

protected slots:
    void downloadProgress(qint64 bytesReceived, qint64 bytesTotal) override;
    void downloadError(QNetworkReply::NetworkError error) override;
    void downloadFinished() override;
    void downloadReadyRead() override {}

public slots:
    void startImpl() override;

private:
    QList<HashLookupData> m_hashes;
    Results m_output;
    bool m_aborted = false;
};

}