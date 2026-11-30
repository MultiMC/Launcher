/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#pragma once

// The part of QtCompat.h that needs Qt's Network module.

#include <QNetworkReply>
#include <QObject>

namespace QtCompat
{

// Connect a reply's error signal to a slot (SLOT(...) taking a QNetworkReply::NetworkError).
// The signal is error() until 5.15, where it became errorOccurred(); 6.0 has only that.
inline QMetaObject::Connection connectReplyError(QNetworkReply *reply, const QObject *receiver, const char *slot)
{
#if QT_VERSION < QT_VERSION_CHECK(5, 15, 0)
    return QObject::connect(reply, SIGNAL(error(QNetworkReply::NetworkError)), receiver, slot);
#else
    return QObject::connect(reply, SIGNAL(errorOccurred(QNetworkReply::NetworkError)), receiver, slot);
#endif
}

}
