#include "judahUI.h"
#include <gtk/gtk.h>

// display window once application is done starting up
static void createWindow (GtkApplication *app, gpointer user_data) {
    // pointer that holds the main application window widget
    GtkWidget *window;

    // create a new window tied to this GtkApplication and set its title bar text
    window = gtk_application_window_new (app);
    gtk_window_set_title (GTK_WINDOW (window), "Node485 Studio");

    // set the initial width and height (in pixels), then show the window on screen
    gtk_window_set_default_size (GTK_WINDOW (window), 200, 200);
    gtk_window_present (GTK_WINDOW (window));
}

// start up GTK application and open window(s)
// call once in main()
int runApplication (void) {
    // track windows and clicks
    GtkApplication *app;

    // store exit code when application closes (0 = clean exit)
    int status;

    // create GTK application object with unique reverse-DNS ID
    app = gtk_application_new ("com.node485.studio", G_APPLICATION_DEFAULT_FLAGS);
    
    // connect the "activate" event (signal) to activate() function above
    // does not run createWindow() function, just tells GTK where it is
    g_signal_connect (app, "activate", G_CALLBACK (createWindow), NULL);

    // start GTK event loop and open window
    // waits for button clicks/events until user closes the window
    status = g_application_run (G_APPLICATION (app), 0, NULL);

    // free memory used by GtkApplication object once window is closed
    g_object_unref (app);

    // return the exit code back to main() (0 means it closed cleanly).
    return status;
}