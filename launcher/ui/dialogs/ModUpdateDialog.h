#pragma once

#include "modplatform/ModCatalog.h"

class BaseInstance;
class ModFolderModel;
class QWidget;

void updateMods(QWidget *parent, BaseInstance *instance, ModFolderModel &mods, const ModCatalog::Catalog &catalog,
                const QStringList &selected);
