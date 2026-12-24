#include "judahFile.h"
#include <gtk/gtk.h>

// Helper: creates a GListModel containing all files/folders inside a given GFile directory.
// This is called automatically by GtkTreeListModel whenever you expand a folder arrow!
static GListModel *createDirModel(gpointer item, gpointer user_data) {
    GFile *dir = G_FILE(item);

    // only expand if this item is actually a directory
    GFileType type = g_file_query_file_type(dir, G_FILE_QUERY_INFO_NONE, NULL);
    if (type != G_FILE_TYPE_DIRECTORY) {
        return NULL;
    }

    GListStore *store = g_list_store_new(G_TYPE_FILE);
    GError *error = NULL;
    GFileEnumerator *enumerator = g_file_enumerate_children(
        dir,
        G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
        G_FILE_QUERY_INFO_NONE,
        NULL,
        &error
    );

    if (!enumerator) {
        if (error) {
            g_print("Could not read directory: %s\n", error->message);
            g_error_free(error);
        }
        return G_LIST_MODEL(store);
    }

    GFileInfo *info;
    while ((info = g_file_enumerator_next_file(enumerator, NULL, NULL)) != NULL) {
        const char *name = g_file_info_get_name(info);
        GFile *child = g_file_get_child(dir, name);
        g_list_store_append(store, child);
        g_object_unref(child);
        g_object_unref(info);
    }

    g_object_unref(enumerator);
    return G_LIST_MODEL(store);
}

// Factory setup: builds the empty row UI (an expander arrow + an icon + a text label)
static void onSetupRow(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer user_data) {
    GtkWidget *expander = gtk_tree_expander_new();
    // show subtle vertical indent lines if desired
    gtk_tree_expander_set_indent_for_depth(GTK_TREE_EXPANDER(expander), TRUE);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *icon = gtk_image_new();
    GtkWidget *label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);

    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), label);
    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), box);

    gtk_list_item_set_child(list_item, expander);
}

// Factory bind: fills in the arrow, icon, and filename for each visible row
static void onBindRow(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer user_data) {
    GtkTreeExpander *expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(list_item));
    GtkTreeListRow *row = GTK_TREE_LIST_ROW(gtk_list_item_get_item(list_item));
    gtk_tree_expander_set_list_row(expander, row);

    GFile *file = G_FILE(gtk_tree_list_row_get_item(row));
    GtkWidget *box = gtk_tree_expander_get_child(expander);
    GtkWidget *icon = gtk_widget_get_first_child(box);
    GtkWidget *label = gtk_widget_get_next_sibling(icon);

    // set the display name
    char *name = g_file_get_basename(file);
    gtk_label_set_text(GTK_LABEL(label), name);
    g_free(name);

    // set a folder or file icon
    GFileType type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, NULL);
    if (type == G_FILE_TYPE_DIRECTORY) {
        gtk_image_set_from_icon_name(GTK_IMAGE(icon), "folder-symbolic");
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(icon), "text-x-generic-symbolic");
    }

    g_object_unref(file);
}

// Callback: runs when the user double-clicks or presses Enter on a row
static void onRowActivated(GtkListView *listView, guint position, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    GListModel *model = G_LIST_MODEL(gtk_list_view_get_model(listView));
    GtkTreeListRow *row = GTK_TREE_LIST_ROW(g_list_model_get_item(model, position));
    if (!row) return;

    GFile *file = G_FILE(gtk_tree_list_row_get_item(row));
    GFileType type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, NULL);

    if (type == G_FILE_TYPE_DIRECTORY) {
        // toggle expand/collapse on double-click for folders
        gtk_tree_list_row_set_expanded(row, !gtk_tree_list_row_get_expanded(row));
    } else {
        char *path = g_file_get_path(file);
        if (path) {
            if (fm->onFileOpen) {
                fm->onFileOpen(path, fm->onFileOpenData);
            } else if (fm->workspaceLabel) {
                char *msg = g_strdup_printf("Opened: %s", path);
                gtk_label_set_text(GTK_LABEL(fm->workspaceLabel), msg);
                g_free(msg);
            }
            g_free(path);
        }
    }

    g_object_unref(file);
    g_object_unref(row);
}

// callback: runs when the user picks a folder or cancels the GtkFileDialog
static void onFolderSelected(GObject *source, GAsyncResult *result, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source);
    GError *error = NULL;

    GFile *folder = gtk_file_dialog_select_folder_finish(dialog, result, &error);
    if (folder) {
        char *path = g_file_get_path(folder);
        if (path) {
            fileManagerLoadFolder(fm, path);
            g_free(path);
        }
        g_object_unref(folder);
    } else if (error) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            g_print("Folder selection error: %s\n", error->message);
        }
        g_error_free(error);
    }
}

// create and initialize a new FileManager instance
FileManager *fileManagerCreate(GtkWindow *window, GtkWidget *workspaceLabel) {
    FileManager *fm = g_new0(FileManager, 1);
    fm->window = window;
    fm->workspaceLabel = workspaceLabel;

    // header label showing the currently opened folder name
    fm->pathLabel = gtk_label_new("No folder opened");
    gtk_widget_set_halign(fm->pathLabel, GTK_ALIGN_START);

    // factory tells GtkListView how to build and fill each row
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(onSetupRow), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(onBindRow), NULL);

    // create the tree-capable ListView
    fm->listView = gtk_list_view_new(NULL, factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(fm->listView), FALSE);
    g_signal_connect(fm->listView, "activate", G_CALLBACK(onRowActivated), fm);

    return fm;
}

// return a container widget ready to pack into your sidebar
GtkWidget *fileManagerGetSidebarWidget(FileManager *fm) {
    GtkWidget *container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_vexpand(container, TRUE);

    // folder name header at the top
    gtk_box_append(GTK_BOX(container), fm->pathLabel);

    // scrollable area so long directory trees don't stretch the window
    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scrolled, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), fm->listView);
    gtk_box_append(GTK_BOX(container), scrolled);

    return container;
}

// load folderPath as the root of the expandable tree view
void fileManagerLoadFolder(FileManager *fm, const char *folderPath) {
    // Remember the full path so other windows (like Manage Modules) can use it
    g_free(fm->currentFolderPath);
    fm->currentFolderPath = g_strdup(folderPath);

    // show just the folder's name at the top of the sidebar
    char *folderName = g_path_get_basename(folderPath);
    gtk_label_set_text(GTK_LABEL(fm->pathLabel), folderName);
    g_free(folderName);

    GFile *rootDir = g_file_new_for_path(folderPath);
    GListModel *rootModel = createDirModel(rootDir, NULL);
    g_object_unref(rootDir);

    if (!rootModel) return;

    // wrap the root directory model in a GtkTreeListModel so subfolders expand on demand
    GtkTreeListModel *treeModel = gtk_tree_list_model_new(
        rootModel,
        FALSE, // passthrough: FALSE means we want GtkTreeListRow wrappers for expander arrows
        FALSE, // autoexpand: FALSE starts folders collapsed
        createDirModel,
        NULL,
        NULL
    );

    // wrap in a selection model so rows can be clicked and highlighted
    GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(treeModel));
    gtk_list_view_set_model(GTK_LIST_VIEW(fm->listView), GTK_SELECTION_MODEL(selection));

    g_object_unref(selection);
}

// reload the current folder while keeping previously expanded subfolders open
void fileManagerRefresh(FileManager *fm) {
    if (!fm || !fm->currentFolderPath) return;

    // 1. Save the full path of every currently expanded folder
    GHashTable *expandedPaths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GtkSelectionModel *oldModel = gtk_list_view_get_model(GTK_LIST_VIEW(fm->listView));
    if (oldModel) {
        guint n = g_list_model_get_n_items(G_LIST_MODEL(oldModel));
        for (guint i = 0; i < n; i++) {
            GtkTreeListRow *row = GTK_TREE_LIST_ROW(g_list_model_get_item(G_LIST_MODEL(oldModel), i));
            if (row && gtk_tree_list_row_get_expanded(row)) {
                GFile *file = G_FILE(gtk_tree_list_row_get_item(row));
                if (file) {
                    char *path = g_file_get_path(file);
                    if (path) {
                        g_hash_table_add(expandedPaths, path);
                    }
                    g_object_unref(file);
                }
            }
            if (row) g_object_unref(row);
        }
    }

    // 2. Reload the folder tree from disk
    fileManagerLoadFolder(fm, fm->currentFolderPath);

    // 3. Re-expand any folder whose path was in expandedPaths
    // (looping index dynamically handles newly revealed child rows too)
    GtkSelectionModel *newModel = gtk_list_view_get_model(GTK_LIST_VIEW(fm->listView));
    if (newModel && g_hash_table_size(expandedPaths) > 0) {
        for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(newModel)); i++) {
            GtkTreeListRow *row = GTK_TREE_LIST_ROW(g_list_model_get_item(G_LIST_MODEL(newModel), i));
            if (row) {
                GFile *file = G_FILE(gtk_tree_list_row_get_item(row));
                if (file) {
                    char *path = g_file_get_path(file);
                    if (path && g_hash_table_contains(expandedPaths, path)) {
                        gtk_tree_list_row_set_expanded(row, TRUE);
                    }
                    g_free(path);
                    g_object_unref(file);
                }
                g_object_unref(row);
            }
        }
    }

    g_hash_table_destroy(expandedPaths);
}

// launch the native folder picker dialog asynchronously
void fileManagerOpenFolderDialog(FileManager *fm) {
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open Project Folder");

    gtk_file_dialog_select_folder(dialog, fm->window, NULL, onFolderSelected, fm);
    g_object_unref(dialog);
}

// free the FileManager struct
void fileManagerFree(FileManager *fm) {
    if (fm) {
        g_free(fm->currentFolderPath);
        g_free(fm);
    }
}