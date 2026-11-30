/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#pragma once

// The differences between the Qt versions MultiMC builds with (5.6 to 6.x) that have no
// form common to all of them. This is the only place that checks the Qt version: code
// elsewhere uses what is here, or an API that all the versions have.

#include <QtGlobal>
#include <QString>
#include <QByteArray>
#include <QJsonDocument>
#include <QList>
#include <QSet>
#include <QTextStream>
#include <QVariant>

namespace QtCompat
{

// Split behavior for QString::split(): the enum moved from QString to Qt in 5.14, and
// QString's was removed in 6.0.
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
const auto SkipEmptyParts = Qt::SkipEmptyParts;
#else
const auto SkipEmptyParts = QString::SkipEmptyParts;
#endif

// QList::toSet(), QSet::toList() and their kin were removed in 6.0; the range constructors
// that replace them came in 5.14.
template <typename Container>
QSet<typename Container::value_type> toSet(const Container &container)
{
    QSet<typename Container::value_type> out;
    out.reserve(container.size());
    for (const auto &item : container)
    {
        out.insert(item);
    }
    return out;
}
template <typename T>
QList<T> toList(const QSet<T> &set)
{
    QList<T> out;
    out.reserve(set.size());
    for (const auto &item : set)
    {
        out.append(item);
    }
    return out;
}

// Make a stream on a device or byte array read and write UTF-8. Qt 6 does by default, and
// has no codecs; Qt 5 uses the locale's codec unless told.
inline void setUtf8(QTextStream &stream)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    stream.setCodec("UTF-8");
#else
    stream.setEncoding(QStringConverter::Utf8);
#endif
}

// Qt's binary JSON format ("qbjs"), which Qt 6 can no longer read: a null document there.
inline QJsonDocument fromBinaryJson(const QByteArray &data)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    return QJsonDocument::fromBinaryData(data);
#else
    Q_UNUSED(data);
    return QJsonDocument();
#endif
}

// The type parameter of QMimeData::retrieveData()
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
typedef QVariant::Type MimeDataType;
#else
typedef QMetaType MimeDataType;
#endif

}
