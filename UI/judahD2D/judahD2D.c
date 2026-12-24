#include "judahD2D.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define RESIZE_MARGIN 7.0
#define MIN_BOX_W     40.0
#define MIN_BOX_H     24.0

// Updates a tab's label ("name.d2d" or "name.d2d *")
static void updateTabLabel(DashboardTab *tab) {
    if (!tab || !tab->tabLabel) return;
    char *text = g_strdup_printf("%s%s", tab->title, tab->isDirty ? " *" : "");
    gtk_label_set_text(GTK_LABEL(tab->tabLabel), text);
    g_free(text);
}

static void markDirty(DashboardTab *tab) {
    if (!tab) return;
    tab->isDirty = TRUE;
    updateTabLabel(tab);
}

static void freeStatusTextWidget(StatusTextWidget *w) {
    if (!w) return;
    g_free(w->textTemplate);
    g_free(w->colorHex);
    g_free(w->borderColorHex);
    g_free(w->fillColorHex);
    g_free(w);
}

// Helper: returns TRUE if a color string represents a clear/transparent color
static gboolean isColorClear(const char *str) {
    if (!str || !*str) return TRUE;
    if (g_ascii_strcasecmp(str, "transparent") == 0) return TRUE;
    if (g_ascii_strcasecmp(str, "clear") == 0) return TRUE;
    if (g_ascii_strcasecmp(str, "none") == 0) return TRUE;
    return FALSE;
}

// Helper: look up the last stored value for a slave ID and field name.
// TODO: Connect this to your live libmodbus slave array later.
static gboolean lookupSlaveValue(int slaveId, const char *field, double *outVal) {
    (void)slaveId;
    if (g_ascii_strcasecmp(field, "temperature") == 0) {
        *outVal = 24.537;
        return TRUE;
    } else if (g_ascii_strcasecmp(field, "humidity") == 0) {
        *outVal = 48.20;
        return TRUE;
    } else if (g_ascii_strcasecmp(field, "voltage") == 0) {
        *outVal = 12.345;
        return TRUE;
    }
    return FALSE;
}

// Replaces tokens like "%.2ID1.temperature" or "ID1.temperature" with live formatted values
static char *formatStatusText(const char *tmpl) {
    if (!tmpl) return g_strdup("");
    GString *out = g_string_new("");
    const char *p = tmpl;

    while (*p) {
        int decimals = 2;
        gboolean hasFormat = FALSE;
        const char *start = p;

        // Optional "%.<N>" prefix
        if (*p == '%' && *(p + 1) == '.' && isdigit((unsigned char)*(p + 2))) {
            decimals = *(p + 2) - '0';
            p += 3;
            hasFormat = TRUE;
        }

        // Expect "ID<digits>.<field>"
        if (g_str_has_prefix(p, "ID") && isdigit((unsigned char)*(p + 2))) {
            const char *idStart = p + 2;
            const char *dot = idStart;
            while (isdigit((unsigned char)*dot)) dot++;

            if (*dot == '.' && isalpha((unsigned char)*(dot + 1))) {
                int slaveId = atoi(idStart);
                const char *fieldStart = dot + 1;
                const char *fieldEnd = fieldStart;
                while (isalnum((unsigned char)*fieldEnd) || *fieldEnd == '_') fieldEnd++;

                char *field = g_strndup(fieldStart, fieldEnd - fieldStart);
                double val = 0.0;
                if (lookupSlaveValue(slaveId, field, &val)) {
                    g_string_append_printf(out, "%.*f", decimals, val);
                } else {
                    g_string_append_printf(out, "N/A");
                }
                g_free(field);
                p = fieldEnd;
                continue;
            }
        }

        // Not a valid token; emit literally
        if (hasFormat) {
            g_string_append_len(out, start, 3);
        } else {
            g_string_append_c(out, *p);
            p++;
        }
    }

    return g_string_free(out, FALSE);
}

// Escapes newlines so multi-line text fits on one key=value line in .d2d
static char *escapeTextForFile(const char *s) {
    if (!s) return g_strdup("");
    GString *out = g_string_new("");
    for (const char *p = s; *p; p++) {
        if (*p == '\n') g_string_append(out, "\\n");
        else if (*p == '\\') g_string_append(out, "\\\\");
        else g_string_append_c(out, *p);
    }
    return g_string_free(out, FALSE);
}

static char *unescapeTextFromFile(const char *s) {
    if (!s) return g_strdup("");
    GString *out = g_string_new("");
    for (const char *p = s; *p; p++) {
        if (*p == '\\' && *(p + 1) == 'n') {
            g_string_append_c(out, '\n');
            p++;
        } else if (*p == '\\' && *(p + 1) == '\\') {
            g_string_append_c(out, '\\');
            p++;
        } else {
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

// Serializes a DashboardTab's widgets to a .d2d file format string
static char *serializeDashboard(DashboardTab *tab) {
    GString *s = g_string_new("version=1\ntype=2d\n");
    for (guint i = 0; i < tab->widgets->len; i++) {
        StatusTextWidget *w = g_ptr_array_index(tab->widgets, i);
        char *escaped = escapeTextForFile(w->textTemplate);
        g_string_append_printf(
            s,
            "\n[StatusText]\n"
            "x=%.1f\n"
            "y=%.1f\n"
            "w=%.1f\n"
            "h=%.1f\n"
            "color=%s\n"
            "borderWidth=%.1f\n"
            "borderColor=%s\n"
            "fillColor=%s\n"
            "text=%s\n",
            w->x, w->y, w->width, w->height,
            w->colorHex ? w->colorHex : "#222222",
            w->borderWidth,
            w->borderColorHex ? w->borderColorHex : "transparent",
            w->fillColorHex ? w->fillColorHex : "transparent",
            escaped
        );
        g_free(escaped);
    }
    return g_string_free(s, FALSE);
}

// Parses a .d2d file's [StatusText] sections into tab->widgets
static void parseDashboardContents(DashboardTab *tab, const char *contents) {
    if (!contents) return;
    char **lines = g_strsplit(contents, "\n", -1);
    StatusTextWidget *curr = NULL;

    for (int i = 0; lines[i] != NULL; i++) {
        char *line = g_strstrip(lines[i]);
        if (g_strcmp0(line, "[StatusText]") == 0) {
            curr = g_new0(StatusTextWidget, 1);
            curr->width = 160;
            curr->height = 50;
            curr->colorHex = g_strdup("#222222");
            curr->borderWidth = 1.0;
            curr->borderColorHex = g_strdup("#BFBFBF");
            curr->fillColorHex = g_strdup("transparent");
            curr->textTemplate = g_strdup("Status Text");
            g_ptr_array_add(tab->widgets, curr);
        } else if (curr) {
            if (g_str_has_prefix(line, "x=")) curr->x = g_ascii_strtod(line + 2, NULL);
            else if (g_str_has_prefix(line, "y=")) curr->y = g_ascii_strtod(line + 2, NULL);
            else if (g_str_has_prefix(line, "w=")) curr->width = g_ascii_strtod(line + 2, NULL);
            else if (g_str_has_prefix(line, "h=")) curr->height = g_ascii_strtod(line + 2, NULL);
            else if (g_str_has_prefix(line, "borderWidth=")) curr->borderWidth = g_ascii_strtod(line + 12, NULL);
            else if (g_str_has_prefix(line, "color=")) {
                g_free(curr->colorHex);
                curr->colorHex = g_strdup(line + 6);
            } else if (g_str_has_prefix(line, "borderColor=")) {
                g_free(curr->borderColorHex);
                curr->borderColorHex = g_strdup(line + 12);
            } else if (g_str_has_prefix(line, "fillColor=")) {
                g_free(curr->fillColorHex);
                curr->fillColorHex = g_strdup(line + 10);
            } else if (g_str_has_prefix(line, "text=")) {
                g_free(curr->textTemplate);
                curr->textTemplate = unescapeTextFromFile(line + 5);
            }
        }
    }

    g_strfreev(lines);
}

// Hit-testing: returns bitmask (2=left, 4=right, 8=top, 16=bottom), 1=inside(move), or 0=outside
static int hitTestWidget(StatusTextWidget *w, double px, double py) {
    if (px < w->x - RESIZE_MARGIN || px > w->x + w->width + RESIZE_MARGIN ||
        py < w->y - RESIZE_MARGIN || py > w->y + w->height + RESIZE_MARGIN) {
        return 0;
    }

    int mode = 0;
    if (px <= w->x + RESIZE_MARGIN) mode |= 2;
    else if (px >= w->x + w->width - RESIZE_MARGIN) mode |= 4;
    if (py <= w->y + RESIZE_MARGIN) mode |= 8;
    else if (py >= w->y + w->height - RESIZE_MARGIN) mode |= 16;

    return mode != 0 ? mode : 1;
}

static StatusTextWidget *findWidgetAt(DashboardTab *tab, double px, double py, int *outMode) {
    for (int i = (int)tab->widgets->len - 1; i >= 0; i--) {
        StatusTextWidget *w = g_ptr_array_index(tab->widgets, i);
        int mode = hitTestWidget(w, px, py);
        if (mode != 0) {
            if (outMode) *outMode = mode;
            return w;
        }
    }
    if (outMode) *outMode = 0;
    return NULL;
}

static void updateCanvasCursor(DashboardTab *tab, const char *cursorName) {
    if (!tab || !tab->canvas) return;
    if (cursorName) {
        GdkCursor *cursor = gdk_cursor_new_from_name(cursorName, NULL);
        gtk_widget_set_cursor(tab->canvas, cursor);
        if (cursor) g_object_unref(cursor);
    } else {
        gtk_widget_set_cursor(tab->canvas, NULL);
    }
}

// Draws all placed Status Text boxes and the active click-drag preview box
static void onCanvasDraw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;

    // White canvas background
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);

    for (guint i = 0; i < tab->widgets->len; i++) {
        StatusTextWidget *w = g_ptr_array_index(tab->widgets, i);

        // 1. Optional fill color inside the rectangle
        if (!isColorClear(w->fillColorHex)) {
            GdkRGBA fillRgba = { 1.0, 1.0, 1.0, 1.0 };
            if (gdk_rgba_parse(&fillRgba, w->fillColorHex)) {
                cairo_set_source_rgba(cr, fillRgba.red, fillRgba.green, fillRgba.blue, fillRgba.alpha);
                cairo_rectangle(cr, w->x, w->y, w->width, w->height);
                cairo_fill(cr);
            }
        }

        // 2. Optional border
        if (w->borderWidth > 0.0 && !isColorClear(w->borderColorHex)) {
            GdkRGBA borderRgba = { 0.75, 0.75, 0.75, 1.0 };
            if (gdk_rgba_parse(&borderRgba, w->borderColorHex)) {
                cairo_set_source_rgba(cr, borderRgba.red, borderRgba.green, borderRgba.blue, borderRgba.alpha);
                cairo_set_line_width(cr, w->borderWidth);
                cairo_rectangle(cr, w->x, w->y, w->width, w->height);
                cairo_stroke(cr);
            }
        }

        // 3. Auto-size font to fit the box width & height
        char *displayText = formatStatusText(w->textTemplate);
        double padX = MAX(6.0, w->borderWidth + 4.0);
        double padY = MAX(4.0, w->borderWidth + 3.0);
        double availW = MAX(1.0, w->width - padX * 2.0);
        double availH = MAX(1.0, w->height - padY * 2.0);

        double fontSize = availH * 0.8;
        if (fontSize < 6.0) fontSize = 6.0;
        cairo_set_font_size(cr, fontSize);

        cairo_text_extents_t ext;
        cairo_text_extents(cr, displayText, &ext);
        if (ext.width > availW && ext.width > 0.0) {
            fontSize = fontSize * (availW / ext.width);
            if (fontSize < 6.0) fontSize = 6.0;
            cairo_set_font_size(cr, fontSize);
            cairo_text_extents(cr, displayText, &ext);
        }

        // 4. Draw text color & clip inside box
        GdkRGBA textRgba = { 0.13, 0.13, 0.13, 1.0 };
        if (w->colorHex && !isColorClear(w->colorHex)) {
            gdk_rgba_parse(&textRgba, w->colorHex);
        }
        cairo_set_source_rgba(cr, textRgba.red, textRgba.green, textRgba.blue, textRgba.alpha);

        cairo_save(cr);
        cairo_rectangle(cr, w->x, w->y, w->width, w->height);
        cairo_clip(cr);

        double tx = w->x + padX;
        double ty = w->y + (w->height / 2.0) + (ext.height / 2.0);
        cairo_move_to(cr, tx, ty);
        cairo_show_text(cr, displayText);
        g_free(displayText);

        cairo_restore(cr);
    }

    // Dashed preview rectangle while creating a new Status Text box
    if (tab->isCreating) {
        double x = MIN(tab->createStartX, tab->createCurrX);
        double y = MIN(tab->createStartY, tab->createCurrY);
        double w = ABS(tab->createCurrX - tab->createStartX);
        double h = ABS(tab->createCurrY - tab->createStartY);

        double dashes[] = { 4.0, 4.0 };
        cairo_set_dash(cr, dashes, 2, 0);
        cairo_set_source_rgb(cr, 0.02, 0.59, 0.84);
        cairo_set_line_width(cr, 1.5);
        cairo_rectangle(cr, x, y, w, h);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
    }
}

// Properties popup dialog when double-clicking a Status Text box
typedef struct {
    DashboardTab *tab;
    StatusTextWidget *widget;
    GtkWindow *parentWindow;
    GtkWidget *dialog;
    GtkWidget *textEntry;
    GtkWidget *colorEntry;
    GtkWidget *borderWidthSpin;
    GtkWidget *borderColorEntry;
    GtkWidget *fillColorEntry;
} TextPropsDialog;

// Helper: closes the dialog and returns focus to the main window so Windows keeps it on top
static void closeTextPropsDialog(TextPropsDialog *tpd) {
    if (tpd->parentWindow) {
        gtk_window_present(tpd->parentWindow);
    }
    gtk_window_destroy(GTK_WINDOW(tpd->dialog));
    g_free(tpd);
}

// Generic color picker callback that writes the chosen hex color into whichever GtkEntry was passed
static void onColorPickedIntoEntry(GObject *source, GAsyncResult *result, gpointer user_data) {
    GtkWidget *entry = GTK_WIDGET(user_data);
    GdkRGBA *color = gtk_color_dialog_choose_rgba_finish(GTK_COLOR_DIALOG(source), result, NULL);
    if (color) {
        char *hex = g_strdup_printf(
            "#%02X%02X%02X",
            (int)(color->red * 255 + 0.5),
            (int)(color->green * 255 + 0.5),
            (int)(color->blue * 255 + 0.5)
        );
        gtk_editable_set_text(GTK_EDITABLE(entry), hex);
        g_free(hex);
        gdk_rgba_free(color);
    }
}

static void onPickColorForEntry(GtkButton *btn, gpointer user_data) {
    GtkWidget *entry = GTK_WIDGET(user_data);
    GtkWindow *dialog = GTK_WINDOW(g_object_get_data(G_OBJECT(btn), "parent-dialog"));
    GtkColorDialog *picker = gtk_color_dialog_new();
    GdkRGBA initial = { 0.13, 0.13, 0.13, 1.0 };
    const char *hex = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (hex && *hex && !isColorClear(hex)) {
        gdk_rgba_parse(&initial, hex);
    }

    gtk_color_dialog_choose_rgba(picker, dialog, &initial, NULL, onColorPickedIntoEntry, entry);
    g_object_unref(picker);
}

static void onClearColorEntry(GtkButton *btn, gpointer user_data) {
    GtkWidget *entry = GTK_WIDGET(user_data);
    gtk_editable_set_text(GTK_EDITABLE(entry), "transparent");
}

static void onTextPropsCancel(GtkButton *btn, gpointer user_data) {
    closeTextPropsDialog((TextPropsDialog *)user_data);
}

static void onTextPropsDelete(GtkButton *btn, gpointer user_data) {
    TextPropsDialog *tpd = (TextPropsDialog *)user_data;
    // Note: tab->widgets was created with freeStatusTextWidget as its destroy notify,
    // so g_ptr_array_remove() already frees tpd->widget automatically.
    g_ptr_array_remove(tpd->tab->widgets, tpd->widget);
    markDirty(tpd->tab);
    gtk_widget_queue_draw(tpd->tab->canvas);
    closeTextPropsDialog(tpd);
}

static void onTextPropsApply(GtkButton *btn, gpointer user_data) {
    TextPropsDialog *tpd = (TextPropsDialog *)user_data;
    const char *newText = gtk_editable_get_text(GTK_EDITABLE(tpd->textEntry));
    const char *newColor = gtk_editable_get_text(GTK_EDITABLE(tpd->colorEntry));
    double newBorderW = gtk_spin_button_get_value(GTK_SPIN_BUTTON(tpd->borderWidthSpin));
    const char *newBorderColor = gtk_editable_get_text(GTK_EDITABLE(tpd->borderColorEntry));
    const char *newFillColor = gtk_editable_get_text(GTK_EDITABLE(tpd->fillColorEntry));

    g_free(tpd->widget->textTemplate);
    tpd->widget->textTemplate = g_strdup(newText ? newText : "");

    g_free(tpd->widget->colorHex);
    tpd->widget->colorHex = g_strdup(newColor && *newColor ? newColor : "#222222");

    tpd->widget->borderWidth = newBorderW;

    g_free(tpd->widget->borderColorHex);
    tpd->widget->borderColorHex = g_strdup(newBorderColor && *newBorderColor ? newBorderColor : "transparent");

    g_free(tpd->widget->fillColorHex);
    tpd->widget->fillColorHex = g_strdup(newFillColor && *newFillColor ? newFillColor : "transparent");

    markDirty(tpd->tab);
    gtk_widget_queue_draw(tpd->tab->canvas);
    closeTextPropsDialog(tpd);
}

static void openTextPropsDialog(DashboardTab *tab, StatusTextWidget *w) {
    TextPropsDialog *tpd = g_new0(TextPropsDialog, 1);
    tpd->tab = tab;
    tpd->widget = w;

    GtkRoot *root = gtk_widget_get_root(tab->canvas);
    if (GTK_IS_WINDOW(root)) {
        tpd->parentWindow = GTK_WINDOW(root);
    }

    tpd->dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(tpd->dialog), "Edit Status Text");
    if (tpd->parentWindow) {
        gtk_window_set_transient_for(GTK_WINDOW(tpd->dialog), tpd->parentWindow);
    }
    gtk_window_set_modal(GTK_WINDOW(tpd->dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(tpd->dialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(tpd->dialog), 460, -1);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(vbox, 16);
    gtk_widget_set_margin_bottom(vbox, 16);
    gtk_widget_set_margin_start(vbox, 16);
    gtk_widget_set_margin_end(vbox, 16);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);

    // Row 0: Text
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Text:"), 0, 0, 1, 1);
    tpd->textEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(tpd->textEntry), w->textTemplate ? w->textTemplate : "");
    gtk_widget_set_hexpand(tpd->textEntry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), tpd->textEntry, 1, 0, 3, 1);

    // Row 1: Text Color
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Text Color:"), 0, 1, 1, 1);
    tpd->colorEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(tpd->colorEntry), w->colorHex ? w->colorHex : "#222222");
    gtk_grid_attach(GTK_GRID(grid), tpd->colorEntry, 1, 1, 2, 1);

    GtkWidget *pickTextBtn = gtk_button_new_with_label("Pick Color...");
    gtk_widget_add_css_class(pickTextBtn, "secondary-btn");
    g_object_set_data(G_OBJECT(pickTextBtn), "parent-dialog", tpd->dialog);
    g_signal_connect(pickTextBtn, "clicked", G_CALLBACK(onPickColorForEntry), tpd->colorEntry);
    gtk_grid_attach(GTK_GRID(grid), pickTextBtn, 3, 1, 1, 1);

    // Row 2: Border Width
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Border Width:"), 0, 2, 1, 1);
    tpd->borderWidthSpin = gtk_spin_button_new_with_range(0.0, 20.0, 0.5);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(tpd->borderWidthSpin), w->borderWidth);
    gtk_grid_attach(GTK_GRID(grid), tpd->borderWidthSpin, 1, 2, 3, 1);

    // Row 3: Border Color
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Border Color:"), 0, 3, 1, 1);
    tpd->borderColorEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(tpd->borderColorEntry), w->borderColorHex ? w->borderColorHex : "#BFBFBF");
    gtk_grid_attach(GTK_GRID(grid), tpd->borderColorEntry, 1, 3, 1, 1);

    GtkWidget *pickBorderBtn = gtk_button_new_with_label("Pick...");
    gtk_widget_add_css_class(pickBorderBtn, "secondary-btn");
    g_object_set_data(G_OBJECT(pickBorderBtn), "parent-dialog", tpd->dialog);
    g_signal_connect(pickBorderBtn, "clicked", G_CALLBACK(onPickColorForEntry), tpd->borderColorEntry);
    gtk_grid_attach(GTK_GRID(grid), pickBorderBtn, 2, 3, 1, 1);

    GtkWidget *clearBorderBtn = gtk_button_new_with_label("Clear");
    gtk_widget_add_css_class(clearBorderBtn, "secondary-btn");
    g_signal_connect(clearBorderBtn, "clicked", G_CALLBACK(onClearColorEntry), tpd->borderColorEntry);
    gtk_grid_attach(GTK_GRID(grid), clearBorderBtn, 3, 3, 1, 1);

    // Row 4: Fill Color (background inside rectangle)
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Fill Color:"), 0, 4, 1, 1);
    tpd->fillColorEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(tpd->fillColorEntry), w->fillColorHex ? w->fillColorHex : "transparent");
    gtk_grid_attach(GTK_GRID(grid), tpd->fillColorEntry, 1, 4, 1, 1);

    GtkWidget *pickFillBtn = gtk_button_new_with_label("Pick...");
    gtk_widget_add_css_class(pickFillBtn, "secondary-btn");
    g_object_set_data(G_OBJECT(pickFillBtn), "parent-dialog", tpd->dialog);
    g_signal_connect(pickFillBtn, "clicked", G_CALLBACK(onPickColorForEntry), tpd->fillColorEntry);
    gtk_grid_attach(GTK_GRID(grid), pickFillBtn, 2, 4, 1, 1);

    GtkWidget *clearFillBtn = gtk_button_new_with_label("Clear");
    gtk_widget_add_css_class(clearFillBtn, "secondary-btn");
    g_signal_connect(clearFillBtn, "clicked", G_CALLBACK(onClearColorEntry), tpd->fillColorEntry);
    gtk_grid_attach(GTK_GRID(grid), clearFillBtn, 3, 4, 1, 1);

    gtk_box_append(GTK_BOX(vbox), grid);

    GtkWidget *hint = gtk_label_new("Tip: Use %.2ID1.temperature for slave data, or 'transparent' for clear.");
    gtk_widget_set_halign(hint, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(vbox), hint);

    GtkWidget *btnBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btnBox, GTK_ALIGN_END);

    GtkWidget *delBtn = gtk_button_new_with_label("Delete");
    gtk_widget_add_css_class(delBtn, "secondary-btn");
    g_signal_connect(delBtn, "clicked", G_CALLBACK(onTextPropsDelete), tpd);
    gtk_box_append(GTK_BOX(btnBox), delBtn);

    GtkWidget *cancelBtn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancelBtn, "secondary-btn");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(onTextPropsCancel), tpd);
    gtk_box_append(GTK_BOX(btnBox), cancelBtn);

    GtkWidget *applyBtn = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(applyBtn, "primary-btn");
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(onTextPropsApply), tpd);
    gtk_box_append(GTK_BOX(btnBox), applyBtn);

    gtk_box_append(GTK_BOX(vbox), btnBox);
    gtk_window_set_child(GTK_WINDOW(tpd->dialog), vbox);
    gtk_window_present(GTK_WINDOW(tpd->dialog));
}

// Mouse press / double-click handler
static void onCanvasClickPressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;
    DashboardManager *dm = (DashboardManager *)g_object_get_data(G_OBJECT(tab->canvas), "dashboard-manager");

    if (n_press == 2 && (!dm || dm->activeTool == TOOL_NONE)) {
        StatusTextWidget *w = findWidgetAt(tab, x, y, NULL);
        if (w) {
            openTextPropsDialog(tab, w);
        }
    }
}

// Drag handlers: create new Status Text box, or move/resize an existing one
static void onCanvasDragBegin(GtkGestureDrag *gesture, double x, double y, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;
    DashboardManager *dm = (DashboardManager *)g_object_get_data(G_OBJECT(tab->canvas), "dashboard-manager");

    if (dm && dm->activeTool == TOOL_STATUS_TEXT) {
        tab->isCreating = TRUE;
        tab->createStartX = x;
        tab->createStartY = y;
        tab->createCurrX = x;
        tab->createCurrY = y;
        return;
    }

    int mode = 0;
    StatusTextWidget *w = findWidgetAt(tab, x, y, &mode);
    if (w) {
        tab->activeWidget = w;
        tab->dragMode = mode;
        tab->dragStartX = x;
        tab->dragStartY = y;
        tab->origX = w->x;
        tab->origY = w->y;
        tab->origW = w->width;
        tab->origH = w->height;
    }
}

static void onCanvasDragUpdate(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;

    if (tab->isCreating) {
        tab->createCurrX = tab->createStartX + offset_x;
        tab->createCurrY = tab->createStartY + offset_y;
        gtk_widget_queue_draw(tab->canvas);
        return;
    }

    if (tab->activeWidget && tab->dragMode != 0) {
        StatusTextWidget *w = tab->activeWidget;
        if (tab->dragMode == 1) {
            w->x = MAX(0, tab->origX + offset_x);
            w->y = MAX(0, tab->origY + offset_y);
        } else {
            if (tab->dragMode & 2) {
                double newW = MAX(MIN_BOX_W, tab->origW - offset_x);
                w->x = tab->origX + (tab->origW - newW);
                w->width = newW;
            }
            if (tab->dragMode & 4) {
                w->width = MAX(MIN_BOX_W, tab->origW + offset_x);
            }
            if (tab->dragMode & 8) {
                double newH = MAX(MIN_BOX_H, tab->origH - offset_y);
                w->y = tab->origY + (tab->origH - newH);
                w->height = newH;
            }
            if (tab->dragMode & 16) {
                w->height = MAX(MIN_BOX_H, tab->origH + offset_y);
            }
        }
        markDirty(tab);
        gtk_widget_queue_draw(tab->canvas);
    }
}

static void onCanvasDragEnd(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;
    DashboardManager *dm = (DashboardManager *)g_object_get_data(G_OBJECT(tab->canvas), "dashboard-manager");

    if (tab->isCreating) {
        tab->isCreating = FALSE;
        double x = MIN(tab->createStartX, tab->createStartX + offset_x);
        double y = MIN(tab->createStartY, tab->createStartY + offset_y);
        double w = ABS(offset_x);
        double h = ABS(offset_y);
        if (w < 20) w = 180;
        if (h < 16) h = 44;

        StatusTextWidget *sw = g_new0(StatusTextWidget, 1);
        sw->x = x;
        sw->y = y;
        sw->width = w;
        sw->height = h;
        sw->textTemplate = g_strdup("Status Text");
        sw->colorHex = g_strdup("#222222");
        sw->borderWidth = 1.0;
        sw->borderColorHex = g_strdup("#BFBFBF");
        sw->fillColorHex = g_strdup("transparent");
        g_ptr_array_add(tab->widgets, sw);

        if (dm) dashboardManagerSetTool(dm, TOOL_NONE);
        markDirty(tab);
        gtk_widget_queue_draw(tab->canvas);
        return;
    }

    tab->activeWidget = NULL;
    tab->dragMode = 0;
}

// Updates cursor shape when hovering over edges/corners or when placement tool is active
static void onCanvasMotion(GtkEventControllerMotion *ctrl, double x, double y, gpointer user_data) {
    DashboardTab *tab = (DashboardTab *)user_data;
    DashboardManager *dm = (DashboardManager *)g_object_get_data(G_OBJECT(tab->canvas), "dashboard-manager");

    if (dm && dm->activeTool == TOOL_STATUS_TEXT) {
        updateCanvasCursor(tab, "crosshair");
        return;
    }

    int mode = 0;
    findWidgetAt(tab, x, y, &mode);
    if ((mode & 2 && mode & 8) || (mode & 4 && mode & 16)) updateCanvasCursor(tab, "nwse-resize");
    else if ((mode & 4 && mode & 8) || (mode & 2 && mode & 16)) updateCanvasCursor(tab, "nesw-resize");
    else if (mode & 2 || mode & 4) updateCanvasCursor(tab, "ew-resize");
    else if (mode & 8 || mode & 16) updateCanvasCursor(tab, "ns-resize");
    else if (mode == 1) updateCanvasCursor(tab, "move");
    else updateCanvasCursor(tab, NULL);
}

// Writes a single DashboardTab's widgets to disk (creates parent folder if needed)
static gboolean saveDashboardTab(DashboardTab *tab) {
    if (!tab || !tab->filePath) return FALSE;

    char *dir = g_path_get_dirname(tab->filePath);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    char *data = serializeDashboard(tab);
    GError *error = NULL;
    gboolean ok = g_file_set_contents(tab->filePath, data, -1, &error);
    g_free(data);

    if (!ok) {
        g_print("Failed to save %s: %s\n", tab->filePath, error ? error->message : "unknown error");
        if (error) g_error_free(error);
        return FALSE;
    }

    tab->isDirty = FALSE;
    updateTabLabel(tab);
    g_print("Saved dashboard: %s\n", tab->filePath);
    return TRUE;
}

// Frees a DashboardTab without saving (discards unsaved changes and stops polling)
static void freeDashboardTab(DashboardTab *tab) {
    if (!tab) return;
    if (tab->pollSourceId != 0) {
        g_source_remove(tab->pollSourceId);
        tab->pollSourceId = 0;
    }
    if (tab->widgets) {
        g_ptr_array_free(tab->widgets, TRUE);
    }
    g_free(tab->filePath);
    g_free(tab->title);
    g_free(tab);
}

// Closes a tab immediately, discarding any unsaved changes
static void onCloseTabClicked(GtkButton *button, gpointer user_data) {
    DashboardManager *dm = (DashboardManager *)g_object_get_data(G_OBJECT(button), "dashboard-manager");
    DashboardTab *tab = (DashboardTab *)user_data;
    if (!dm || !tab) return;

    int pageNum = gtk_notebook_page_num(GTK_NOTEBOOK(dm->notebook), tab->pageWidget);
    if (pageNum != -1) {
        gtk_notebook_remove_page(GTK_NOTEBOOK(dm->notebook), pageNum);
    }

    g_ptr_array_remove(dm->tabs, tab);
    freeDashboardTab(tab);
}

// Internal helper: builds a canvas tab page and adds it to the notebook
static void addTabToNotebook(DashboardManager *dm, const char *filePath, const char *contents, gboolean isDirty) {
    DashboardTab *tab = g_new0(DashboardTab, 1);
    tab->filePath = g_strdup(filePath);
    tab->title = g_path_get_basename(filePath);
    tab->widgets = g_ptr_array_new_with_free_func((GDestroyNotify)freeStatusTextWidget);
    tab->isPolling = FALSE;
    tab->isDirty = isDirty;

    parseDashboardContents(tab, contents);

    // Interactive drawing canvas
    GtkWidget *canvas = gtk_drawing_area_new();
    gtk_widget_set_hexpand(canvas, TRUE);
    gtk_widget_set_vexpand(canvas, TRUE);
    g_object_set_data(G_OBJECT(canvas), "dashboard-manager", dm);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(canvas), onCanvasDraw, tab, NULL);

    GtkGesture *clickGesture = gtk_gesture_click_new();
    g_signal_connect(clickGesture, "pressed", G_CALLBACK(onCanvasClickPressed), tab);
    gtk_widget_add_controller(canvas, GTK_EVENT_CONTROLLER(clickGesture));

    GtkGesture *dragGesture = gtk_gesture_drag_new();
    g_signal_connect(dragGesture, "drag-begin", G_CALLBACK(onCanvasDragBegin), tab);
    g_signal_connect(dragGesture, "drag-update", G_CALLBACK(onCanvasDragUpdate), tab);
    g_signal_connect(dragGesture, "drag-end", G_CALLBACK(onCanvasDragEnd), tab);
    gtk_widget_add_controller(canvas, GTK_EVENT_CONTROLLER(dragGesture));

    GtkEventController *motionCtrl = gtk_event_controller_motion_new();
    g_signal_connect(motionCtrl, "motion", G_CALLBACK(onCanvasMotion), tab);
    gtk_widget_add_controller(canvas, motionCtrl);

    tab->canvas = canvas;
    tab->pageWidget = canvas;

    // Tab header (filename + optional "*" + close 'x' button)
    GtkWidget *tabHeader = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->tabLabel = gtk_label_new("");
    updateTabLabel(tab);
    gtk_box_append(GTK_BOX(tabHeader), tab->tabLabel);

    GtkWidget *closeBtn = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(closeBtn, "tab-close-btn");
    g_object_set_data(G_OBJECT(closeBtn), "dashboard-manager", dm);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(onCloseTabClicked), tab);
    gtk_box_append(GTK_BOX(tabHeader), closeBtn);

    int pageNum = gtk_notebook_append_page(GTK_NOTEBOOK(dm->notebook), canvas, tabHeader);
    g_ptr_array_add(dm->tabs, tab);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(dm->notebook), pageNum);
}

DashboardManager *dashboardManagerCreate(void) {
    DashboardManager *dm = g_new0(DashboardManager, 1);
    dm->notebook = gtk_notebook_new();
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(dm->notebook), GTK_POS_TOP);
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(dm->notebook), TRUE);
    gtk_widget_set_hexpand(dm->notebook, TRUE);
    gtk_widget_set_vexpand(dm->notebook, TRUE);
    dm->tabs = g_ptr_array_new();
    dm->activeTool = TOOL_NONE;
    return dm;
}

void dashboardManagerOpenTab(DashboardManager *dm, const char *filePath) {
    if (!dm || !filePath) return;

    for (guint i = 0; i < dm->tabs->len; i++) {
        DashboardTab *existing = g_ptr_array_index(dm->tabs, i);
        if (g_strcmp0(existing->filePath, filePath) == 0) {
            int pageNum = gtk_notebook_page_num(GTK_NOTEBOOK(dm->notebook), existing->pageWidget);
            if (pageNum != -1) {
                gtk_notebook_set_current_page(GTK_NOTEBOOK(dm->notebook), pageNum);
            }
            return;
        }
    }

    char *contents = NULL;
    g_file_get_contents(filePath, &contents, NULL, NULL);
    addTabToNotebook(dm, filePath, contents, FALSE);
    g_free(contents);
}

void dashboardManagerNewTab(DashboardManager *dm, const char *filePath, const char *initialContent) {
    if (!dm || !filePath) return;

    for (guint i = 0; i < dm->tabs->len; i++) {
        DashboardTab *existing = g_ptr_array_index(dm->tabs, i);
        if (g_strcmp0(existing->filePath, filePath) == 0) {
            int pageNum = gtk_notebook_page_num(GTK_NOTEBOOK(dm->notebook), existing->pageWidget);
            if (pageNum != -1) {
                gtk_notebook_set_current_page(GTK_NOTEBOOK(dm->notebook), pageNum);
            }
            return;
        }
    }

    addTabToNotebook(dm, filePath, initialContent, TRUE);
}

void dashboardManagerSetTool(DashboardManager *dm, DashboardTool tool) {
    if (!dm) return;
    dm->activeTool = tool;
    for (guint i = 0; i < dm->tabs->len; i++) {
        DashboardTab *tab = g_ptr_array_index(dm->tabs, i);
        updateCanvasCursor(tab, tool == TOOL_STATUS_TEXT ? "crosshair" : NULL);
    }
}

gboolean dashboardManagerSaveActive(DashboardManager *dm) {
    if (!dm) return FALSE;
    int pageNum = gtk_notebook_get_current_page(GTK_NOTEBOOK(dm->notebook));
    if (pageNum == -1) {
        g_print("No dashboard tab is open to save.\n");
        return FALSE;
    }

    GtkWidget *pageWidget = gtk_notebook_get_nth_page(GTK_NOTEBOOK(dm->notebook), pageNum);
    for (guint i = 0; i < dm->tabs->len; i++) {
        DashboardTab *tab = g_ptr_array_index(dm->tabs, i);
        if (tab->pageWidget == pageWidget) {
            return saveDashboardTab(tab);
        }
    }
    return FALSE;
}

gboolean dashboardManagerSaveAll(DashboardManager *dm) {
    if (!dm) return FALSE;
    gboolean savedAny = FALSE;
    for (guint i = 0; i < dm->tabs->len; i++) {
        DashboardTab *tab = g_ptr_array_index(dm->tabs, i);
        if (saveDashboardTab(tab)) {
            savedAny = TRUE;
        }
    }
    g_print("Saved all open dashboards (%u).\n", dm->tabs->len);
    return savedAny;
}

void dashboardManagerFree(DashboardManager *dm) {
    if (!dm) return;
    if (dm->tabs) {
        for (guint i = 0; i < dm->tabs->len; i++) {
            freeDashboardTab(g_ptr_array_index(dm->tabs, i));
        }
        g_ptr_array_free(dm->tabs, TRUE);
    }
    g_free(dm);
}