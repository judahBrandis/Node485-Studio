#include "judahModules.h"
#include "judahModBus.h"
#include "judahTypes.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    GtkWindow *parent;
    GtkWidget *window;
    GtkWidget *stack;         // Switches between "empty" and "table" views
    GtkWidget *grid;
    GtkWidget *addBtn;
    GtkWidget *saveBtn;
    FileManager *fm;

    char *modulesDir;         // Path to <project>/modules/
    struct slave *slaveList;  // Dynamic array managed via addSlave()
    char **filePaths;         // Original .nin file path for each row (so renames work)
    int slaveCount;

    char **deletedPaths;      // .nin files removed in UI, deleted from disk on "Save Changes"
    int deletedCount;

    GtkWidget **nameEntries;
    GtkWidget **idEntries;
    GtkWidget **intervalEntries;
} ModulesWindow;

// Frees the in-memory slave list and entry arrays
static void freeModuleData(ModulesWindow *mw) {
    for (int i = 0; i < mw->slaveCount; i++) {
        g_free(mw->filePaths[i]);
    }
    free(mw->slaveList);
    g_free(mw->filePaths);
    g_free(mw->nameEntries);
    g_free(mw->idEntries);
    g_free(mw->intervalEntries);

    mw->slaveList = NULL;
    mw->filePaths = NULL;
    mw->nameEntries = NULL;
    mw->idEntries = NULL;
    mw->intervalEntries = NULL;
    mw->slaveCount = 0;

    for (int i = 0; i < mw->deletedCount; i++) {
        g_free(mw->deletedPaths[i]);
    }
    g_free(mw->deletedPaths);
    mw->deletedPaths = NULL;
    mw->deletedCount = 0;
}

// Writes a single slave's settings to disk as a key=value .nin file
static void writeNinFile(const char *path, const struct slave *s) {
    char *contents = g_strdup_printf(
        "name=%s\n"
        "id=%d\n"
        "timeInterval=%.2f\n",
        s->name,
        s->slaveID,
        s->timeInterval
    );
    GError *error = NULL;
    if (!g_file_set_contents(path, contents, -1, &error)) {
        g_print("Failed to save %s: %s\n", path, error ? error->message : "unknown error");
        if (error) g_error_free(error);
    } else {
        g_print("Saved: %s\n", path);
    }
    g_free(contents);
}

// Finds the smallest positive ModBus ID not already used in slaveList
static int findSmallestUnusedID(ModulesWindow *mw) {
    int id = 1;
    while (1) {
        gboolean taken = FALSE;
        for (int i = 0; i < mw->slaveCount; i++) {
            if (mw->slaveList[i].slaveID == id) {
                taken = TRUE;
                break;
            }
        }
        if (!taken) return id;
        id++;
    }
}

// Checks whether a module name is already in use
static gboolean isNameTaken(ModulesWindow *mw, const char *name) {
    for (int i = 0; i < mw->slaveCount; i++) {
        if (g_strcmp0(mw->slaveList[i].name, name) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

// Builds a unique default name: "Default", then "Default 1", "Default 2", etc.
static char *generateDefaultName(ModulesWindow *mw) {
    if (!isNameTaken(mw, "Default")) {
        return g_strdup("Default");
    }
    int n = 1;
    while (1) {
        char *candidate = g_strdup_printf("Default %d", n++);
        if (!isNameTaken(mw, candidate)) return candidate;
        g_free(candidate);
    }
}

// Reads a single .nin file and appends it to mw->slaveList using addSlave()
static void loadNinFile(ModulesWindow *mw, const char *path) {
    char *contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) return;

    char *name = g_path_get_basename(path);
    int id = 1;
    float interval = 60.0f;

    char **lines = g_strsplit(contents, "\n", -1);
    for (int i = 0; lines[i] != NULL; i++) {
        g_strstrip(lines[i]);
        if (g_str_has_prefix(lines[i], "name=")) {
            g_free(name);
            name = g_strdup(lines[i] + 5);
        } else if (g_str_has_prefix(lines[i], "id=")) {
            id = atoi(lines[i] + 3);
        } else if (g_str_has_prefix(lines[i], "timeInterval=")) {
            interval = (float)atof(lines[i] + 13);
        }
    }

    // Use your custom ModBus addSlave() to grow slaveList
    mw->slaveList = addSlave(mw->slaveList, mw->slaveCount, id, interval, name);
    mw->filePaths = g_realloc(mw->filePaths, sizeof(char *) * (mw->slaveCount + 1));
    mw->filePaths[mw->slaveCount] = g_strdup(path);
    mw->slaveCount++;

    g_strfreev(lines);
    g_free(name);
    g_free(contents);
}

static void rebuildTable(ModulesWindow *mw);

// Removes a module row from the table (and queues its .nin file for deletion on Save Changes)
static void onRemoveModuleClicked(GtkButton *button, gpointer user_data) {
    ModulesWindow *mw = (ModulesWindow *)user_data;
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "row-index"));
    if (index < 0 || index >= mw->slaveCount) return;

    // 1. Copy any unsaved text edits from the remaining rows into slaveList
    for (int i = 0; i < mw->slaveCount; i++) {
        if (i == index) continue;
        const char *name = gtk_editable_get_text(GTK_EDITABLE(mw->nameEntries[i]));
        g_strlcpy(mw->slaveList[i].name, name, MAX_SLAVE_NAME);
        mw->slaveList[i].slaveID = atoi(gtk_editable_get_text(GTK_EDITABLE(mw->idEntries[i])));
        mw->slaveList[i].timeInterval = (float)atof(gtk_editable_get_text(GTK_EDITABLE(mw->intervalEntries[i])));
    }

    // 2. Queue the removed row's original .nin file to be deleted when "Save Changes" is pressed
    if (mw->filePaths[index] && g_file_test(mw->filePaths[index], G_FILE_TEST_EXISTS)) {
        mw->deletedPaths = g_realloc(mw->deletedPaths, sizeof(char *) * (mw->deletedCount + 1));
        mw->deletedPaths[mw->deletedCount] = g_strdup(mw->filePaths[index]);
        mw->deletedCount++;
    }
    g_free(mw->filePaths[index]);

    // 3. Shift remaining elements left
    for (int i = index; i < mw->slaveCount - 1; i++) {
        mw->slaveList[i] = mw->slaveList[i + 1];
        mw->filePaths[i] = mw->filePaths[i + 1];
    }
    mw->slaveCount--;

    rebuildTable(mw);
}

// Clears and rebuilds the GtkGrid table rows from mw->slaveList and toggles empty state
static void rebuildTable(ModulesWindow *mw) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(mw->grid)) != NULL) {
        gtk_grid_remove(GTK_GRID(mw->grid), child);
    }

    g_free(mw->nameEntries);
    g_free(mw->idEntries);
    g_free(mw->intervalEntries);

    // Enable Save Changes if there are modules OR pending deletions to commit
    if (mw->saveBtn) {
        gtk_widget_set_sensitive(mw->saveBtn, (mw->slaveCount > 0 || mw->deletedCount > 0));
    }

    if (mw->slaveCount == 0) {
        mw->nameEntries = NULL;
        mw->idEntries = NULL;
        mw->intervalEntries = NULL;
        gtk_stack_set_visible_child_name(GTK_STACK(mw->stack), "empty");
        return;
    }

    gtk_stack_set_visible_child_name(GTK_STACK(mw->stack), "table");

    // Header row (only shown when at least 1 module exists)
    gtk_grid_attach(GTK_GRID(mw->grid), gtk_label_new("Module Name"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(mw->grid), gtk_label_new("ModBus ID"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(mw->grid), gtk_label_new("Time Interval (s)"), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(mw->grid), gtk_label_new(""), 3, 0, 1, 1);

    mw->nameEntries = g_new0(GtkWidget *, mw->slaveCount);
    mw->idEntries = g_new0(GtkWidget *, mw->slaveCount);
    mw->intervalEntries = g_new0(GtkWidget *, mw->slaveCount);

    for (int i = 0; i < mw->slaveCount; i++) {
        // Name cell
        GtkWidget *nameEntry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(nameEntry), mw->slaveList[i].name);
        gtk_widget_set_hexpand(nameEntry, TRUE);
        gtk_grid_attach(GTK_GRID(mw->grid), nameEntry, 0, i + 1, 1, 1);
        mw->nameEntries[i] = nameEntry;

        // ID cell
        char *idStr = g_strdup_printf("%d", mw->slaveList[i].slaveID);
        GtkWidget *idEntry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(idEntry), idStr);
        gtk_grid_attach(GTK_GRID(mw->grid), idEntry, 1, i + 1, 1, 1);
        mw->idEntries[i] = idEntry;
        g_free(idStr);

        // Time interval cell
        char *intStr = g_strdup_printf("%.0f", mw->slaveList[i].timeInterval);
        GtkWidget *intEntry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(intEntry), intStr);
        gtk_grid_attach(GTK_GRID(mw->grid), intEntry, 2, i + 1, 1, 1);
        mw->intervalEntries[i] = intEntry;
        g_free(intStr);

        // Remove button cell
        GtkWidget *removeBtn = gtk_button_new_with_label("Remove");
        gtk_widget_add_css_class(removeBtn, "secondary-btn");
        g_object_set_data(G_OBJECT(removeBtn), "row-index", GINT_TO_POINTER(i));
        g_signal_connect(removeBtn, "clicked", G_CALLBACK(onRemoveModuleClicked), mw);
        gtk_grid_attach(GTK_GRID(mw->grid), removeBtn, 3, i + 1, 1, 1);
    }
}

// Loads all .nin files from mw->modulesDir and displays them in the table
static void loadAllModules(ModulesWindow *mw) {
    freeModuleData(mw);
    if (!mw->modulesDir) return;

    GDir *dir = g_dir_open(mw->modulesDir, 0, NULL);
    if (!dir) return;

    const char *filename;
    while ((filename = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(filename, EXT_MODULE)) {
            char *fullPath = g_build_filename(mw->modulesDir, filename, NULL);
            loadNinFile(mw, fullPath);
            g_free(fullPath);
        }
    }
    g_dir_close(dir);

    rebuildTable(mw);
}

// Adds a new Default module in memory only; nothing is written to disk until "Save Changes"
static void onAddModuleClicked(GtkButton *button, gpointer user_data) {
    (void)button;
    ModulesWindow *mw = (ModulesWindow *)user_data;
    if (!mw->modulesDir) {
        g_print("Open or create a project first.\n");
        return;
    }

    char *newName = generateDefaultName(mw);
    int newID = findSmallestUnusedID(mw);
    float newInterval = 60.0f;

    char *filename = g_strdup_printf("%s%s", newName, EXT_MODULE);
    char *fullPath = g_build_filename(mw->modulesDir, filename, NULL);

    mw->slaveList = addSlave(mw->slaveList, mw->slaveCount, newID, newInterval, newName);
    mw->filePaths = g_realloc(mw->filePaths, sizeof(char *) * (mw->slaveCount + 1));
    mw->filePaths[mw->slaveCount] = g_strdup(fullPath);
    mw->slaveCount++;

    g_free(fullPath);
    g_free(filename);
    g_free(newName);

    rebuildTable(mw);
}

// Writes all edited table rows back to their .nin files (renaming files if needed)
static void onSaveModulesClicked(GtkButton *button, gpointer user_data) {
    (void)button;
    ModulesWindow *mw = (ModulesWindow *)user_data;
    for (int i = 0; i < mw->slaveCount; i++) {
        const char *newName = gtk_editable_get_text(GTK_EDITABLE(mw->nameEntries[i]));
        int newID = atoi(gtk_editable_get_text(GTK_EDITABLE(mw->idEntries[i])));
        float newInterval = (float)atof(gtk_editable_get_text(GTK_EDITABLE(mw->intervalEntries[i])));

        g_strlcpy(mw->slaveList[i].name, newName, MAX_SLAVE_NAME);
        mw->slaveList[i].slaveID = newID;
        mw->slaveList[i].timeInterval = newInterval;

        char *newFilename = g_strdup_printf("%s%s", mw->slaveList[i].name, EXT_MODULE);
        char *newPath = g_build_filename(mw->modulesDir, newFilename, NULL);

        if (g_strcmp0(mw->filePaths[i], newPath) != 0) {
            remove(mw->filePaths[i]);
            g_free(mw->filePaths[i]);
            mw->filePaths[i] = g_strdup(newPath);
        }

        writeNinFile(newPath, &mw->slaveList[i]);
        g_free(newPath);
        g_free(newFilename);
    }

    // Delete any .nin files that were removed in the UI
    for (int i = 0; i < mw->deletedCount; i++) {
        remove(mw->deletedPaths[i]);
        g_print("Removed: %s\n", mw->deletedPaths[i]);
        g_free(mw->deletedPaths[i]);
    }
    g_free(mw->deletedPaths);
    mw->deletedPaths = NULL;
    mw->deletedCount = 0;

    // Refresh the left sidebar tree while keeping expanded folders open
    if (mw->fm && mw->fm->currentFolderPath) {
        fileManagerRefresh(mw->fm);
    }

    if (mw->saveBtn) {
        gtk_widget_set_sensitive(mw->saveBtn, (mw->slaveCount > 0));
    }

    g_print("All modules saved.\n");
}

// Closes the Manage Modules subwindow and returns focus to the main window
static void onCloseModulesClicked(GtkButton *button, gpointer user_data) {
    (void)button;
    ModulesWindow *mw = (ModulesWindow *)user_data;
    gtk_window_present(mw->parent);
    gtk_window_destroy(GTK_WINDOW(mw->window));
    freeModuleData(mw);
    g_free(mw->modulesDir);
    g_free(mw);
}

// Returns TRUE if dirPath directly contains any file ending in EXT_PROJECT (.nspr)
static gboolean dirContainsProjectFile(const char *dirPath) {
    GDir *dir = g_dir_open(dirPath, 0, NULL);
    if (!dir) return FALSE;

    const char *filename;
    gboolean found = FALSE;
    while ((filename = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(filename, EXT_PROJECT)) {
            found = TRUE;
            break;
        }
    }

    g_dir_close(dir);
    return found;
}

// Finds the active project root folder by tracing upward from the selected sidebar item
static char *findActiveProjectDir(FileManager *fm) {
    char *startDir = NULL;

    GtkSelectionModel *selModel = gtk_list_view_get_model(GTK_LIST_VIEW(fm->listView));
    if (selModel && GTK_IS_SINGLE_SELECTION(selModel)) {
        GtkTreeListRow *row = GTK_TREE_LIST_ROW(gtk_single_selection_get_selected_item(GTK_SINGLE_SELECTION(selModel)));
        if (row) {
            GFile *file = G_FILE(gtk_tree_list_row_get_item(row));
            if (file) {
                char *path = g_file_get_path(file);
                if (path) {
                    GFileType type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, NULL);
                    if (type == G_FILE_TYPE_DIRECTORY) {
                        startDir = path;
                    } else {
                        startDir = g_path_get_dirname(path);
                        g_free(path);
                    }
                }
                g_object_unref(file);
            }
            g_object_unref(row);
        }
    }

    if (!startDir && fm->currentFolderPath && *fm->currentFolderPath) {
        startDir = g_strdup(fm->currentFolderPath);
    }
    if (!startDir) return NULL;

    char *curr = startDir;
    while (curr && *curr) {
        if (dirContainsProjectFile(curr)) {
            return curr;
        }
        if (fm->currentFolderPath && g_strcmp0(curr, fm->currentFolderPath) == 0) {
            break;
        }
        char *parent = g_path_get_dirname(curr);
        if (g_strcmp0(parent, curr) == 0) {
            g_free(parent);
            break;
        }
        g_free(curr);
        curr = parent;
    }

    g_free(curr);
    return NULL;
}

static void onOpenFolderFromEmptyState(GtkButton *btn, gpointer userData) {
    FileManager *fm = (FileManager *)userData;
    GtkWidget *win = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(btn)));
    if (GTK_IS_WINDOW(win)) {
        gtk_window_destroy(GTK_WINDOW(win));
    }
    fileManagerOpenFolderDialog(fm);
}

void openManageModulesWindow(GtkWindow *parent, FileManager *fm) {
    char *projectDir = findActiveProjectDir(fm);

    // STATE 1: No project folder opened or selected
    if (!projectDir) {
        GtkWidget *dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), "Manage Modules");
        gtk_window_set_transient_for(GTK_WINDOW(dialog), parent);
        gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 520, 340);

        GtkWidget *emptyBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
        gtk_widget_set_halign(emptyBox, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(emptyBox, GTK_ALIGN_CENTER);
        gtk_widget_set_vexpand(emptyBox, TRUE);
        gtk_widget_set_hexpand(emptyBox, TRUE);
        gtk_widget_set_margin_start(emptyBox, 32);
        gtk_widget_set_margin_end(emptyBox, 32);

        GtkWidget *icon = gtk_image_new_from_file("UI/assets/noFolder.png");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 180);
        gtk_box_append(GTK_BOX(emptyBox), icon);

        GtkWidget *title = gtk_label_new("No Folder Selected");
        gtk_widget_add_css_class(title, "empty-state-title");
        gtk_box_append(GTK_BOX(emptyBox), title);

        GtkWidget *openBtn = gtk_button_new_with_label("Open Project Folder...");
        gtk_widget_add_css_class(openBtn, "primary-btn");
        gtk_widget_set_halign(openBtn, GTK_ALIGN_CENTER);
        g_signal_connect(openBtn, "clicked", G_CALLBACK(onOpenFolderFromEmptyState), fm);
        gtk_box_append(GTK_BOX(emptyBox), openBtn);

        gtk_window_set_child(GTK_WINDOW(dialog), emptyBox);
        gtk_window_present(GTK_WINDOW(dialog));
        return;
    }

    // STATE 2 & 3: Project folder is active
    ModulesWindow *mw = g_new0(ModulesWindow, 1);
    mw->parent = parent;
    mw->fm = fm;
    mw->modulesDir = g_build_filename(projectDir, "modules", NULL);
    g_free(projectDir);

    mw->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(mw->window), "Manage Modules");
    gtk_window_set_transient_for(GTK_WINDOW(mw->window), parent);
    gtk_window_set_modal(GTK_WINDOW(mw->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(mw->window), 640, 420);

    GtkWidget *rootBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(rootBox, 16);
    gtk_widget_set_margin_bottom(rootBox, 16);
    gtk_widget_set_margin_start(rootBox, 16);
    gtk_widget_set_margin_end(rootBox, 16);

    // Stack switches between the "No Node485 Modules Defined" empty view and the editable table
    mw->stack = gtk_stack_new();
    gtk_widget_set_vexpand(mw->stack, TRUE);
    gtk_widget_set_hexpand(mw->stack, TRUE);

    // Empty state page (no column headers)
    GtkWidget *emptyBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_halign(emptyBox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(emptyBox, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(emptyBox, TRUE);
    gtk_widget_set_hexpand(emptyBox, TRUE);

    GtkWidget *icon = gtk_image_new_from_file("UI/assets/noModules.png");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 160);
    gtk_box_append(GTK_BOX(emptyBox), icon);

    GtkWidget *title = gtk_label_new("No Node485 Modules Defined");
    gtk_widget_add_css_class(title, "empty-state-title");
    gtk_box_append(GTK_BOX(emptyBox), title);

    gtk_stack_add_named(GTK_STACK(mw->stack), emptyBox, "empty");

    // Table page (scrollable GtkGrid)
    GtkWidget *scroller = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroller, TRUE);
    mw->grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(mw->grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(mw->grid), 12);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), mw->grid);

    gtk_stack_add_named(GTK_STACK(mw->stack), scroller, "table");
    gtk_box_append(GTK_BOX(rootBox), mw->stack);

    // Bottom button bar (always visible; Save Changes grayed out when no modules exist)
    GtkWidget *btnBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    mw->addBtn = gtk_button_new_with_label("+ Add Module");
    gtk_widget_add_css_class(mw->addBtn, "accent-tab");
    g_signal_connect(mw->addBtn, "clicked", G_CALLBACK(onAddModuleClicked), mw);
    gtk_box_append(GTK_BOX(btnBox), mw->addBtn);

    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_box_append(GTK_BOX(btnBox), spacer);

    GtkWidget *closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(closeBtn, "secondary-btn");
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(onCloseModulesClicked), mw);
    gtk_box_append(GTK_BOX(btnBox), closeBtn);

    mw->saveBtn = gtk_button_new_with_label("Save Changes");
    gtk_widget_add_css_class(mw->saveBtn, "primary-btn");
    g_signal_connect(mw->saveBtn, "clicked", G_CALLBACK(onSaveModulesClicked), mw);
    gtk_box_append(GTK_BOX(btnBox), mw->saveBtn);

    gtk_box_append(GTK_BOX(rootBox), btnBox);
    gtk_window_set_child(GTK_WINDOW(mw->window), rootBox);

    loadAllModules(mw);
    gtk_window_present(GTK_WINDOW(mw->window));
}