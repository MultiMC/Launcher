#pragma once

class QDir;
class QWidget;
class MinecraftInstance;

namespace ModrinthTools {
void identify(QWidget *parent, const QDir &mods);
void compare(QWidget *parent, MinecraftInstance *instance);
}
