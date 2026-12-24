#ifndef JUDAHD2D_H
#define JUDAHD2D_H

#include <gtk/gtk.h>

typedef enum {
    TOOL_NONE = 0,
    TOOL_STATUS_TEXT
} DashboardTool;

// Represents a single placed Status Text widget on a 2D dashboard canvas
typedef struct {
    double x;
    double y;
    double width;
    double height;
    char *textTemplate;     // Raw text, e.g. "Temperature: %.2ID1.temperature"
    char *colorHex;         // Text color, e.g. "#222222"
    double borderWidth;     // Border thickness in pixels (0 = no border)
    char *borderColorHex;   // Border color, e.g. "#BFBFBF" or "transparent"
    char *fillColorHex;     // Rectangle fill color, e.g. "#FFFFFF" or "transparent"
} StatusTextWidget;

// Represents a single open .d2d dashboard tab in memory
typedef struct {
    char *filePath;         // Target path to the .d2d file on disk
    char *title;            // Display name (filename without path)
    gboolean isPolling;     // TRUE while this dashboard is actively polling
    gboolean isDirty;       // TRUE if there are unsaved in-memory changes
    guint pollSourceId;     // GLib timer ID for background polling (0 if stopped)

    GPtrArray *widgets;     // Array of StatusTextWidget*

    // Drag/placement interaction state
    gboolean isCreating;
    double createStartX, createStartY;
    double createCurrX, createCurrY;

    StatusTextWidget *activeWidget;
    int dragMode;           // 0=none, 1=move, bitmask: 2=left, 4=right, 8=top, 16=bottom
    double dragStartX, dragStartY;
    double origX, origY, origW, origH;

    GtkWidget *pageWidget;  // Root widget inside the GtkNotebook page
    GtkWidget *canvas;      // GtkDrawingArea where widgets are drawn
    GtkWidget *tabLabel;    // Shows title (with "*" if unsaved)
} DashboardTab;

// Holds the workspace notebook and tracks all open tabs
typedef struct {
    GtkWidget *notebook;
    GPtrArray *tabs;        // Array of DashboardTab*
    DashboardTool activeTool;
} DashboardManager;

// Create a new DashboardManager and its GtkNotebook widget (tabs at the top, below the ribbon)
DashboardManager *dashboardManagerCreate(void);

// Open an existing .d2d file from disk in a new tab (or focus it if already open)
void dashboardManagerOpenTab(DashboardManager *dm, const char *filePath);

// Open a brand-new unsaved dashboard tab in memory only (nothing is written to disk until Save)
void dashboardManagerNewTab(DashboardManager *dm, const char *filePath, const char *initialContent);

// Set the active placement tool (e.g., TOOL_STATUS_TEXT) and update the active tab cursor
void dashboardManagerSetTool(DashboardManager *dm, DashboardTool tool);

// Save only the currently active dashboard tab; returns TRUE if a file was written
gboolean dashboardManagerSaveActive(DashboardManager *dm);

// Save all currently open dashboard tabs; returns TRUE if at least one file was written
gboolean dashboardManagerSaveAll(DashboardManager *dm);

// Free the manager and all open tabs (stops polling timers, discards unsaved changes)
void dashboardManagerFree(DashboardManager *dm);

#endif