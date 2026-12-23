#ifndef JUDAHMODULES_H
#define JUDAHMODULES_H

#include <gtk/gtk.h>
#include "judahFile.h"

// Opens the Manage Modules subwindow with an editable table of .nin modules
void openManageModulesWindow(GtkWindow *parent, FileManager *fm);

#endif