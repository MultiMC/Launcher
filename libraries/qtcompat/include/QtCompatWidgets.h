/* Copyright 2026 Petr Mrázek
 *
 * This source is subject to the Microsoft Permissive License (MS-PL).
 * Please see the COPYING.md file for more information.
 */
#pragma once

// The part of QtCompat.h that needs Qt's Gui and Widgets modules.

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QPalette>
#include <QStyleOptionViewItem>

namespace QtCompat
{

// QAbstractItemView::viewOptions() became initViewItemOption() in 6.0. Both are protected,
// so they are reached through a subclass that is never instantiated.
class ViewOptionsAccess : public QAbstractItemView
{
public:
    static QStyleOptionViewItem get(const QAbstractItemView *view)
    {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        return (view->*&ViewOptionsAccess::viewOptions)();
#else
        QStyleOptionViewItem option;
        (view->*&ViewOptionsAccess::initViewItemOption)(&option);
        return option;
#endif
    }
};
inline QStyleOptionViewItem viewOptions(const QAbstractItemView *view)
{
    return ViewOptionsAccess::get(view);
}

// Which roles of a palette are set, as a mask: QPalette::resolve() became resolveMask() in 6.0
inline quint64 paletteRoles(const QPalette &palette)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    return palette.resolve();
#else
    return palette.resolveMask();
#endif
}
// The width a text takes: QFontMetrics::width() became horizontalAdvance() in 5.11, and was
// removed in 6.0
inline int textWidth(const QFontMetrics &metrics, const QString &text)
{
#if QT_VERSION < QT_VERSION_CHECK(5, 11, 0)
    return metrics.width(text);
#else
    return metrics.horizontalAdvance(text);
#endif
}

inline void clearPaletteRoles(QPalette &palette)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    palette.resolve(0);
#else
    palette.setResolveMask(0);
#endif
}

}
