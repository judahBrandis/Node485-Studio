#include "judahUI.h"
#include <gtk/gtk.h>
#include "judahFile.h"
#include "judahTypes.h"
#include "judahModules.h"
#include "judahModBus.h"   
#include "judahD2D.h"
#include <string.h>

// Module polling status states
typedef enum {
    STATUS_NO_DATA = 0,   // Has never received any data
    STATUS_UNVERIFIED,    // Sent data before, but missed the last poll
    STATUS_VERIFIED       // Responded to the last poll
} ModulePollStatus;

typedef struct {
    char name[MAX_SLAVE_NAME];
    int slaveID;
    float timeInterval;
    ModulePollStatus status;
    gboolean hasEverResponded;

    // CSV-ready latest reading snapshot
    uint16_t registers[6];
    gint64 lastPollTime;     // Unix timestamp (seconds) from g_get_real_time() / G_USEC_PER_SEC
    gboolean lastPollOk;
} PolledModule;

typedef struct {
    FileManager *fm;
    DashboardManager *dm;

    // Polling UI & state
    gboolean isPolling;
    guint pollTimerId;
    modbus_t *modbusCtx;
    char *activePort;
    GtkWidget *startBtn;
    GtkWidget *stopBtn;
    GtkWidget *statusDialog;
    GtkWidget *statusGrid;

    PolledModule *modules;
    int moduleCount;
} AppState;

// Helper: returns TRUE if dirPath directly contains a .nspr project file
static gboolean dirHasNspr(const char *dirPath) {
    GDir *dir = g_dir_open(dirPath, 0, NULL);
    if (!dir) return FALSE;
    const char *name;
    gboolean found = FALSE;
    while ((name = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(name, EXT_PROJECT)) {
            found = TRUE;
            break;
        }
    }
    g_dir_close(dir);
    return found;
}

// Helper: finds the active project root folder by tracing upward from the selected sidebar item
static char *findActiveProjectRoot(FileManager *fm) {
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
        if (dirHasNspr(curr)) return curr;
        if (fm->currentFolderPath && g_strcmp0(curr, fm->currentFolderPath) == 0) break;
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

// Called by judahFile.c when a file in the left sidebar is double-clicked
static void onSidebarFileOpen(const char *filePath, gpointer userData) {
    AppState *state = (AppState *)userData;
    if (g_str_has_suffix(filePath, EXT_DASHBOARD2D)) {
        dashboardManagerOpenTab(state->dm, filePath);
    }
}

// Dialog structs & callbacks for "New Dashboard"
typedef struct {
    GtkWidget *dialog;
    GtkWidget *nameEntry;
    AppState *state;
} NewDashboardDialog;

static void onCancelNewDashboard(GtkButton *button, gpointer user_data) {
    NewDashboardDialog *ndd = (NewDashboardDialog *)user_data;
    gtk_window_present(ndd->state->fm->window);
    gtk_window_destroy(GTK_WINDOW(ndd->dialog));
    g_free(ndd);
}

static void onCreateNewDashboard(GtkButton *button, gpointer user_data) {
    NewDashboardDialog *ndd = (NewDashboardDialog *)user_data;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(ndd->nameEntry));
    if (!name || !*name) {
        g_print("Dashboard name is required.\n");
        return;
    }

    char *projectRoot = findActiveProjectRoot(ndd->state->fm);
    if (!projectRoot) {
        g_print("Open or select a project folder first.\n");
        return;
    }

    char *dashboardsDir = g_build_filename(projectRoot, "dashboards", NULL);
    char *filename = g_str_has_suffix(name, EXT_DASHBOARD2D)
        ? g_strdup(name)
        : g_strdup_printf("%s%s", name, EXT_DASHBOARD2D);
    char *filePath = g_build_filename(dashboardsDir, filename, NULL);

    char *initialContents = g_strdup_printf(
        "version=1\n"
        "type=2d\n"
        "name=%s\n",
        name
    );

    // Open in memory only — file is not created on disk until Save or Save Project
    dashboardManagerNewTab(ndd->state->dm, filePath, initialContents);

    g_free(initialContents);
    g_free(filePath);
    g_free(filename);
    g_free(dashboardsDir);
    g_free(projectRoot);

    gtk_window_present(ndd->state->fm->window);
    gtk_window_destroy(GTK_WINDOW(ndd->dialog));
    g_free(ndd);
}

// load UI presets from style.css
static void loadCSS(void) {
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_path(provider, "UI/style.css");

    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    g_object_unref(provider);
}

#ifdef _WIN32
#include <windows.h>
#endif

// Holds the widgets inside the "New Project" dialog so callbacks can read/update them
typedef struct {
    GtkWidget *dialog;
    GtkWidget *nameEntry;
    GtkWidget *locationEntry;
    GtkWidget *portDropDown;
    FileManager *fm;
} NewProjectDialog;

// Scans Windows for active COM ports and returns a list for the dropdown
static GtkStringList *getAvailablePortsList(void) {
    GtkStringList *list = gtk_string_list_new(NULL);

#ifdef _WIN32
    HKEY hKey;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        char valueName[256];
        char portName[256];
        DWORD index = 0;

        // Loop through each registered serial port entry and add it to the list
        while (1) {
            DWORD valueLen = sizeof(valueName);
            DWORD dataLen = sizeof(portName);
            DWORD type = 0;
            LONG status = RegEnumValueA(hKey, index++, valueName, &valueLen, NULL, &type, (LPBYTE)portName, &dataLen);
            if (status != ERROR_SUCCESS) break;

            if (type == REG_SZ) {
                gtk_string_list_append(list, portName);
            }
        }
        RegCloseKey(hKey);
    }
#endif

    // Fall back to the most common Windows laptop USB-serial port placeholder
    if (g_list_model_get_n_items(G_LIST_MODEL(list)) == 0) {
        gtk_string_list_append(list, "COM3 (none found)");
    }

    return list;
}

// Re-scans available COM ports and updates the dropdown menu
static void onRefreshPortsClicked(GtkButton *button, gpointer user_data) {
    NewProjectDialog *npd = (NewProjectDialog *)user_data;
    GtkStringList *ports = getAvailablePortsList();
    gtk_drop_down_set_model(GTK_DROP_DOWN(npd->portDropDown), G_LIST_MODEL(ports));
    g_object_unref(ports);
}

// Fills the location text box after the user picks a parent folder
static void onLocationPicked(GObject *source, GAsyncResult *result, gpointer user_data) {
    NewProjectDialog *npd = (NewProjectDialog *)user_data;
    GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL);

    if (folder) {
        char *path = g_file_get_path(folder);
        if (path) {
            gtk_editable_set_text(GTK_EDITABLE(npd->locationEntry), path);
            g_free(path);
        }
        g_object_unref(folder);
    }
}

// Opens a native folder picker to choose where the new project folder will be created
static void onBrowseLocationClicked(GtkButton *button, gpointer user_data) {
    NewProjectDialog *npd = (NewProjectDialog *)user_data;
    GtkFileDialog *picker = gtk_file_dialog_new();
    gtk_file_dialog_set_title(picker, "Select Parent Folder");
    gtk_file_dialog_select_folder(picker, GTK_WINDOW(npd->dialog), NULL, onLocationPicked, npd);
    g_object_unref(picker);
}

// Closes the dialog without creating a project
static void onCancelNewProject(GtkButton *button, gpointer user_data) {
    NewProjectDialog *npd = (NewProjectDialog *)user_data;

    // Return focus to the main window so Windows doesn't drop it behind MSYS
    gtk_window_present(npd->fm->window);
    gtk_window_destroy(GTK_WINDOW(npd->dialog));
    g_free(npd);
}

// Creates the project folder, subfolders, and .nspr file, then shows the parent folder in the sidebar
static void onCreateNewProject(GtkButton *button, gpointer user_data) {
    NewProjectDialog *npd = (NewProjectDialog *)user_data;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(npd->nameEntry));
    const char *location = gtk_editable_get_text(GTK_EDITABLE(npd->locationEntry));

    if (!name || !*name || !location || !*location) {
        g_print("Project name and location are required.\n");
        return;
    }

    // Read the selected COM port from the dropdown (defaulting to COM3 if none were found)
    const char *port = "COM3";
    GtkStringObject *selected = GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(GTK_DROP_DOWN(npd->portDropDown)));
    if (selected) {
        const char *str = gtk_string_object_get_string(selected);
        if (g_strcmp0(str, "COM3 (none found)") != 0) {
            port = str;
        }
    }

    // Build project root and subfolder paths inside the chosen parent folder
    char *projectDir = g_build_filename(location, name, NULL);
    char *modulesDir = g_build_filename(projectDir, "modules", NULL);
    char *logsDir = g_build_filename(projectDir, "logs", NULL);
    char *dashboardsDir = g_build_filename(projectDir, "dashboards", NULL);
    char *assetsDir = g_build_filename(projectDir, "assets", NULL);

    g_mkdir_with_parents(modulesDir, 0755);
    g_mkdir_with_parents(logsDir, 0755);
    g_mkdir_with_parents(dashboardsDir, 0755);
    g_mkdir_with_parents(assetsDir, 0755);

    // Write the initial .nspr manifest file using EXT_PROJECT from judahTypes.h
    char *nsprFilename = g_strdup_printf("%s%s", name, EXT_PROJECT);
    char *nsprPath = g_build_filename(projectDir, nsprFilename, NULL);
    char *contents = g_strdup_printf(
        "version=1\n"
        "name=%s\n"
        "port=%s\n",
        name,
        port
    );
    g_file_set_contents(nsprPath, contents, -1, NULL);

    // Load the parent folder so the new project stays visible alongside existing projects
    fileManagerLoadFolder(npd->fm, location);

    // Return focus to the main window before closing the dialog so it stays on top
    gtk_window_present(npd->fm->window);

    g_free(contents);
    g_free(nsprPath);
    g_free(nsprFilename);
    g_free(assetsDir);
    g_free(dashboardsDir);
    g_free(logsDir);
    g_free(modulesDir);
    g_free(projectDir);
    gtk_window_destroy(GTK_WINDOW(npd->dialog));
    g_free(npd);
}

// Holds the widgets and paths inside the "Manage Project" dialog
typedef struct {
    GtkWidget *dialog;
    GtkWidget *nameEntry;
    GtkWidget *portDropDown;
    char *projectDir;       // Current full path to the project folder
    char *nsprPath;         // Current full path to the .nspr file
    char *originalName;     // Original project name (used to detect renames)
    FileManager *fm;
} ManageProjectDialog;

static void freeManageProjectDialog(ManageProjectDialog *mpd) {
    if (!mpd) return;
    g_free(mpd->projectDir);
    g_free(mpd->nsprPath);
    g_free(mpd->originalName);
    g_free(mpd);
}

static void onManageProjectRefreshPorts(GtkButton *button, gpointer user_data) {
    ManageProjectDialog *mpd = (ManageProjectDialog *)user_data;
    GtkStringList *ports = getAvailablePortsList();
    gtk_drop_down_set_model(GTK_DROP_DOWN(mpd->portDropDown), G_LIST_MODEL(ports));
    g_object_unref(ports);
}

static void onCancelManageProject(GtkButton *button, gpointer user_data) {
    ManageProjectDialog *mpd = (ManageProjectDialog *)user_data;
    gtk_window_present(mpd->fm->window);
    gtk_window_destroy(GTK_WINDOW(mpd->dialog));
    freeManageProjectDialog(mpd);
}

static void onSaveManageProject(GtkButton *button, gpointer user_data) {
    ManageProjectDialog *mpd = (ManageProjectDialog *)user_data;
    const char *newName = gtk_editable_get_text(GTK_EDITABLE(mpd->nameEntry));
    if (!newName || !*newName) {
        g_print("Project name is required.\n");
        return;
    }

    // Read selected port from dropdown
    const char *port = "COM3";
    GtkStringObject *selected = GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(GTK_DROP_DOWN(mpd->portDropDown)));
    if (selected) {
        const char *str = gtk_string_object_get_string(selected);
        if (g_strcmp0(str, "COM3 (none found)") != 0) {
            port = str;
        }
    }

    // Write updated version/name/port to the current .nspr file
    char *contents = g_strdup_printf(
        "version=1\n"
        "name=%s\n"
        "port=%s\n",
        newName,
        port
    );
    g_file_set_contents(mpd->nsprPath, contents, -1, NULL);
    g_free(contents);

    // If the project was renamed, rename both the .nspr file and the project folder
    if (g_strcmp0(newName, mpd->originalName) != 0) {
        char *newNsprFilename = g_strdup_printf("%s%s", newName, EXT_PROJECT);
        char *newNsprPath = g_build_filename(mpd->projectDir, newNsprFilename, NULL);
        rename(mpd->nsprPath, newNsprPath);
        g_free(newNsprPath);
        g_free(newNsprFilename);

        char *parentDir = g_path_get_dirname(mpd->projectDir);
        char *newProjectDir = g_build_filename(parentDir, newName, NULL);
        if (g_strcmp0(mpd->projectDir, newProjectDir) != 0) {
            rename(mpd->projectDir, newProjectDir);
            // If the user had the project folder itself open as the sidebar root, update it
            if (mpd->fm->currentFolderPath && g_strcmp0(mpd->fm->currentFolderPath, mpd->projectDir) == 0) {
                g_free(mpd->fm->currentFolderPath);
                mpd->fm->currentFolderPath = g_strdup(newProjectDir);
            }
        }
        g_free(newProjectDir);
        g_free(parentDir);
    }

    fileManagerRefresh(mpd->fm);
    gtk_window_present(mpd->fm->window);
    gtk_window_destroy(GTK_WINDOW(mpd->dialog));
    freeManageProjectDialog(mpd);
}

// Helper: finds the first .nspr file inside projectDir
static char *findNsprFileInDir(const char *projectDir) {
    GDir *dir = g_dir_open(projectDir, 0, NULL);
    if (!dir) return NULL;
    const char *name;
    char *result = NULL;
    while ((name = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(name, EXT_PROJECT)) {
            result = g_build_filename(projectDir, name, NULL);
            break;
        }
    }
    g_dir_close(dir);
    return result;
}

// Triggered by "Manage Project" in the File menu
static void onManageProject(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    char *projectDir = findActiveProjectRoot(fm);
    if (!projectDir) {
        g_print("Open or select a project folder first.\n");
        return;
    }

    char *nsprPath = findNsprFileInDir(projectDir);
    if (!nsprPath) {
        g_free(projectDir);
        g_print("No .nspr project file found.\n");
        return;
    }

    // Read existing name and port from the .nspr file
    char *currName = g_path_get_basename(projectDir);
    char *currPort = g_strdup("COM3");
    char *contents = NULL;
    if (g_file_get_contents(nsprPath, &contents, NULL, NULL)) {
        char **lines = g_strsplit(contents, "\n", -1);
        for (int i = 0; lines[i] != NULL; i++) {
            g_strstrip(lines[i]);
            if (g_str_has_prefix(lines[i], "name=")) {
                g_free(currName);
                currName = g_strdup(lines[i] + 5);
            } else if (g_str_has_prefix(lines[i], "port=")) {
                g_free(currPort);
                currPort = g_strdup(lines[i] + 5);
            }
        }
        g_strfreev(lines);
        g_free(contents);
    }

    ManageProjectDialog *mpd = g_new0(ManageProjectDialog, 1);
    mpd->fm = fm;
    mpd->projectDir = projectDir;
    mpd->nsprPath = nsprPath;
    mpd->originalName = g_strdup(currName);

    mpd->dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(mpd->dialog), "Manage Project");
    gtk_window_set_transient_for(GTK_WINDOW(mpd->dialog), fm->window);
    gtk_window_set_modal(GTK_WINDOW(mpd->dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(mpd->dialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(mpd->dialog), 420, -1);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);

    // Row 0: Project Name
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Project Name:"), 0, 0, 1, 1);
    mpd->nameEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(mpd->nameEntry), currName);
    gtk_widget_set_hexpand(mpd->nameEntry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), mpd->nameEntry, 1, 0, 2, 1);

    // Row 1: COM Port dropdown + Refresh button
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Port:"), 0, 1, 1, 1);
    GtkStringList *ports = getAvailablePortsList();
    // Ensure the project's currently saved port appears in the dropdown and is selected
    guint selectedIdx = 0;
    gboolean foundPort = FALSE;
    guint nPorts = g_list_model_get_n_items(G_LIST_MODEL(ports));
    for (guint i = 0; i < nPorts; i++) {
        if (g_strcmp0(gtk_string_list_get_string(ports, i), currPort) == 0) {
            selectedIdx = i;
            foundPort = TRUE;
            break;
        }
    }
    if (!foundPort && currPort && *currPort) {
        gtk_string_list_append(ports, currPort);
        selectedIdx = nPorts;
    }

    mpd->portDropDown = gtk_drop_down_new(G_LIST_MODEL(ports), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mpd->portDropDown), selectedIdx);
    gtk_widget_set_hexpand(mpd->portDropDown, TRUE);
    gtk_grid_attach(GTK_GRID(grid), mpd->portDropDown, 1, 1, 1, 1);

    GtkWidget *refreshBtn = gtk_button_new_with_label("Refresh");
    gtk_widget_add_css_class(refreshBtn, "secondary-btn");
    g_signal_connect(refreshBtn, "clicked", G_CALLBACK(onManageProjectRefreshPorts), mpd);
    gtk_grid_attach(GTK_GRID(grid), refreshBtn, 2, 1, 1, 1);

    gtk_box_append(GTK_BOX(vbox), grid);

    // Right-aligned Cancel and Save Changes buttons
    GtkWidget *btnBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btnBox, GTK_ALIGN_END);

    GtkWidget *cancelBtn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancelBtn, "secondary-btn");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(onCancelManageProject), mpd);
    gtk_box_append(GTK_BOX(btnBox), cancelBtn);

    GtkWidget *saveBtn = gtk_button_new_with_label("Save Changes");
    gtk_widget_add_css_class(saveBtn, "primary-btn");
    g_signal_connect(saveBtn, "clicked", G_CALLBACK(onSaveManageProject), mpd);
    gtk_box_append(GTK_BOX(btnBox), saveBtn);

    gtk_box_append(GTK_BOX(vbox), btnBox);
    gtk_window_set_child(GTK_WINDOW(mpd->dialog), vbox);
    gtk_window_present(GTK_WINDOW(mpd->dialog));

    g_free(currName);
    g_free(currPort);
}

// Opens the modal "New Project" dialog window
static void onNewProject(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    NewProjectDialog *npd = g_new0(NewProjectDialog, 1);
    npd->fm = fm;

    // Create a modal window centered on top of the main Node485 Studio window
    npd->dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(npd->dialog), "New Project");
    gtk_window_set_transient_for(GTK_WINDOW(npd->dialog), fm->window);
    gtk_window_set_modal(GTK_WINDOW(npd->dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(npd->dialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(npd->dialog), 440, -1);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);

    // Row 0: Project Name
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Project Name:"), 0, 0, 1, 1);
    npd->nameEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(npd->nameEntry), "e.g. SolarMonitor");
    gtk_widget_set_hexpand(npd->nameEntry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), npd->nameEntry, 1, 0, 2, 1);

    // Row 1: Parent Folder + Browse button
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Location:"), 0, 1, 1, 1);
    npd->locationEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(npd->locationEntry), g_get_home_dir());
    gtk_grid_attach(GTK_GRID(grid), npd->locationEntry, 1, 1, 1, 1);

    GtkWidget *browseBtn = gtk_button_new_with_label("Browse...");
    gtk_widget_add_css_class(browseBtn, "secondary-btn");
    g_signal_connect(browseBtn, "clicked", G_CALLBACK(onBrowseLocationClicked), npd);
    gtk_grid_attach(GTK_GRID(grid), browseBtn, 2, 1, 1, 1);

    // Row 2: COM Port dropdown + Refresh button
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Port:"), 0, 2, 1, 1);
    GtkStringList *ports = getAvailablePortsList();
    npd->portDropDown = gtk_drop_down_new(G_LIST_MODEL(ports), NULL);
    gtk_widget_set_hexpand(npd->portDropDown, TRUE);
    gtk_grid_attach(GTK_GRID(grid), npd->portDropDown, 1, 2, 1, 1);

    GtkWidget *refreshBtn = gtk_button_new_with_label("Refresh");
    gtk_widget_add_css_class(refreshBtn, "secondary-btn");
    g_signal_connect(refreshBtn, "clicked", G_CALLBACK(onRefreshPortsClicked), npd);
    gtk_grid_attach(GTK_GRID(grid), refreshBtn, 2, 2, 1, 1);

    gtk_box_append(GTK_BOX(vbox), grid);

    // Right-aligned Cancel and Create buttons
    GtkWidget *btnBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btnBox, GTK_ALIGN_END);

    GtkWidget *cancelBtn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancelBtn, "secondary-btn");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(onCancelNewProject), npd);
    gtk_box_append(GTK_BOX(btnBox), cancelBtn);

    GtkWidget *createBtn = gtk_button_new_with_label("Create Project");
    gtk_widget_add_css_class(createBtn, "primary-btn");
    g_signal_connect(createBtn, "clicked", G_CALLBACK(onCreateNewProject), npd);
    gtk_box_append(GTK_BOX(btnBox), createBtn);

    gtk_box_append(GTK_BOX(vbox), btnBox);
    gtk_window_set_child(GTK_WINDOW(npd->dialog), vbox);
    gtk_window_present(GTK_WINDOW(npd->dialog));
}

// Triggered by "Open Project" in the File menu
static void onOpenProject(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    fileManagerOpenFolderDialog(fm);
}

// Triggered by "New Dashboard" in the File menu
static void onNewDashboard(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    AppState *state = (AppState *)user_data;
    NewDashboardDialog *ndd = g_new0(NewDashboardDialog, 1);
    ndd->state = state;

    ndd->dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(ndd->dialog), "New Dashboard");
    gtk_window_set_transient_for(GTK_WINDOW(ndd->dialog), state->fm->window);
    gtk_window_set_modal(GTK_WINDOW(ndd->dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(ndd->dialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(ndd->dialog), 360, -1);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Dashboard Name:"));
    ndd->nameEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ndd->nameEntry), "e.g. Overview");
    gtk_widget_set_hexpand(ndd->nameEntry, TRUE);
    gtk_box_append(GTK_BOX(row), ndd->nameEntry);
    gtk_box_append(GTK_BOX(vbox), row);

    GtkWidget *btnBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btnBox, GTK_ALIGN_END);

    GtkWidget *cancelBtn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancelBtn, "secondary-btn");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(onCancelNewDashboard), ndd);
    gtk_box_append(GTK_BOX(btnBox), cancelBtn);

    GtkWidget *createBtn = gtk_button_new_with_label("Create");
    gtk_widget_add_css_class(createBtn, "primary-btn");
    g_signal_connect(createBtn, "clicked", G_CALLBACK(onCreateNewDashboard), ndd);
    gtk_box_append(GTK_BOX(btnBox), createBtn);

    gtk_box_append(GTK_BOX(vbox), btnBox);
    gtk_window_set_child(GTK_WINDOW(ndd->dialog), vbox);
    gtk_window_present(GTK_WINDOW(ndd->dialog));
}

// Triggered by "Save Project" in the File menu (saves ALL currently open dashboards)
static void onSaveProject(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    AppState *state = (AppState *)user_data;
    if (dashboardManagerSaveAll(state->dm)) {
        fileManagerRefresh(state->fm);
    }
}

// Triggered by the "Manage Modules" header button
static void onManageModulesClicked(GtkButton *button, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    openManageModulesWindow(fm->window, fm);
}

// Triggered by the "Save" header button (saves ONLY the active dashboard tab)
static void onSaveClicked(GtkButton *button, gpointer user_data) {
    AppState *state = (AppState *)user_data;
    if (dashboardManagerSaveActive(state->dm)) {
        fileManagerRefresh(state->fm);
    }
}

static const char *statusToString(ModulePollStatus status) {
    switch (status) {
        case STATUS_VERIFIED:   return "Verified";
        case STATUS_UNVERIFIED: return "Unverified";
        default:                return "No Data";
    }
}

static const char *statusToCssClass(ModulePollStatus status) {
    switch (status) {
        case STATUS_VERIFIED:   return "status-verified";
        case STATUS_UNVERIFIED: return "status-unverified";
        default:                return "status-nodata";
    }
}

static char *getActiveProjectPort(FileManager *fm) {
    char *projectDir = findActiveProjectRoot(fm);
    if (!projectDir) return NULL;

    char *nsprPath = findNsprFileInDir(projectDir);
    g_free(projectDir);
    if (!nsprPath) return NULL;

    char *port = NULL;
    char *contents = NULL;
    if (g_file_get_contents(nsprPath, &contents, NULL, NULL)) {
        char **lines = g_strsplit(contents, "\n", -1);
        for (int i = 0; lines[i] != NULL; i++) {
            g_strstrip(lines[i]);
            if (g_str_has_prefix(lines[i], "port=")) {
                port = g_strdup(lines[i] + 5);
                break;
            }
        }
        g_strfreev(lines);
        g_free(contents);
    }
    g_free(nsprPath);
    return port;
}

static gboolean openProjectModbus(AppState *state) {
    if (state->modbusCtx) {
        modbus_close(state->modbusCtx);
        modbus_free(state->modbusCtx);
        state->modbusCtx = NULL;
    }
    g_free(state->activePort);
    state->activePort = NULL;

    char *port = getActiveProjectPort(state->fm);
    if (!port || !*port) {
        g_free(port);
        g_print("No project COM port configured.\n");
        return FALSE;
    }

    // libmodbus on Windows needs \\.\ prefix for COM10 and higher
    char *devPath = NULL;
#ifdef _WIN32
    if (g_str_has_prefix(port, "COM") && atoi(port + 3) >= 10) {
        devPath = g_strdup_printf("\\\\.\\%s", port);
    } else {
        devPath = g_strdup(port);
    }
#else
    devPath = g_strdup(port);
#endif

    // Default Node485 baud rate: 9600 (change here if your firmware uses 19200/115200)
    state->modbusCtx = setupContext(devPath, 9600);
    g_free(devPath);

    if (!state->modbusCtx) {
        g_free(port);
        return FALSE;
    }

    // Keep UI responsive if a module is offline (0.5s response timeout)
    modbus_set_response_timeout(state->modbusCtx, 0, 500000);
    state->activePort = port;
    return TRUE;
}

static void closeProjectModbus(AppState *state) {
    if (state->modbusCtx) {
        modbus_close(state->modbusCtx);
        modbus_free(state->modbusCtx);
        state->modbusCtx = NULL;
    }
    g_free(state->activePort);
    state->activePort = NULL;
}

// Loads all currently saved .nin modules from <project>/modules/ into state->modules
static void loadModulesForPolling(AppState *state) {
    g_free(state->modules);
    state->modules = NULL;
    state->moduleCount = 0;

    char *projectRoot = findActiveProjectRoot(state->fm);
    if (!projectRoot) return;

    char *modulesDir = g_build_filename(projectRoot, "modules", NULL);
    g_free(projectRoot);

    GDir *dir = g_dir_open(modulesDir, 0, NULL);
    if (!dir) {
        g_free(modulesDir);
        return;
    }

    const char *filename;
    while ((filename = g_dir_read_name(dir)) != NULL) {
        if (!g_str_has_suffix(filename, EXT_MODULE)) continue;

        char *fullPath = g_build_filename(modulesDir, filename, NULL);
        char *contents = NULL;
        if (g_file_get_contents(fullPath, &contents, NULL, NULL)) {
            PolledModule mod;
            memset(&mod, 0, sizeof(mod));
            g_strlcpy(mod.name, filename, MAX_SLAVE_NAME);
            mod.slaveID = 1;
            mod.timeInterval = 60.0f;
            mod.status = STATUS_NO_DATA;
            mod.hasEverResponded = FALSE;

            char **lines = g_strsplit(contents, "\n", -1);
            for (int i = 0; lines[i] != NULL; i++) {
                g_strstrip(lines[i]);
                if (g_str_has_prefix(lines[i], "name=")) {
                    g_strlcpy(mod.name, lines[i] + 5, MAX_SLAVE_NAME);
                } else if (g_str_has_prefix(lines[i], "id=")) {
                    mod.slaveID = atoi(lines[i] + 3);
                } else if (g_str_has_prefix(lines[i], "timeInterval=")) {
                    mod.timeInterval = (float)atof(lines[i] + 13);
                }
            }
            g_strfreev(lines);
            g_free(contents);

            state->modules = g_realloc(state->modules, sizeof(PolledModule) * (state->moduleCount + 1));
            state->modules[state->moduleCount++] = mod;
        }
        g_free(fullPath);
    }

    g_dir_close(dir);
    g_free(modulesDir);
}

// Rebuilds the rows inside the Status dialog if it is currently open
static void refreshStatusDialog(AppState *state) {
    if (!state->statusGrid) return;

    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(state->statusGrid)) != NULL) {
        gtk_grid_remove(GTK_GRID(state->statusGrid), child);
    }

    if (state->moduleCount == 0) {
        GtkWidget *empty = gtk_label_new("No saved modules found.");
        gtk_grid_attach(GTK_GRID(state->statusGrid), empty, 0, 0, 3, 1);
        return;
    }

    gtk_grid_attach(GTK_GRID(state->statusGrid), gtk_label_new("Module"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(state->statusGrid), gtk_label_new("ID"),     1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(state->statusGrid), gtk_label_new("Status"), 2, 0, 1, 1);

    for (int i = 0; i < state->moduleCount; i++) {
        PolledModule *m = &state->modules[i];

        GtkWidget *nameLbl = gtk_label_new(m->name);
        gtk_widget_set_halign(nameLbl, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(state->statusGrid), nameLbl, 0, i + 1, 1, 1);

        char *idStr = g_strdup_printf("%d", m->slaveID);
        GtkWidget *idLbl = gtk_label_new(idStr);
        gtk_grid_attach(GTK_GRID(state->statusGrid), idLbl, 1, i + 1, 1, 1);
        g_free(idStr);

        GtkWidget *statusLbl = gtk_label_new(statusToString(m->status));
        gtk_widget_add_css_class(statusLbl, statusToCssClass(m->status));
        gtk_grid_attach(GTK_GRID(state->statusGrid), statusLbl, 2, i + 1, 1, 1);
    }
}

static void onClosePopupClicked(GtkButton *btn, gpointer userData) {
    (void)btn;
    gtk_window_destroy(GTK_WINDOW(userData));
}

// Non-blocking popup listing modules that didn't respond (polling keeps running)
static void showUnresponsivePopup(AppState *state, GString *missingList) {
    GtkWidget *dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Unresponsive Modules");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), state->fm->window);
    gtk_window_set_modal(GTK_WINDOW(dialog), FALSE); // Doesn't pause/stop anything
    gtk_window_set_default_size(GTK_WINDOW(dialog), 360, -1);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    char *msg = g_strdup_printf(
        "The following modules did not respond to the last poll:\n\n%s",
        missingList->str
    );
    GtkWidget *lbl = gtk_label_new(msg);
    gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(vbox), lbl);
    g_free(msg);

    GtkWidget *closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(closeBtn, "secondary-btn");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(onClosePopupClicked), dialog);
    gtk_box_append(GTK_BOX(vbox), closeBtn);

    gtk_window_set_child(GTK_WINDOW(dialog), vbox);
    gtk_window_present(GTK_WINDOW(dialog));
}

// CSV-ready hook: every successful poll passes the timestamped reading here
static void onModuleSampleReady(const PolledModule *m) {
    // Print to console for immediate hardware testing
    g_print("[%lld] %s (ID %d): r0=%u r1=%u r2=%u r3=%u r4=%u r5=%u\n",
            (long long)m->lastPollTime,
            m->name, m->slaveID,
            m->registers[0], m->registers[1], m->registers[2],
            m->registers[3], m->registers[4], m->registers[5]);

    // Later, append a CSV row here:
    // timestamp,name,slaveID,reg0,reg1,reg2,reg3,reg4,reg5
}

static gboolean pollSingleModule(AppState *state, PolledModule *m) {
    if (!state->modbusCtx) return FALSE;

    struct slave temp;
    memset(&temp, 0, sizeof(temp));
    temp.slaveID = m->slaveID;
    g_strlcpy(temp.name, m->name, MAX_SLAVE_NAME);
    temp.timeInterval = m->timeInterval;

    if (readSlaveStatus(state->modbusCtx, &temp) != 0) {
        m->lastPollOk = FALSE;
        return FALSE;
    }

    memcpy(m->registers, temp.slaveRegister, sizeof(m->registers));
    m->lastPollTime = g_get_real_time() / G_USEC_PER_SEC;
    m->lastPollOk = TRUE;
    onModuleSampleReady(m);
    return TRUE;
}

static gboolean runPollCycle(gpointer userData) {
    AppState *state = (AppState *)userData;
    if (!state->isPolling) return G_SOURCE_REMOVE;

    GString *unresponsive = g_string_new("");

    for (int i = 0; i < state->moduleCount; i++) {
        PolledModule *m = &state->modules[i];
        gboolean gotData = pollSingleModule(state, m);

        if (gotData) {
            m->hasEverResponded = TRUE;
            m->status = STATUS_VERIFIED;
        } else {
            m->status = m->hasEverResponded ? STATUS_UNVERIFIED : STATUS_NO_DATA;
            g_string_append_printf(unresponsive, "• %s (ID %d)\n", m->name, m->slaveID);
        }
    }

    refreshStatusDialog(state);

    if (unresponsive->len > 0) {
        showUnresponsivePopup(state, unresponsive);
    }
    g_string_free(unresponsive, TRUE);

    return G_SOURCE_CONTINUE;
}

static void onStatusDialogDestroyed(GtkWidget *widget, gpointer userData) {
    (void)widget;
    AppState *state = (AppState *)userData;
    state->statusDialog = NULL;
    state->statusGrid = NULL;
}

static void openStatusDialog(AppState *state) {
    // Reload module list if we aren't currently polling
    if (!state->isPolling) {
        loadModulesForPolling(state);
    }

    if (state->statusDialog) {
        refreshStatusDialog(state);
        gtk_window_present(GTK_WINDOW(state->statusDialog));
        return;
    }

    state->statusDialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(state->statusDialog), "Module Status");
    gtk_window_set_transient_for(GTK_WINDOW(state->statusDialog), state->fm->window);
    gtk_window_set_modal(GTK_WINDOW(state->statusDialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(state->statusDialog), 420, 300);
    g_signal_connect(state->statusDialog, "destroy", G_CALLBACK(onStatusDialogDestroyed), state);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    GtkWidget *scroller = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroller, TRUE);
    state->statusGrid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(state->statusGrid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(state->statusGrid), 20);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), state->statusGrid);
    gtk_box_append(GTK_BOX(vbox), scroller);

    GtkWidget *closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(closeBtn, "secondary-btn");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(onClosePopupClicked), state->statusDialog);
    gtk_box_append(GTK_BOX(vbox), closeBtn);

    gtk_window_set_child(GTK_WINDOW(state->statusDialog), vbox);
    refreshStatusDialog(state);
    gtk_window_present(GTK_WINDOW(state->statusDialog));
}

// Callback for ribbon buttons (passes AppState via g_object_set_data on the button)
static void onRibbonToolClicked(GtkButton *button, gpointer user_data) {
    const char *toolName = (const char *)user_data;
    AppState *state = (AppState *)g_object_get_data(G_OBJECT(button), "app-state");

    if (state) {
        if (g_strcmp0(toolName, "Start Polling") == 0) {
            if (!state->isPolling) {
                loadModulesForPolling(state);

                // Open the project's COM port before starting the poll loop
                if (!openProjectModbus(state)) {
                    g_print("Could not open ModBus port. Check Project Port and cable.\n");
                    return;
                }

                state->isPolling = TRUE;
                gtk_widget_set_sensitive(state->startBtn, FALSE);
                gtk_widget_set_sensitive(state->stopBtn, TRUE);

                // Immediately poll once on Start
                runPollCycle(state);
                // Then repeat every 60s
                state->pollTimerId = g_timeout_add_seconds(60, runPollCycle, state);
            }
            return;
        }
        if (g_strcmp0(toolName, "Stop Polling") == 0) {
            if (state->isPolling) {
                state->isPolling = FALSE;
                if (state->pollTimerId > 0) {
                    g_source_remove(state->pollTimerId);
                    state->pollTimerId = 0;
                }

                // Close the COM port when polling stops
                closeProjectModbus(state);

                gtk_widget_set_sensitive(state->startBtn, TRUE);
                gtk_widget_set_sensitive(state->stopBtn, FALSE);
            }
            return;
        }
        if (g_strcmp0(toolName, "Module Status") == 0) {
            openStatusDialog(state);
            return;
        }
        if (g_strcmp0(toolName, "Status Text") == 0) {
            dashboardManagerSetTool(state->dm, TOOL_STATUS_TEXT);
            return;
        }
    }

    g_print("Ribbon tool clicked: %s\n", toolName);
}

// Placeholder callback for ribbon dropdown menu items
static void onRibbonMenuAction(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    const char *toolName = (const char *)user_data;
    g_print("Ribbon menu item selected: %s\n", toolName);
}

// Placeholder callback for the Snap To Grid check button
static void onSnapToGridToggled(GtkCheckButton *check, gpointer user_data) {
    gboolean active = gtk_check_button_get_active(check);
    g_print("Snap to Grid: %s\n", active ? "ON" : "OFF");
}

// Helper: creates an Inventor-style vertical button (icon on top, label underneath)
static GtkWidget *createRibbonButton(const char *label, const char *iconName, const char *toolId) {
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "ribbon-btn");

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_halign(vbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(vbox, GTK_ALIGN_CENTER);

    GtkWidget *icon = gtk_image_new_from_icon_name(iconName);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 24);
    gtk_box_append(GTK_BOX(vbox), icon);

    GtkWidget *text = gtk_label_new(label);
    gtk_widget_add_css_class(text, "ribbon-btn-label");
    gtk_box_append(GTK_BOX(vbox), text);

    gtk_button_set_child(GTK_BUTTON(btn), vbox);
    g_signal_connect(btn, "clicked", G_CALLBACK(onRibbonToolClicked), (gpointer)toolId);

    return btn;
}

// Helper: creates an Inventor-style dropdown button (icon on top, label + arrow below)
static GtkWidget *createRibbonMenuButton(
    GtkWidget *ownerWidget,
    const char *groupName,
    const char *label,
    const char *iconName,
    const char **itemLabels,
    const char **itemIds,
    int itemCount
) {
    GSimpleActionGroup *group = g_simple_action_group_new();
    GMenu *menu = g_menu_new();

    for (int i = 0; i < itemCount; i++) {
        char *actionName = g_strdup_printf("item-%d", i);
        char *fullAction = g_strdup_printf("%s.%s", groupName, actionName);

        GSimpleAction *action = g_simple_action_new(actionName, NULL);
        g_signal_connect(action, "activate", G_CALLBACK(onRibbonMenuAction), (gpointer)itemIds[i]);
        g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(action));
        g_object_unref(action);

        g_menu_append(menu, itemLabels[i], fullAction);
        g_free(fullAction);
        g_free(actionName);
    }

    gtk_widget_insert_action_group(ownerWidget, groupName, G_ACTION_GROUP(group));
    g_object_unref(group);

    GtkWidget *menuBtn = gtk_menu_button_new();
    gtk_widget_add_css_class(menuBtn, "ribbon-btn");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menuBtn), G_MENU_MODEL(menu));
    g_object_unref(menu);

    GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(menuBtn));
    gtk_popover_set_has_arrow(popover, FALSE);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_halign(vbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(vbox, GTK_ALIGN_CENTER);

    GtkWidget *icon = gtk_image_new_from_icon_name(iconName);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 24);
    gtk_box_append(GTK_BOX(vbox), icon);

    GtkWidget *text = gtk_label_new(label);
    gtk_widget_add_css_class(text, "ribbon-btn-label");
    gtk_box_append(GTK_BOX(vbox), text);

    gtk_menu_button_set_child(GTK_MENU_BUTTON(menuBtn), vbox);
    return menuBtn;
}

// Helper: wraps a row of buttons into a labeled ribbon section with a right divider
static GtkWidget *createRibbonSection(const char *sectionTitle, GtkWidget **buttonsBoxOut) {
    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(section, "ribbon-section");

    GtkWidget *buttonsBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_vexpand(buttonsBox, TRUE);
    gtk_widget_set_valign(buttonsBox, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(section), buttonsBox);

    GtkWidget *titleLabel = gtk_label_new(sectionTitle);
    gtk_widget_add_css_class(titleLabel, "ribbon-section-title");
    gtk_widget_set_halign(titleLabel, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(section), titleLabel);

    *buttonsBoxOut = buttonsBox;
    return section;
}

// create the top Inventor-style ribbon
static GtkWidget *createTopBar(AppState *state) {
    GtkWidget *scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    // Keep the ribbon tight around the buttons instead of stretching vertically
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
    gtk_widget_set_vexpand(scroller, FALSE);
    gtk_widget_set_valign(scroller, GTK_ALIGN_START);

    GtkWidget *topBar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(topBar, "toolbar");
    gtk_widget_set_vexpand(topBar, FALSE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), topBar);

    GtkWidget *box = NULL;

    // 1. Polling
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Polling", &box));
    state->startBtn = createRibbonButton("Start", "media-playback-start-symbolic", "Start Polling");
    g_object_set_data(G_OBJECT(state->startBtn), "app-state", state);
    gtk_box_append(GTK_BOX(box), state->startBtn);

    state->stopBtn = createRibbonButton("Stop", "media-playback-stop-symbolic", "Stop Polling");
    g_object_set_data(G_OBJECT(state->stopBtn), "app-state", state);
    gtk_widget_set_sensitive(state->stopBtn, FALSE); // Grayed out until Start is pressed
    gtk_box_append(GTK_BOX(box), state->stopBtn);

    GtkWidget *statusBtn = createRibbonButton("Status", "network-transmit-receive-symbolic", "Module Status");
    g_object_set_data(G_OBJECT(statusBtn), "app-state", state);
    gtk_box_append(GTK_BOX(box), statusBtn);

    // 2. Gauges (Data Log, Dial, Numeric Readout, Level Bar)
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Gauges", &box));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Data Log", "view-list-symbolic", "Data Log"));

    const char *dialLabels[] = { "With Ranges", "Without Ranges" };
    const char *dialIds[]    = { "Dial (With Ranges)", "Dial (Without Ranges)" };
    gtk_box_append(GTK_BOX(box), createRibbonMenuButton(
        topBar, "dial", "Dial", "alarm-symbolic", dialLabels, dialIds, 2
    ));

    gtk_box_append(GTK_BOX(box), createRibbonButton("Value Box", "view-paged-symbolic", "Numeric Readout"));

    const char *barLabels[] = { "With Intervals", "Without Intervals" };
    const char *barIds[]    = { "Level Bar (With Intervals)", "Level Bar (Without Intervals)" };
    gtk_box_append(GTK_BOX(box), createRibbonMenuButton(
        topBar, "levelbar", "Level Bar", "view-sort-ascending-symbolic", barLabels, barIds, 2
    ));

    // 3. Indicators (conditional rules)
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Indicators", &box));
    GtkWidget *statusTextBtn = createRibbonButton("Status Text", "dialog-information-symbolic", "Status Text");
    g_object_set_data(G_OBJECT(statusTextBtn), "app-state", state);
    gtk_box_append(GTK_BOX(box), statusTextBtn);

    gtk_box_append(GTK_BOX(box), createRibbonButton("Rectangle",   "object-select-symbolic",      "Status Rectangle"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Circle",      "media-record-symbolic",       "Status Circle"));

    // 4. Graphs
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Graphs", &box));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Line Graph", "go-up-symbolic",         "Line Graph"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Bar Chart",  "view-continuous-symbolic", "Bar Chart"));

    // 5. Text
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Text", &box));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Text",        "insert-text-symbolic",     "Text"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Text Leader", "mail-forward-symbolic",    "Text Leader"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Label Box",   "edit-select-all-symbolic", "Label Box"));

    // 6. Canvas
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Canvas", &box));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Background", "preferences-desktop-wallpaper-symbolic", "Adjust Background"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Image",      "insert-image-symbolic",                  "Insert Image"));

    GtkWidget *snapCheck = gtk_check_button_new_with_label("Snap to\nGrid");
    gtk_widget_add_css_class(snapCheck, "ribbon-check");
    g_signal_connect(snapCheck, "toggled", G_CALLBACK(onSnapToGridToggled), NULL);
    gtk_box_append(GTK_BOX(box), snapCheck);

    // 7. Assets
    gtk_box_append(GTK_BOX(topBar), createRibbonSection("Assets", &box));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Add Asset",    "list-add-symbolic",    "Add Asset"));
    gtk_box_append(GTK_BOX(box), createRibbonButton("Remove Asset", "list-remove-symbolic", "Remove Asset"));

    return scroller;
}

// create the resizable left sidebar with the file/folder explorer
static GtkWidget *createSidebar(FileManager *fm) {
    // vertical box stacks sidebar items from top to bottom
    GtkWidget *sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(sidebar, "sidebar");

    // set a minimum width so the sidebar doesn't collapse too tiny when dragged
    gtk_widget_set_size_request(sidebar, 180, -1);

    // section header above the root folder name (like VS Code's "EXPLORER")
    GtkWidget *sectionTitle = gtk_label_new("PROJECT"); // change to "EXPLORER", "FILES", etc.
    gtk_widget_set_halign(sectionTitle, GTK_ALIGN_START);
    gtk_widget_add_css_class(sectionTitle, "sidebar-title");
    gtk_box_append(GTK_BOX(sidebar), sectionTitle);

    // embed the FileManager widget (folder name header + scrollable file list)
    GtkWidget *fileWidget = fileManagerGetSidebarWidget(fm);
    gtk_box_append(GTK_BOX(sidebar), fileWidget);

    return sidebar;
}

// create the main workspace area with a tabbed GtkNotebook for dashboards
static GtkWidget *createWorkspace(AppState *state) {
    GtkWidget *workspace = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(workspace, "workspace-canvas");
    gtk_widget_set_hexpand(workspace, TRUE);
    gtk_widget_set_vexpand(workspace, TRUE);

    gtk_box_append(GTK_BOX(workspace), state->dm->notebook);

    return workspace;
}

// assemble the main layout: top ribbon + resizable left sidebar + tabbed workspace
static GtkWidget *createMainLayout(AppState *state) {
    GtkWidget *rootBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *topBar = createTopBar(state);
    gtk_box_append(GTK_BOX(rootBox), topBar);

    GtkWidget *splitPane = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(splitPane, TRUE);
    gtk_paned_set_position(GTK_PANED(splitPane), 220);

    GtkWidget *sidebar = createSidebar(state->fm);
    gtk_paned_set_start_child(GTK_PANED(splitPane), sidebar);
    gtk_paned_set_resize_start_child(GTK_PANED(splitPane), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(splitPane), FALSE);

    GtkWidget *workspace = createWorkspace(state);
    gtk_paned_set_end_child(GTK_PANED(splitPane), workspace);
    gtk_paned_set_resize_end_child(GTK_PANED(splitPane), TRUE);
    gtk_paned_set_shrink_end_child(GTK_PANED(splitPane), FALSE);

    gtk_box_append(GTK_BOX(rootBox), splitPane);
    return rootBox;
}

// Edge-style window control callbacks
static void onWinMinimize(GtkButton *btn, gpointer userData) {
    (void)btn;
    gtk_window_minimize(GTK_WINDOW(userData));
}

static void onWinToggleMaximize(GtkButton *btn, gpointer userData) {
    (void)btn;
    GtkWindow *win = GTK_WINDOW(userData);
    if (gtk_window_is_maximized(win)) {
        gtk_window_unmaximize(win);
    } else {
        gtk_window_maximize(win);
    }
}

static void onWinClose(GtkButton *btn, gpointer userData) {
    (void)btn;
    gtk_window_close(GTK_WINDOW(userData));
}

// Keep the middle button icon synced with maximized/restored state
static void onWindowMaximizedChanged(GObject *obj, GParamSpec *pspec, gpointer userData) {
    (void)pspec;
    GtkWindow *win = GTK_WINDOW(obj);
    GtkImage *icon = GTK_IMAGE(userData);
    if (gtk_window_is_maximized(win)) {
        gtk_image_set_from_file(icon, "UI/assets/win-restore.svg");
    } else {
        gtk_image_set_from_file(icon, "UI/assets/win-max.svg");
    }
}

// Build the custom titlebar with the Node485 logo, File dropdown, Manage Modules, Save, and Edge-style window controls
static GtkWidget *createHeaderBar(GtkWidget *window, AppState *state) {
    GtkWidget *headerBar = gtk_header_bar_new();
    // Hide GTK's tiny built-in minimize/maximize/close icons
    gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(headerBar), FALSE);

    // Small Inventor-style Node485 logo in the top-left corner
    GtkWidget *logo = gtk_image_new_from_file("UI/assets/nodeLogo.svg");
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 28);
    gtk_widget_add_css_class(logo, "app-logo");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), logo);

    GSimpleActionGroup *fileGroup = g_simple_action_group_new();
    const GActionEntry fileEntries[] = {
        { "new-project",    onNewProject,    NULL, NULL, NULL },
        { "open-project",   onOpenProject,   NULL, NULL, NULL },
        { "manage-project", onManageProject, NULL, NULL, NULL },
    };

    g_action_map_add_action_entries(G_ACTION_MAP(fileGroup), fileEntries, G_N_ELEMENTS(fileEntries), state->fm);

    GSimpleAction *newDashAction = g_simple_action_new("new-dashboard", NULL);
    g_signal_connect(newDashAction, "activate", G_CALLBACK(onNewDashboard), state);
    g_action_map_add_action(G_ACTION_MAP(fileGroup), G_ACTION(newDashAction));
    g_object_unref(newDashAction);

    GSimpleAction *saveProjAction = g_simple_action_new("save-project", NULL);
    g_signal_connect(saveProjAction, "activate", G_CALLBACK(onSaveProject), state);
    g_action_map_add_action(G_ACTION_MAP(fileGroup), G_ACTION(saveProjAction));
    g_object_unref(saveProjAction);

    gtk_widget_insert_action_group(window, "file", G_ACTION_GROUP(fileGroup));
    g_object_unref(fileGroup);

    GMenu *fileMenu = g_menu_new();
    g_menu_append(fileMenu, "New Project",    "file.new-project");
    g_menu_append(fileMenu, "Open Folder",    "file.open-project");
    g_menu_append(fileMenu, "Manage Project", "file.manage-project");
    g_menu_append(fileMenu, "New Dashboard",  "file.new-dashboard");
    g_menu_append(fileMenu, "Save Project",   "file.save-project");

    GtkWidget *fileBtn = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(fileBtn), "File");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(fileBtn), G_MENU_MODEL(fileMenu));

    GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(fileBtn));
    gtk_popover_set_has_arrow(popover, FALSE);
    gtk_widget_set_halign(GTK_WIDGET(popover), GTK_ALIGN_START);

    gtk_widget_add_css_class(fileBtn, "accent-tab");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), fileBtn);
    g_object_unref(fileMenu);

    GtkWidget *manageModulesBtn = gtk_button_new_with_label("Manage Modules");
    gtk_widget_add_css_class(manageModulesBtn, "secondary-btn");
    g_signal_connect(manageModulesBtn, "clicked", G_CALLBACK(onManageModulesClicked), state->fm);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), manageModulesBtn);

    GtkWidget *saveBtn = gtk_button_new_with_label("Save");
    gtk_widget_add_css_class(saveBtn, "secondary-btn");
    g_signal_connect(saveBtn, "clicked", G_CALLBACK(onSaveClicked), state);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), saveBtn);

    // Custom Edge-style window controls on the right (packed right-to-left)
    GtkWidget *closeBtn = gtk_button_new();
    GtkWidget *closeIcon = gtk_image_new_from_file("UI/assets/win-close.svg");
    gtk_image_set_pixel_size(GTK_IMAGE(closeIcon), 12);
    gtk_button_set_child(GTK_BUTTON(closeBtn), closeIcon);
    gtk_widget_add_css_class(closeBtn, "win-btn");
    gtk_widget_add_css_class(closeBtn, "win-btn-close");
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(onWinClose), window);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(headerBar), closeBtn);

    GtkWidget *maxBtn = gtk_button_new();
    GtkWidget *maxIcon = gtk_image_new_from_file(
        gtk_window_is_maximized(GTK_WINDOW(window))
            ? "UI/assets/win-restore.svg"
            : "UI/assets/win-max.svg"
    );
    gtk_image_set_pixel_size(GTK_IMAGE(maxIcon), 12);
    gtk_button_set_child(GTK_BUTTON(maxBtn), maxIcon);
    gtk_widget_add_css_class(maxBtn, "win-btn");
    g_signal_connect(maxBtn, "clicked", G_CALLBACK(onWinToggleMaximize), window);
    g_signal_connect(window, "notify::maximized", G_CALLBACK(onWindowMaximizedChanged), maxIcon);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(headerBar), maxBtn);

    GtkWidget *minBtn = gtk_button_new();
    GtkWidget *minIcon = gtk_image_new_from_file("UI/assets/win-min.svg");
    gtk_image_set_pixel_size(GTK_IMAGE(minIcon), 12);
    gtk_button_set_child(GTK_BUTTON(minBtn), minIcon);
    gtk_widget_add_css_class(minBtn, "win-btn");
    g_signal_connect(minBtn, "clicked", G_CALLBACK(onWinMinimize), window);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(headerBar), minBtn);

    return headerBar;
}

static void freeAppState(AppState *state) {
    if (!state) return;
    if (state->pollTimerId > 0) {
        g_source_remove(state->pollTimerId);
    }
    closeProjectModbus(state);
    g_free(state->modules);
    dashboardManagerFree(state->dm);
    g_free(state);
}

// Build and display the main application window on startup
static void createWindow(GtkApplication *app, gpointer user_data) {
    loadCSS();

    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Node485 Studio");

    FileManager *fm = fileManagerCreate(GTK_WINDOW(window), NULL);
    g_object_set_data_full(G_OBJECT(window), "file-manager", fm, (GDestroyNotify)fileManagerFree);

    AppState *state = g_new0(AppState, 1);
    state->fm = fm;
    state->dm = dashboardManagerCreate();
    fm->onFileOpen = onSidebarFileOpen;
    fm->onFileOpenData = state;
    g_object_set_data_full(G_OBJECT(window), "app-state", state, (GDestroyNotify)freeAppState);

    GtkWidget *headerBar = createHeaderBar(window, state);
    gtk_window_set_titlebar(GTK_WINDOW(window), headerBar);

    gtk_window_set_default_size(GTK_WINDOW(window), 1000, 650);
    GtkWidget *mainLayout = createMainLayout(state);
    gtk_window_set_child(GTK_WINDOW(window), mainLayout);
    gtk_window_present(GTK_WINDOW(window));
}

// start up GTK application and open window(s)
// call once in main()
int runApplication(void) {
    // track windows and clicks
    GtkApplication *app;

    // store exit code when application closes (0 = clean exit)
    int status;

    // create GTK application object with unique reverse-DNS ID
    app = gtk_application_new("com.node485.studio", G_APPLICATION_DEFAULT_FLAGS);

    // connect the "activate" event (signal) to createWindow() function above
    // does not run createWindow() function, just tells GTK where it is
    g_signal_connect(app, "activate", G_CALLBACK(createWindow), NULL);

    // start GTK event loop and open window
    // waits for button clicks/events until user closes the window
    status = g_application_run(G_APPLICATION(app), 0, NULL);

    // free memory used by GtkApplication object once window is closed
    g_object_unref(app);

    // return the exit code back to main() (0 means it closed cleanly).
    return status;
}