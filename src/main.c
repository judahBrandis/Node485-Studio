#include "judahModBus.h"
#include "judahUI.h"

// home page, 2D dashboard view, 3D model view
enum {HOME_PAGE, DASHBOARD_2D, VIEW_3D}; 

int main (void) {
    int exitStatus = runApplication();

    return exitStatus;
}