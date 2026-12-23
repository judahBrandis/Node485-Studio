#include "judahUI.h"
#include <gtk/gtk.h>
#include "judahFile.h"
#include "judahTypes.h"
#include "judahModules.h"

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

// Triggered by "Import" in the File menu
static void onImport(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    g_print("Import clicked\n");
}

// Triggered by "New Dashboard" in the File menu
static void onNewDashboard(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    g_print("New Dashboard clicked\n");
}

// Triggered by "Save Project" in the File menu (entire project)
static void onSaveProject(GSimpleAction *action, GVariant *parameter, gpointer user_data) {
    g_print("Save Project clicked\n");
}

// Triggered by the "Manage Modules" header button
static void onManageModulesClicked(GtkButton *button, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    openManageModulesWindow(fm->window, fm);
}

// Triggered by the "Save" header button (active workspace file only)
static void onSaveClicked(GtkButton *button, gpointer user_data) {
    FileManager *fm = (FileManager *)user_data;
    (void)fm;
    g_print("Save clicked\n");
}

// create the top ribbon
static GtkWidget *createTopBar(void) {
    // horizontal box stacks widgets left-to-right with 4px spacing between them
    GtkWidget *topBar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(topBar, "toolbar");

    return topBar;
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

// create the main workspace area (will eventually hold dashboards / 3D views)
static GtkWidget *createWorkspace(void) {
    // vertical box for the main white canvas
    GtkWidget *workspace = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(workspace, "workspace-canvas");

    // tell the workspace to expand and take up all remaining window space
    gtk_widget_set_hexpand(workspace, TRUE);
    gtk_widget_set_vexpand(workspace, TRUE);

    // temporary placeholder label centered in the workspace
    GtkWidget *label = gtk_label_new("Workspace Area");
    gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(label, TRUE);
    gtk_box_append(GTK_BOX(workspace), label);

    return workspace;
}

// assemble the main layout: top ribbon + resizable left sidebar + large workspace
static GtkWidget *createMainLayout(FileManager *fm) {
    // 1. outermost vertical box: stacks the top ribbon above the rest of the app
    GtkWidget *rootBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    // add the top ribbon across the full width of the window
    GtkWidget *topBar = createTopBar();
    gtk_box_append(GTK_BOX(rootBox), topBar);

    // 2. horizontal paned widget: gives you a draggable divider between left and right
    GtkWidget *splitPane = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(splitPane, TRUE); // fill all vertical space below the ribbon
    gtk_paned_set_position(GTK_PANED(splitPane), 220); // starting width of the left sidebar (px)

    // left pane (resizable sidebar)
    GtkWidget *sidebar = createSidebar(fm);
    gtk_paned_set_start_child(GTK_PANED(splitPane), sidebar);
    gtk_paned_set_resize_start_child(GTK_PANED(splitPane), FALSE); // keep sidebar width steady when window resizes
    gtk_paned_set_shrink_start_child(GTK_PANED(splitPane), FALSE); // prevent dragging below minimum width

    // right pane (much bigger workspace)
    GtkWidget *workspace = createWorkspace();
    gtk_paned_set_end_child(GTK_PANED(splitPane), workspace);
    gtk_paned_set_resize_end_child(GTK_PANED(splitPane), TRUE);  // workspace grows/shrinks with the window
    gtk_paned_set_shrink_end_child(GTK_PANED(splitPane), FALSE);

    // attach the split pane beneath the top ribbon
    gtk_box_append(GTK_BOX(rootBox), splitPane);

    return rootBox;
}

// Build the custom titlebar with the File dropdown, Manage Modules, and Save buttons
static GtkWidget *createHeaderBar(GtkWidget *window, FileManager *fm) {
    GtkWidget *headerBar = gtk_header_bar_new();

    // Map short action names to the callback functions above
    GSimpleActionGroup *fileGroup = g_simple_action_group_new();
    const GActionEntry fileEntries[] = {
        { "new-project",   onNewProject,   NULL, NULL, NULL },
        { "open-project",  onOpenProject,  NULL, NULL, NULL },
        { "import",        onImport,       NULL, NULL, NULL },
        { "new-dashboard", onNewDashboard, NULL, NULL, NULL },
        { "save-project",  onSaveProject,  NULL, NULL, NULL },
    };

    // Pass 'fm' as user_data to every callback, then attach the group under "file"
    g_action_map_add_action_entries(G_ACTION_MAP(fileGroup), fileEntries, G_N_ELEMENTS(fileEntries), fm);
    gtk_widget_insert_action_group(window, "file", G_ACTION_GROUP(fileGroup));
    g_object_unref(fileGroup);

    // Create the dropdown menu items in display order
    GMenu *fileMenu = g_menu_new();
    g_menu_append(fileMenu, "New Project",   "file.new-project");
    g_menu_append(fileMenu, "Open Folder",   "file.open-project");
    g_menu_append(fileMenu, "Import",        "file.import");
    g_menu_append(fileMenu, "New Dashboard", "file.new-dashboard");
    g_menu_append(fileMenu, "Save Project",  "file.save-project");

    // Set up the orange "File" dropdown button on the left
    GtkWidget *fileBtn = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(fileBtn), "File");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(fileBtn), G_MENU_MODEL(fileMenu));

    // Turn off the speech-bubble arrow and align the menu to the left edge of "File"
    GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(fileBtn));
    gtk_popover_set_has_arrow(popover, FALSE);
    gtk_widget_set_halign(GTK_WIDGET(popover), GTK_ALIGN_START);

    gtk_widget_add_css_class(fileBtn, "accent-tab");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), fileBtn);
    g_object_unref(fileMenu);

    // Add "Manage Modules" next to "File"
    GtkWidget *manageModulesBtn = gtk_button_new_with_label("Manage Modules");
    gtk_widget_add_css_class(manageModulesBtn, "secondary-btn");
    g_signal_connect(manageModulesBtn, "clicked", G_CALLBACK(onManageModulesClicked), fm);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), manageModulesBtn);

    // Add "Save" next to "Manage Modules"
    GtkWidget *saveBtn = gtk_button_new_with_label("Save");
    gtk_widget_add_css_class(saveBtn, "secondary-btn");
    g_signal_connect(saveBtn, "clicked", G_CALLBACK(onSaveClicked), fm);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(headerBar), saveBtn);

    return headerBar;
}

// Build and display the main application window on startup
static void createWindow(GtkApplication *app, gpointer user_data) {
    loadCSS();

    // Create the main window and set its title
    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Node485 Studio");

    // Initialize the file manager before the UI so both can use it
    FileManager *fm = fileManagerCreate(GTK_WINDOW(window), NULL);
    g_object_set_data_full(G_OBJECT(window), "file-manager", fm, (GDestroyNotify)fileManagerFree);

    // Replace the default OS titlebar with our custom header bar
    GtkWidget *headerBar = createHeaderBar(window, fm);
    gtk_window_set_titlebar(GTK_WINDOW(window), headerBar);

    // Set the starting window size, attach the main layout, and show it
    gtk_window_set_default_size(GTK_WINDOW(window), 1000, 650);
    GtkWidget *mainLayout = createMainLayout(fm);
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