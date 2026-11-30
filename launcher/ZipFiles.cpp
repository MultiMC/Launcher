/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#include "ZipFiles.h"

#include <quazip.h>
#include <quazipfile.h>
#include <quazipnewinfo.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace
{
bool openForWriting(QuaZip *zip)
{
    if (!zip)
    {
        return false;
    }
    const auto mode = zip->getMode();
    return mode == QuaZip::mdCreate || mode == QuaZip::mdAppend || mode == QuaZip::mdAdd;
}
}

bool ZipFiles::copyData(QIODevice &from, QIODevice &to)
{
    char buffer[4096];
    while (!from.atEnd())
    {
        const qint64 got = from.read(buffer, sizeof(buffer));
        if (got <= 0)
        {
            return false;
        }
        if (to.write(buffer, got) != got)
        {
            return false;
        }
    }
    return true;
}

bool ZipFiles::removeFiles(const QStringList &files)
{
    bool allRemoved = true;
    for (const auto &file : files)
    {
        if (!QFile::remove(file))
        {
            allRemoved = false;
        }
    }
    return allRemoved;
}

bool ZipFiles::compressFile(QuaZip *zip, const QString &filePath, const QString &nameInZip)
{
    if (!openForWriting(zip))
    {
        return false;
    }
    QFile source(filePath);
    if (!source.open(QIODevice::ReadOnly))
    {
        return false;
    }
    // the entry takes its time and permissions from the file
    QuaZipFile entry(zip);
    if (!entry.open(QIODevice::WriteOnly, QuaZipNewInfo(nameInZip, source.fileName())))
    {
        return false;
    }
    if (!copyData(source, entry) || entry.getZipError() != ZIP_OK)
    {
        return false;
    }
    entry.close();
    return entry.getZipError() == ZIP_OK;
}

bool ZipFiles::compressSubDir(QuaZip *zip, const QString &dir, const QString &baseDir, QSet<QString> &added,
                              const QString &prefix, const FilterFunction &filter)
{
    if (!openForWriting(zip))
    {
        return false;
    }
    const QDir directory(dir);
    if (!directory.exists())
    {
        return false;
    }
    const QDir base(baseDir);
    const QString inArchive = prefix.isEmpty() ? QString() : prefix + '/';

    // the folder's own entry: stored, with nothing in it
    if (dir != baseDir)
    {
        const QString relative = base.relativeFilePath(dir);
        if (!filter || !filter(relative))
        {
            QuaZipFile entry(zip);
            if (!entry.open(QIODevice::WriteOnly, QuaZipNewInfo(inArchive + relative + '/', dir), nullptr, 0, 0))
            {
                return false;
            }
            entry.close();
        }
    }

    // subfolders first
    for (const auto &info : directory.entryInfoList(QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Hidden))
    {
        if (!info.isDir())
        {
            continue;
        }
        if (!compressSubDir(zip, info.absoluteFilePath(), baseDir, added, prefix, filter))
        {
            return false;
        }
    }

    // then the files
    for (const auto &info : directory.entryInfoList(QDir::Files | QDir::Hidden))
    {
        if (!info.isFile())
        {
            continue;
        }
        // never the archive that is being written
        if (info.absoluteFilePath() == zip->getZipName())
        {
            continue;
        }
        const QString relative = base.relativeFilePath(info.absoluteFilePath());
        if (filter && filter(relative))
        {
            continue;
        }
        const QString nameInZip = inArchive + relative;
        added.insert(nameInZip);
        if (!compressFile(zip, info.absoluteFilePath(), nameInZip))
        {
            return false;
        }
    }
    return true;
}

bool ZipFiles::compressDir(const QString &zipPath, const QString &dir, const QString &prefix, const FilterFunction &filter)
{
    QDir().mkpath(QFileInfo(zipPath).absolutePath());
    QuaZip zip(zipPath);
    if (!zip.open(QuaZip::mdCreate))
    {
        QFile::remove(zipPath);
        return false;
    }
    QSet<QString> added;
    if (!compressSubDir(&zip, dir, dir, added, prefix, filter))
    {
        QFile::remove(zipPath);
        return false;
    }
    zip.close();
    if (zip.getZipError() != ZIP_OK)
    {
        QFile::remove(zipPath);
        return false;
    }
    return true;
}

bool ZipFiles::extractFile(QuaZip *zip, const QString &nameInZip, const QString &target)
{
    if (!zip || zip->getMode() != QuaZip::mdUnzip)
    {
        return false;
    }
    if (!nameInZip.isEmpty())
    {
        zip->setCurrentFile(nameInZip);
    }
    QuaZipFile entry(zip);
    if (!entry.open(QIODevice::ReadOnly) || entry.getZipError() != UNZ_OK)
    {
        return false;
    }

    // a folder: only created
    const bool isFolder = target.endsWith('/');
    if (!QDir().mkpath(isFolder ? target : QFileInfo(target).absolutePath()))
    {
        return false;
    }
    if (isFolder && QFileInfo(target).isDir())
    {
        return true;
    }

    // a file: written whole, or not left behind
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly))
    {
        return false;
    }
    const bool copied = copyData(entry, out) && entry.getZipError() == UNZ_OK;
    out.close();
    if (copied)
    {
        entry.close();
    }
    if (!copied || entry.getZipError() != UNZ_OK)
    {
        QFile::remove(target);
        return false;
    }
    return true;
}
