#ifndef JUDAHFILE_H
#define JUDAHFILE_H

#include <gtk/gtk.h>

typedef void (*FileOpenCallback)(const char *filePath, gpointer userData);

// holds the widgets and state that file management needs to update
typedef struct {
    GtkWindow *window;
    GtkWidget *pathLabel;
    GtkWidget *listView;
    GtkSingleSelection *selection;
    GtkWidget *workspaceLabel;
    char *currentFolderPath; // Full path of the currently opened folder

    FileOpenCallback onFileOpen;
    gpointer onFileOpenData;
} FileManager;

// initialize a FileManager struct and create the sidebar's scrollable list widgets
FileManager *fileManagerCreate(GtkWindow *window, GtkWidget *workspaceLabel);

// build the sidebar UI widget (folder header + scrollable tree view) to drop into your layout
GtkWidget *fileManagerGetSidebarWidget(FileManager *fm);

// populate the sidebar with the root folder path as an expandable tree
void fileManagerLoadFolder(FileManager *fm, const char *folderPath);

// reload the current folder while keeping previously expanded subfolders open
void fileManagerRefresh(FileManager *fm);

// open the native folder picker dialog (can be hooked up to a menu action or button)
void fileManagerOpenFolderDialog(FileManager *fm);

// clean up memory when the window closes
void fileManagerFree(FileManager *fm);

#endif