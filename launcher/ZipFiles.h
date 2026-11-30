/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#pragma once

#include <QSet>
#include <QString>

#include <functional>

class QIODevice;
class QuaZip;

/// Files and folders going into and out of zip archives, one at a time. MMCZip builds on this.
namespace ZipFiles
{
    /// Takes the path a file or folder would have in the archive, without the prefix, and
    /// returns true to leave it out.
    using FilterFunction = std::function<bool(const QString &)>;

    /// Copy everything left in one device to another. False when reading or writing fails.
    bool copyData(QIODevice &from, QIODevice &to);

    /// Delete the files. False if any of them could not be deleted; the rest still are.
    bool removeFiles(const QStringList &files);

    /**
     * Add a file to an archive that is open for writing, with the file's time and permissions.
     *
     * @param zip the archive
     * @param filePath the file on disk
     * @param nameInZip the path it gets in the archive
     */
    bool compressFile(QuaZip *zip, const QString &filePath, const QString &nameInZip);

    /**
     * Add a folder to an archive that is open for writing: the folder itself (unless it is the
     * base folder), then its subfolders, then its files, hidden ones included.
     *
     * A folder that the filter leaves out gets no entry of its own, but its contents are still
     * looked at, and each file is put to the filter on its own.
     *
     * @param zip the archive
     * @param dir the folder to add
     * @param baseDir the folder the paths in the archive are relative to
     * @param added gets the archive path of every file added
     * @param prefix a folder in the archive to put everything under; none if empty
     * @param filter what to leave out; nothing if empty
     */
    bool compressSubDir(QuaZip *zip, const QString &dir, const QString &baseDir, QSet<QString> &added,
                        const QString &prefix = QString(), const FilterFunction &filter = nullptr);

    /**
     * Make an archive of a folder's contents. The archive is removed again if anything fails.
     *
     * @param zipPath the archive to create; its folder is created if needed
     * @param dir the folder to pack
     * @param prefix a folder in the archive to put everything under; none if empty
     * @param filter what to leave out; nothing if empty
     */
    bool compressDir(const QString &zipPath, const QString &dir, const QString &prefix = QString(),
                     const FilterFunction &filter = nullptr);

    /**
     * Extract one entry of an archive that is open for reading.
     *
     * @param zip the archive
     * @param nameInZip the entry; the archive's current entry if empty
     * @param target where it goes. A target ending in '/' is a folder, and is created. Otherwise
     *               the file is written, with its folder created if needed; a file that could
     *               not be written whole is removed.
     */
    bool extractFile(QuaZip *zip, const QString &nameInZip, const QString &target);
}
