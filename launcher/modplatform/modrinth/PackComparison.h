#pragma once

#include "ModrinthPackManifest.h"
#include <atomic>

namespace Modrinth {

enum class Decision { Unchanged, AlreadyMatches, KeepLocal, TakeIncoming, Conflict, Review };

struct Change
{
    File base;
    File local;
    File incoming;
    Decision decision;
    bool preserveToggle;
};

struct Comparison
{
    PackManifest base;
    PackManifest local;
    PackManifest incoming;
    QList<Change> changes;
};

QList<Change> compareFiles(const PackManifest &base, const PackManifest &local, const PackManifest &incoming);
Decision decide(const QString &base, const QString &local, const QString &incoming);
Comparison comparePacks(const QDir &instance, const QDir &game, const QMap<QString, QString> &components,
                        const QString &original, const QString &update, const QDir &extracted,
                        const std::atomic_bool *stopped = nullptr);
}
