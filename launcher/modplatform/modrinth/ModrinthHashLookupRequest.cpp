/*
 * Copyright 2023 arthomnix
 *
 * This source is subject to the Microsoft Public License (MS-PL).
 * Please see the COPYING.md file for more information.
 */

#include <QJsonArray>
#include <QSet>
#include <QTimer>
#include <QJsonDocument>
#include "ModrinthHashLookupRequest.h"
#include "BuildConfig.h"
#include "Json.h"

namespace Modrinth
{

HashLookupRequest::HashLookupRequest(QList<HashLookupData> hashes, Results output) : NetAction(), m_hashes(hashes), m_output(output)
{
    m_url = "https://api.modrinth.com/v2/version_files";
    m_status = Job_NotStarted;
}

HashLookupRequest::Ptr HashLookupRequest::versions(const QList<HashLookupData> &hashes, const QJsonObject &filters,
                                                   std::shared_ptr<QJsonObject> output)
{
    auto request = make(hashes, nullptr);
    request->m_filters = filters;
    request->m_versions = output;
    if (!filters.isEmpty())
        request->m_url = "https://api.modrinth.com/v2/version_files/update";
    return request;
}

void HashLookupRequest::startImpl()
{
    m_aborted = false;
    m_status = Job_InProgress;

    QNetworkRequest request(m_url);
    request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT_UNCACHED);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    auto requestObject = m_filters;
    QSet<QString> hashes;

    for (const auto &data : m_hashes) {
        hashes.insert(data.hash);
    }

    requestObject.insert("hashes", QJsonArray::fromStringList(hashes.values()));
    requestObject.insert("algorithm", QJsonValue("sha512"));

    QNetworkReply *rep = m_network->post(request, QJsonDocument(requestObject).toJson());
    m_reply.reset(rep);
    connect(rep, &QNetworkReply::uploadProgress, this, &HashLookupRequest::downloadProgress);
    connect(rep, &QNetworkReply::finished, this, &HashLookupRequest::downloadFinished);
    QTimer::singleShot(30000, rep, &QNetworkReply::abort);
}

bool HashLookupRequest::abort()
{
    m_aborted = true;
    if (m_reply)
        m_reply->abort();
    return true;
}

void HashLookupRequest::downloadError(QNetworkReply::NetworkError error)
{
    m_network_error = error;
    m_status = m_aborted ? Job_Aborted : Job_Failed;
    if (m_aborted)
        emit aborted(m_index_within_job);
    else
        emit failed(m_index_within_job);
}

void HashLookupRequest::downloadProgress(qint64 bytesReceived, qint64 bytesTotal)
{
    m_total_progress = bytesTotal;
    m_progress = bytesReceived;
    emit netActionProgress(m_index_within_job, bytesReceived, bytesTotal);
}

QList<HashLookupResponseData> HashLookupRequest::parse(const QList<HashLookupData> &files, const QJsonObject &versions)
{
    QList<HashLookupResponseData> results;
    for (const auto &file : files) {
        HashLookupResponseData result{file.fileInfo, false, {}, file.hash, {}, {}, {}};
        if (versions.contains(file.hash)) {
            const auto version = Json::requireObject(versions, file.hash);
            for (const auto &item : Json::requireIsArrayOf<QJsonObject>(version, "files")) {
                auto hashes = Json::requireObject(item, "hashes");
                if (hashes.value("sha512").toString().compare(file.hash, Qt::CaseInsensitive) != 0)
                    continue;
                result.fileJson = item;
                result.projectId = Json::requireString(version, "project_id");
                result.versionId = Json::requireString(version, "id");
                result.versionNumber = Json::requireString(version, "version_number");
                result.found = true;
                break;
            }
        }
        results.append(result);
    }
    return results;
}

void HashLookupRequest::downloadFinished()
{
    auto reply = std::move(m_reply);
    if (reply->error() != QNetworkReply::NoError) {
        downloadError(reply->error());
        return;
    }
    try {
        auto root = Json::requireObject(Json::requireDocument(reply->readAll()));
        if (m_versions) {
            for (auto it = root.begin(); it != root.end(); ++it)
                m_versions->insert(it.key(), it.value());
        } else {
            *m_output += parse(m_hashes, root);
        }
        m_status = Job_Finished;
        emit succeeded(m_index_within_job);
    } catch (const Json::JsonException &e) {
        qWarning() << "Invalid Modrinth hash response:" << e.cause();
        m_status = Job_Failed;
        emit failed(m_index_within_job);
    }
}
}
