/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#pragma once

// What quazip needs from Qt that the oldest Qt we build with (5.6) doesn't have. The build
// puts this in front of every C++ file that sees quazip's headers (see CMakeLists.txt), so
// quazip's own files stay as upstream has them.

#include <QtGlobal>

// Since Qt 5.13
#ifndef Q_DISABLE_COPY_MOVE
#define Q_DISABLE_COPY_MOVE(Class) \
    Q_DISABLE_COPY(Class) \
    Class(Class &&) = delete; \
    Class &operator=(Class &&) = delete;
#endif

// Since Qt 5.8: whether a Qt feature is there. Before it, the one quazip asks about
// (timezone) always is.
#ifndef QT_CONFIG
#define QT_CONFIG(feature) 1
#endif
